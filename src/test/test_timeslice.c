/**
 * @file test_timeslice.c
 * @brief RTOS 同优先级时间片轮转上板测试
 */

#include "test.h"

#if (EKCFG_RTOS == 1) && (EKCFG_OS_KERNEL_TIMESLICE == 1)

#    include "ek/os/kernel.h"
#    include "ek/os/thread.h"

EK_LOG_MODULE(__FILE_NAME__, EK_LOG_LEVEL_DEBUG);

#    define TS_CTRL_PRIO    (4U)
#    define TS_SLEEPER_PRIO (6U)
#    define TS_WORK_PRIO    (12U)
#    define TS_STACK_SIZE   (768U)

static volatile bool s_stop;
static volatile uint32_t s_counts[3];
static volatile int s_last_id;
static volatile uint32_t s_switches;

#    define TS_TRACE_MAX (32U)
static volatile int s_trace[TS_TRACE_MAX];
static volatile uint32_t s_trace_len;

static volatile uint32_t s_sleeper_ticks;
static volatile uint32_t s_lock_peer_cnt;
static volatile uint32_t s_lock_peer_during_lock;
static volatile bool s_lock_unlocked;

static int s_fail_cnt;

#    define TS_CHECK(cond, msg)                  \
        do                                       \
        {                                        \
            if (cond)                            \
            {                                    \
                EK_LOG_INFO("PASS: %s", (msg));  \
            }                                    \
            else                                 \
            {                                    \
                EK_LOG_ERROR("FAIL: %s", (msg)); \
                s_fail_cnt++;                    \
            }                                    \
        } while (0)

static void _reset_state(void)
{
    s_stop = false;
    s_counts[0] = 0U;
    s_counts[1] = 0U;
    s_counts[2] = 0U;
    s_last_id = -1;
    s_switches = 0U;
    s_trace_len = 0U;
    s_sleeper_ticks = 0U;
    s_lock_peer_cnt = 0U;
    s_lock_peer_during_lock = 0U;
    s_lock_unlocked = false;
}

/* 纯 CPU 忙等工作线程：不调用 yield/sleep，完全依赖时间片轮转切换 */
static void *_rr_worker(void *arg)
{
    int id = (int)(intptr_t)arg;

    while (!s_stop)
    {
        if (s_last_id != id)
        {
            uint32_t flags = ek_os_kernel_spin_lock();
            if (s_last_id != id)
            {
                if (s_last_id >= 0) s_switches++;
                s_last_id = id;
                if (s_trace_len < TS_TRACE_MAX)
                {
                    s_trace[s_trace_len++] = id;
                }
            }
            ek_os_kernel_spin_unlock(flags);
        }
        s_counts[id]++;
    }
    return NULL;
}

/* 定时睡眠高优先级线程，用于验证阻塞超时与时间片共用硬件定时器 */
static void *_sleeper_worker(void *arg)
{
    (void)arg;
    for (int i = 0; i < 5; i++)
    {
        ek_os_thread_sleep(EK_OS_MSEC(5));
        s_sleeper_ticks++;
    }
    return NULL;
}

/* sched_lock 持锁线程：在锁期间忙等超过多个时间片，验证不切走、解锁后立即让出 */
static void *_lock_holder_worker(void *arg)
{
    (void)arg;
    uint64_t hold_ticks = (uint64_t)EK_OS_MSEC(EKCFG_OS_KERNEL_TIMESLICE_MS * 3U);

    ek_os_kernel_sched_lock();
    uint64_t start = ek_os_kernel_time();
    while ((ek_os_kernel_time() - start) < hold_ticks)
    {
        /* 忙等，等待时间片在 sched_lock 期间到期 */
    }
    s_lock_peer_during_lock = s_lock_peer_cnt;
    s_lock_unlocked = true;
    ek_os_kernel_sched_unlock();

    /* 解锁后继续忙等，若解锁立即让出，对端线程会迅速执行 */
    while (!s_stop)
    {
        s_counts[0]++;
    }
    return NULL;
}

static void *_lock_peer_worker(void *arg)
{
    (void)arg;
    while (!s_stop)
    {
        s_lock_peer_cnt++;
    }
    return NULL;
}

/* Case 1: 2 个同级忙等线程公平轮转 */
static void _case_two_threads_rr(void)
{
    _reset_state();
    uint32_t win_ms = EKCFG_OS_KERNEL_TIMESLICE_MS * 20U;

    int t0 = ek_os_thread_create("ts_a", _rr_worker, (void *)0, TS_WORK_PRIO, TS_STACK_SIZE);
    int t1 = ek_os_thread_create("ts_b", _rr_worker, (void *)1, TS_WORK_PRIO, TS_STACK_SIZE);
    TS_CHECK(t0 > 0 && t1 > 0, "two_rr: create threads");

    ek_os_thread_sleep(EK_OS_MSEC(win_ms));
    s_stop = true;

    ek_os_thread_join(t0, EK_OS_FOREVER, NULL);
    ek_os_thread_join(t1, EK_OS_FOREVER, NULL);

    uint32_t c0 = s_counts[0];
    uint32_t c1 = s_counts[1];
    uint32_t sw = s_switches;
    EK_LOG_INFO("two_rr (%u ms, slice=%u ms): c0=%lu, c1=%lu, switches=%lu",
                (unsigned)win_ms,
                (unsigned)EKCFG_OS_KERNEL_TIMESLICE_MS,
                (unsigned long)c0,
                (unsigned long)c1,
                (unsigned long)sw);

    TS_CHECK(c0 > 0U && c1 > 0U, "two_rr: both threads ran");
    TS_CHECK(sw >= 8U, "two_rr: sufficient slice switches (>=8)");
    uint32_t hi = (c0 > c1) ? c0 : c1;
    uint32_t lo = (c0 < c1) ? c0 : c1;
    TS_CHECK(lo > 0U && (hi / lo) <= 2U, "two_rr: fair CPU share (ratio <= 2x)");
}

/* Case 2: 3 个同级线程按 FIFO 顺序轮转 */
static void _case_three_threads_order(void)
{
    _reset_state();
    uint32_t win_ms = EKCFG_OS_KERNEL_TIMESLICE_MS * 18U;

    int t0 = ek_os_thread_create("ts_0", _rr_worker, (void *)0, TS_WORK_PRIO, TS_STACK_SIZE);
    int t1 = ek_os_thread_create("ts_1", _rr_worker, (void *)1, TS_WORK_PRIO, TS_STACK_SIZE);
    int t2 = ek_os_thread_create("ts_2", _rr_worker, (void *)2, TS_WORK_PRIO, TS_STACK_SIZE);
    TS_CHECK(t0 > 0 && t1 > 0 && t2 > 0, "three_rr: create threads");

    ek_os_thread_sleep(EK_OS_MSEC(win_ms));
    s_stop = true;

    ek_os_thread_join(t0, EK_OS_FOREVER, NULL);
    ek_os_thread_join(t1, EK_OS_FOREVER, NULL);
    ek_os_thread_join(t2, EK_OS_FOREVER, NULL);

    EK_LOG_INFO("three_rr: c0=%lu, c1=%lu, c2=%lu, switches=%lu, trace_len=%lu",
                (unsigned long)s_counts[0],
                (unsigned long)s_counts[1],
                (unsigned long)s_counts[2],
                (unsigned long)s_switches,
                (unsigned long)s_trace_len);

    TS_CHECK(s_counts[0] > 0U && s_counts[1] > 0U && s_counts[2] > 0U, "three_rr: all 3 threads ran");

    bool order_ok = (s_trace_len >= 6U);
    for (uint32_t i = 0U; order_ok && (i + 3U) < s_trace_len; i++)
    {
        if (s_trace[i] != s_trace[i + 3U]) order_ok = false;
    }
    TS_CHECK(order_ok, "three_rr: cyclic 0->1->2 order preserved");
}

/* Case 3: 阻塞超时 sleep 与时间片轮转共存 */
static void _case_coexist_with_sleep(void)
{
    _reset_state();

    int t0 = ek_os_thread_create("ts_ra", _rr_worker, (void *)0, TS_WORK_PRIO, TS_STACK_SIZE);
    int t1 = ek_os_thread_create("ts_rb", _rr_worker, (void *)1, TS_WORK_PRIO, TS_STACK_SIZE);
    int ts = ek_os_thread_create("ts_slp", _sleeper_worker, NULL, TS_SLEEPER_PRIO, TS_STACK_SIZE);
    TS_CHECK(t0 > 0 && t1 > 0 && ts > 0, "coexist: create threads");

    uint64_t t_start = ek_os_kernel_time();
    ek_os_thread_join(ts, EK_OS_FOREVER, NULL);
    uint64_t elapsed_ms = EK_OS_TO_MSEC(ek_os_kernel_time() - t_start);

    s_stop = true;
    ek_os_thread_join(t0, EK_OS_FOREVER, NULL);
    ek_os_thread_join(t1, EK_OS_FOREVER, NULL);

    EK_LOG_INFO("coexist: sleeper_ticks=%lu, elapsed=%lu ms, c0=%lu, c1=%lu, sw=%lu",
                (unsigned long)s_sleeper_ticks,
                (unsigned long)elapsed_ms,
                (unsigned long)s_counts[0],
                (unsigned long)s_counts[1],
                (unsigned long)s_switches);

    TS_CHECK(s_sleeper_ticks == 5U, "coexist: sleeper woke 5 times");
    TS_CHECK(elapsed_ms >= 20U && elapsed_ms <= 60U, "coexist: sleep timing accurate (~25ms)");
    TS_CHECK(s_counts[0] > 0U && s_counts[1] > 0U && s_switches >= 6U, "coexist: rr workers kept switching");
}

/* Case 4: sched_lock 期间时间片到期不切走，解锁后立即让出 */
static void _case_sched_lock_defer(void)
{
    _reset_state();

    int th = ek_os_thread_create("ts_hold", _lock_holder_worker, NULL, TS_WORK_PRIO, TS_STACK_SIZE);
    int tp = ek_os_thread_create("ts_peer", _lock_peer_worker, NULL, TS_WORK_PRIO, TS_STACK_SIZE);
    TS_CHECK(th > 0 && tp > 0, "sched_lock: create threads");

    ek_os_thread_sleep(EK_OS_MSEC(EKCFG_OS_KERNEL_TIMESLICE_MS * 8U));
    s_stop = true;

    ek_os_thread_join(th, EK_OS_FOREVER, NULL);
    ek_os_thread_join(tp, EK_OS_FOREVER, NULL);

    EK_LOG_INFO("sched_lock: unlocked=%d, peer_during_lock=%lu, peer_after=%lu",
                (int)s_lock_unlocked,
                (unsigned long)s_lock_peer_during_lock,
                (unsigned long)s_lock_peer_cnt);

    TS_CHECK(s_lock_unlocked, "sched_lock: holder finished lock window");
    TS_CHECK(s_lock_peer_during_lock == 0U, "sched_lock: peer did not preempt while locked");
    TS_CHECK(s_lock_peer_cnt > 0U, "sched_lock: peer ran immediately after unlock");
}

#    if EKCFG_OS_KERNEL_TIMESLICE_PRIO > 0U
/* Case 5: 高于阈值的高优先级同级线程不参与轮转 */
static volatile uint32_t s_hi_peer_during;

static void *_hi_first_worker(void *arg)
{
    (void)arg;
    uint64_t hold_ticks = (uint64_t)EK_OS_MSEC(EKCFG_OS_KERNEL_TIMESLICE_MS * 3U);
    uint64_t start = ek_os_kernel_time();
    while ((ek_os_kernel_time() - start) < hold_ticks)
    {
    }
    s_hi_peer_during = s_counts[1];
    return NULL;
}

static void *_hi_second_worker(void *arg)
{
    (void)arg;
    s_counts[1]++;
    return NULL;
}

static void _case_prio_threshold(void)
{
    _reset_state();
    s_hi_peer_during = 0xFFFFFFFFU;
    uint8_t hi_prio = (uint8_t)(EKCFG_OS_KERNEL_TIMESLICE_PRIO - 1U);

    ek_os_kernel_sched_lock();
    int t0 = ek_os_thread_create("ts_hi0", _hi_first_worker, NULL, hi_prio, TS_STACK_SIZE);
    int t1 = ek_os_thread_create("ts_hi1", _hi_second_worker, NULL, hi_prio, TS_STACK_SIZE);
    ek_os_kernel_sched_unlock();
    TS_CHECK(t0 > 0 && t1 > 0, "prio_threshold: create threads");

    ek_os_thread_join(t0, EK_OS_FOREVER, NULL);
    ek_os_thread_join(t1, EK_OS_FOREVER, NULL);

    TS_CHECK(s_hi_peer_during == 0U && s_counts[1] == 1U, "prio_threshold: higher prio excluded from slicing");
}
#    endif

static void *_timeslice_ctrl_thread(void *arg)
{
    (void)arg;
    s_fail_cnt = 0;

    EK_LOG_INFO("===== timeslice test start (slice=%u ms, prio_thresh=%u) =====",
                (unsigned)EKCFG_OS_KERNEL_TIMESLICE_MS,
                (unsigned)EKCFG_OS_KERNEL_TIMESLICE_PRIO);

    _case_two_threads_rr();
    _case_three_threads_order();
    _case_coexist_with_sleep();
    _case_sched_lock_defer();
#    if EKCFG_OS_KERNEL_TIMESLICE_PRIO > 0U
    _case_prio_threshold();
#    else
    EK_LOG_INFO("SKIP: prio_threshold (EKCFG_OS_KERNEL_TIMESLICE_PRIO == 0, all prios enabled)");
#    endif

    EK_LOG_INFO(
        "===== timeslice test done: %s (fails=%d) =====", (s_fail_cnt == 0) ? "ALL PASS" : "FAILED", s_fail_cnt);
    return (void *)(intptr_t)s_fail_cnt;
}

int timeslice_test_run(void)
{
    int tid = ek_os_thread_create("ts_ctrl", _timeslice_ctrl_thread, NULL, TS_CTRL_PRIO, 1536U);
    if (tid < 0)
    {
        EK_LOG_ERROR("create ts_ctrl failed: %d", tid);
        return tid;
    }

    void *ret = NULL;
    int err = ek_os_thread_join(tid, EK_OS_FOREVER, &ret);
    if (err < 0) return err;

    return (int)(intptr_t)ret;
}

#endif
