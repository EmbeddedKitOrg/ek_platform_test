/**
 * @file test_timer.c
 * @brief RTOS 软件定时器功能与边界测试
 * @author N1netyNine99
 */

#include "test.h"

#if EKCFG_OS == 1

#    include "ek/core/arch.h"
#    include "ek/os/kernel.h"
#    include "ek/os/sem.h"
#    include "ek/os/thread.h"
#    include "ek/os/timer.h"

EK_LOG_MODULE(__FILE_NAME__, EK_LOG_LEVEL_DEBUG);

static int s_fail_cnt;

#    define TMR_CHECK(cond, msg)                 \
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

typedef struct
{
    ek_os_sem_t *done_sem;
    ek_os_timer_t *expect_timer;
    volatile uint32_t count;
    volatile uint64_t t_first;
    volatile uint64_t t_last;
    volatile bool arg_ok;
    volatile bool timer_ok;
    volatile bool in_isr;
    volatile bool running_before_op;
    volatile bool running_after_stop;
    uint32_t stop_at;
    int64_t restart_dur;
    int64_t restart_period;
} tmr_ctx_t;

static void _dummy_cb(ek_os_timer_t *timer, void *arg)
{
    __EK_UNUSED(timer);
    __EK_UNUSED(arg);
}

static void _oneshot_cb(ek_os_timer_t *timer, void *arg)
{
    tmr_ctx_t *ctx = (tmr_ctx_t *)arg;
    uint64_t now = ek_os_kernel_time();

    ctx->timer_ok = (timer == ctx->expect_timer);
    ctx->arg_ok = (arg != NULL);
    ctx->in_isr = ek_arch_in_isr();
    ctx->running_before_op = ek_os_timer_is_running(timer);
    if (!ctx->count) ctx->t_first = now;
    ctx->t_last = now;
    ctx->count++;

    if (ctx->done_sem) ek_os_sem_give(ctx->done_sem);
}

static void _periodic_self_stop_cb(ek_os_timer_t *timer, void *arg)
{
    tmr_ctx_t *ctx = (tmr_ctx_t *)arg;
    uint64_t now = ek_os_kernel_time();

    if (!ctx->count)
    {
        ctx->t_first = now;
        ctx->running_before_op = ek_os_timer_is_running(timer);
    }
    else if (!ek_os_timer_is_running(timer))
    {
        ctx->running_before_op = false;
    }

    ctx->t_last = now;
    ctx->count++;

    if (ctx->stop_at && ctx->count >= ctx->stop_at)
    {
        ek_os_timer_stop(timer);
        ctx->running_after_stop = ek_os_timer_is_running(timer);
        if (ctx->done_sem) ek_os_sem_give(ctx->done_sem);
    }
}

static void _rearm_in_cb(ek_os_timer_t *timer, void *arg)
{
    tmr_ctx_t *ctx = (tmr_ctx_t *)arg;
    uint64_t now = ek_os_kernel_time();

    ctx->count++;
    if (ctx->count == 1U)
    {
        ctx->t_first = now;
        ek_os_timer_start(timer, ctx->restart_dur, ctx->restart_period);
        ctx->running_before_op = ek_os_timer_is_running(timer);
    }
    else
    {
        ctx->t_last = now;
        ctx->running_after_stop = ek_os_timer_is_running(timer);
        if (ctx->done_sem) ek_os_sem_give(ctx->done_sem);
    }
}

#    if EKCFG_STATIC_ALLOC == 1
static volatile uint32_t s_auto_cnt;
static ek_os_sem_t *s_auto_sem;

static void _auto_timer_cb(ek_os_timer_t *timer, void *arg)
{
    __EK_UNUSED(timer);
    __EK_UNUSED(arg);
    s_auto_cnt++;
    if (s_auto_sem) ek_os_sem_give(s_auto_sem);
}

EK_DEFINE_OS_TIMER(s_auto_timer, _auto_timer_cb, NULL);
#    endif

typedef struct
{
    ek_os_sem_t *done_sem;
    volatile uint32_t *seq;
    volatile uint32_t *idx;
    uint32_t id;
} order_item_t;

static void _order_cb(ek_os_timer_t *timer, void *arg)
{
    __EK_UNUSED(timer);
    order_item_t *item = (order_item_t *)arg;
    uint32_t pos = (*item->idx)++;
    item->seq[pos] = item->id;
    ek_os_sem_give(item->done_sem);
}

typedef struct
{
    ek_os_sem_t *done_sem;
    volatile int create_err;
    volatile int create_static_err;
    volatile bool destroy_blocked;
} isr_guard_ctx_t;

static void _isr_guard_cb(ek_os_timer_t *timer, void *arg)
{
    isr_guard_ctx_t *ctx = (isr_guard_ctx_t *)arg;
    EK_OS_TIMER_STATIC_BUF(local_buf);

    ek_os_timer_t *t1 = ek_os_timer_create(_dummy_cb, NULL);
    ctx->create_err = ek_is_err(t1) ? ek_ptr_err(t1) : 0;

    ek_os_timer_t *t2 = ek_os_timer_create_static(local_buf, sizeof(local_buf), _dummy_cb, NULL);
    ctx->create_static_err = ek_is_err(t2) ? ek_ptr_err(t2) : 0;

    /* 回调位于 ISR 上下文，destroy 应被直接拦截，静态句柄仍保持有效 */
    ek_os_timer_destroy(timer);
    ctx->destroy_blocked = (ek_os_timer_stop(timer) == 0);

    ek_os_sem_give(ctx->done_sem);
}

static void _test_create_and_validation(void)
{
    EK_LOG_INFO("--- 1. 创建/销毁与参数校验 ---");

    ek_os_timer_t *bad = ek_os_timer_create(NULL, NULL);
    TMR_CHECK(ek_is_err(bad) && ek_ptr_err(bad) == -EINVAL, "create(NULL fn) -> -EINVAL");

    uint8_t small_buf[8] __EK_ALIGNED(EK_OS_TIMER_STATIC_ALIGN);
    bad = ek_os_timer_create_static(NULL, EK_OS_TIMER_STATIC_BUF_SIZE, _dummy_cb, NULL);
    TMR_CHECK(ek_is_err(bad) && ek_ptr_err(bad) == -EINVAL, "create_static(NULL buf) -> -EINVAL");

    bad = ek_os_timer_create_static(small_buf, sizeof(small_buf), _dummy_cb, NULL);
    TMR_CHECK(ek_is_err(bad) && ek_ptr_err(bad) == -EINVAL, "create_static(small) -> -EINVAL");

    uint8_t unaligned_buf[EK_OS_TIMER_STATIC_BUF_SIZE + 4U] __EK_ALIGNED(EK_OS_TIMER_STATIC_ALIGN);
    bad = ek_os_timer_create_static(unaligned_buf + 1U, EK_OS_TIMER_STATIC_BUF_SIZE, _dummy_cb, NULL);
    TMR_CHECK(ek_is_err(bad) && ek_ptr_err(bad) == -EINVAL, "create_static(unaligned) -> -EINVAL");

    EK_OS_TIMER_STATIC_BUF(static_buf);
    bad = ek_os_timer_create_static(static_buf, sizeof(static_buf), NULL, NULL);
    TMR_CHECK(ek_is_err(bad) && ek_ptr_err(bad) == -EINVAL, "create_static(NULL fn) -> -EINVAL");

    ek_os_timer_t *st = ek_os_timer_create_static(static_buf, sizeof(static_buf), _dummy_cb, NULL);
    TMR_CHECK(!ek_is_err(st), "create_static valid");
    if (ek_is_err(st)) return;

    TMR_CHECK(!ek_os_timer_is_running(st), "newly created timer is not running");
    TMR_CHECK(!ek_os_timer_remaining(st), "newly created timer remaining == 0");
    TMR_CHECK(!ek_os_timer_stop(st), "stop on idle timer is idempotent");

    TMR_CHECK(ek_os_timer_start(st, -1, 0) == -EINVAL, "start(duration < 0) -> -EINVAL");
    TMR_CHECK(ek_os_timer_start(st, 0, -1) == -EINVAL, "start(period < 0) -> -EINVAL");
    TMR_CHECK(ek_os_timer_start(NULL, EK_OS_MSEC(10), 0) == -ENOENT, "start(NULL) -> -ENOENT");
    TMR_CHECK(ek_os_timer_stop(NULL) == -ENOENT, "stop(NULL) -> -ENOENT");
    TMR_CHECK(!ek_os_timer_is_running(NULL), "is_running(NULL) -> false");
    TMR_CHECK(!ek_os_timer_remaining(NULL), "remaining(NULL) -> 0");

    /* 销毁后静态对象 magic 失效 */
    ek_os_timer_destroy(st);
    TMR_CHECK(ek_os_timer_start(st, EK_OS_MSEC(10), 0) == -ENOENT, "start after static destroy -> -ENOENT");
    TMR_CHECK(ek_os_timer_stop(st) == -ENOENT, "stop after static destroy -> -ENOENT");
    TMR_CHECK(!ek_os_timer_is_running(st), "is_running after static destroy -> false");
    TMR_CHECK(!ek_os_timer_remaining(st), "remaining after static destroy -> 0");

#    if EKCFG_STATIC_ALLOC == 1
    TMR_CHECK(s_auto_timer && !ek_is_err(s_auto_timer), "EK_DEFINE_OS_TIMER handle initialized");
    if (s_auto_timer && !ek_is_err(s_auto_timer))
    {
        ek_os_sem_t *sem = ek_os_sem_create(0U);
        if (!ek_is_err(sem))
        {
            s_auto_cnt = 0U;
            s_auto_sem = sem;
            TMR_CHECK(!ek_os_timer_start(s_auto_timer, EK_OS_MSEC(15), 0), "EK_DEFINE_OS_TIMER start");
            TMR_CHECK(!ek_os_sem_take(sem, EK_OS_MSEC(200)) && s_auto_cnt == 1U, "EK_DEFINE_OS_TIMER fired once");
            s_auto_sem = NULL;
            ek_os_sem_destroy(sem);
        }
    }
#    endif
}

static void _test_oneshot_and_remaining(void)
{
    EK_LOG_INFO("--- 2. 单次定时、剩余时间与 duration==0 ---");

    ek_os_sem_t *sem = ek_os_sem_create(0U);
    TMR_CHECK(!ek_is_err(sem), "create sem for oneshot test");
    if (ek_is_err(sem)) return;

    tmr_ctx_t ctx = {
        .done_sem = sem,
    };

    ek_os_timer_t *tmr = ek_os_timer_create(_oneshot_cb, &ctx);
    TMR_CHECK(!ek_is_err(tmr), "ek_os_timer_create");
    if (ek_is_err(tmr))
    {
        ek_os_sem_destroy(sem);
        return;
    }
    ctx.expect_timer = tmr;

    uint64_t t0 = ek_os_kernel_time();
    TMR_CHECK(!ek_os_timer_start(tmr, EK_OS_MSEC(40), 0), "start 40ms oneshot timer");

    bool running = ek_os_timer_is_running(tmr);
    uint64_t rem = ek_os_timer_remaining(tmr);
    TMR_CHECK(running, "is_running == true right after start");
    TMR_CHECK(rem > 0ULL && rem <= (uint64_t)EK_OS_MSEC(40), "remaining in (0, 40ms]");

    int err = ek_os_sem_take(sem, EK_OS_MSEC(300));
    TMR_CHECK(!err, "oneshot timer fired within timeout");
    TMR_CHECK(ctx.timer_ok && ctx.arg_ok, "callback received expected timer and arg");
    TMR_CHECK(ctx.in_isr, "callback executed in ISR context");
    TMR_CHECK(!ctx.running_before_op, "oneshot is_running == false inside callback");
    TMR_CHECK(!ek_os_timer_is_running(tmr) && !ek_os_timer_remaining(tmr), "oneshot stopped after expiry");

    uint64_t elapsed = ctx.t_first - t0;
    TMR_CHECK(elapsed >= (uint64_t)EK_OS_MSEC(35), "oneshot elapsed >= 35ms");

    /* 等待超过一个周期，确认单次定时器不会重复触发 */
    ek_os_thread_sleep(EK_OS_MSEC(50));
    TMR_CHECK(ctx.count == 1U, "oneshot did not refire");

    /* duration == 0 立即触发一次 */
    ctx.count = 0U;
    TMR_CHECK(!ek_os_timer_start(tmr, 0, 0), "start(duration=0, period=0)");
    TMR_CHECK(!ek_os_sem_take(sem, EK_OS_MSEC(100)) && ctx.count == 1U, "duration=0 fired immediately");
    TMR_CHECK(!ek_os_timer_is_running(tmr), "duration=0 stopped after firing");

    ek_os_timer_destroy(tmr);
    ek_os_sem_destroy(sem);
}

static void _test_restart_and_stop(void)
{
    EK_LOG_INFO("--- 3. 运行中重启动（喂狗）与中途停止/销毁 ---");

    ek_os_sem_t *sem = ek_os_sem_create(0U);
    TMR_CHECK(!ek_is_err(sem), "create sem for restart/stop test");
    if (ek_is_err(sem)) return;

    tmr_ctx_t ctx = {
        .done_sem = sem,
    };

    ek_os_timer_t *tmr = ek_os_timer_create(_oneshot_cb, &ctx);
    TMR_CHECK(!ek_is_err(tmr), "create timer for restart/stop");
    if (ek_is_err(tmr))
    {
        ek_os_sem_destroy(sem);
        return;
    }
    ctx.expect_timer = tmr;

    /* 喂狗重刷新：每 20ms 刷新一次 40ms 单次定时器，连续 3 次不应触发 */
    TMR_CHECK(!ek_os_timer_start(tmr, EK_OS_MSEC(40), 0), "start 40ms watchdog timer");
    bool early_fired = false;
    for (int i = 0; i < 3; i++)
    {
        ek_os_thread_sleep(EK_OS_MSEC(20));
        if (ctx.count) early_fired = true;
        ek_os_timer_start(tmr, EK_OS_MSEC(40), 0);
    }
    TMR_CHECK(!early_fired && !ctx.count, "repeated start() pushed deadline forward");

    uint64_t t_last_feed = ek_os_kernel_time();
    TMR_CHECK(!ek_os_sem_take(sem, EK_OS_MSEC(300)) && ctx.count == 1U, "watchdog fired after stopping feed");
    TMR_CHECK((ctx.t_last - t_last_feed) >= (uint64_t)EK_OS_MSEC(30), "fired ~40ms after final feed");

    /* 中途 stop 取消触发 */
    ctx.count = 0U;
    TMR_CHECK(!ek_os_timer_start(tmr, EK_OS_MSEC(30), 0), "start 30ms timer before stop");
    ek_os_thread_sleep(EK_OS_MSEC(10));
    TMR_CHECK(!ek_os_timer_stop(tmr), "stop running timer");
    TMR_CHECK(!ek_os_timer_is_running(tmr) && !ek_os_timer_remaining(tmr), "stopped timer cleared state");
    ek_os_thread_sleep(EK_OS_MSEC(50));
    TMR_CHECK(!ctx.count, "stopped timer never fired");

    /* 运行中 destroy 自动撤防，不触发回调也不崩溃 */
    TMR_CHECK(!ek_os_timer_start(tmr, EK_OS_MSEC(25), 0), "start 25ms timer before destroy");
    ek_os_timer_destroy(tmr);
    ek_os_thread_sleep(EK_OS_MSEC(50));
    TMR_CHECK(!ctx.count, "destroyed running timer disarmed cleanly");

    ek_os_sem_destroy(sem);
}

static void _test_periodic_and_cb_control(void)
{
    EK_LOG_INFO("--- 4. 周期定时、回调内自停与改参重启 ---");

    ek_os_sem_t *sem = ek_os_sem_create(0U);
    TMR_CHECK(!ek_is_err(sem), "create sem for periodic test");
    if (ek_is_err(sem)) return;

    /* 4.1 周期运行 4 次后在回调内自停 */
    tmr_ctx_t ctx = {
        .done_sem = sem,
        .stop_at = 4U,
    };

    ek_os_timer_t *tmr = ek_os_timer_create(_periodic_self_stop_cb, &ctx);
    TMR_CHECK(!ek_is_err(tmr), "create periodic timer");
    if (ek_is_err(tmr))
    {
        ek_os_sem_destroy(sem);
        return;
    }

    uint64_t t0 = ek_os_kernel_time();
    TMR_CHECK(!ek_os_timer_start(tmr, EK_OS_MSEC(20), EK_OS_MSEC(20)), "start 20ms periodic timer");
    TMR_CHECK(!ek_os_sem_take(sem, EK_OS_MSEC(500)), "periodic timer reached 4 ticks and self-stopped");
    TMR_CHECK(ctx.running_before_op, "periodic is_running == true inside callback before stop");
    TMR_CHECK(!ctx.running_after_stop, "is_running == false immediately after stop in callback");
    TMR_CHECK((ctx.t_last - t0) >= (uint64_t)EK_OS_MSEC(70), "4x20ms periodic span >= 70ms");

    /* 再等 60ms，确保不会因错误的重挂顺序“复活” */
    ek_os_thread_sleep(EK_OS_MSEC(60));
    TMR_CHECK(ctx.count == 4U && !ek_os_timer_is_running(tmr), "self-stopped periodic timer stayed stopped");
    ek_os_timer_destroy(tmr);

    /* 4.2 周期定时首次到期时在回调内改参重启为 35ms 单次定时 */
    tmr_ctx_t rearm_ctx = {
        .done_sem = sem,
        .restart_dur = EK_OS_MSEC(35),
        .restart_period = 0,
    };

    ek_os_timer_t *rtmr = ek_os_timer_create(_rearm_in_cb, &rearm_ctx);
    TMR_CHECK(!ek_is_err(rtmr), "create timer for rearm-in-cb");
    if (!ek_is_err(rtmr))
    {
        TMR_CHECK(!ek_os_timer_start(rtmr, EK_OS_MSEC(15), EK_OS_MSEC(15)), "start 15ms periodic before rearm");
        TMR_CHECK(!ek_os_sem_take(sem, EK_OS_MSEC(400)), "rearmed timer fired second time");
        TMR_CHECK(rearm_ctx.running_before_op, "rearmed timer active right after start() in callback");
        TMR_CHECK(!rearm_ctx.running_after_stop, "switched oneshot inactive on second callback");
        TMR_CHECK((rearm_ctx.t_last - rearm_ctx.t_first) >= (uint64_t)EK_OS_MSEC(30),
                  "new 35ms duration not overwritten by old 15ms period");

        ek_os_thread_sleep(EK_OS_MSEC(50));
        TMR_CHECK(rearm_ctx.count == 2U && !ek_os_timer_is_running(rtmr), "rearmed oneshot stopped cleanly");
        ek_os_timer_destroy(rtmr);
    }

    ek_os_sem_destroy(sem);
}

static void _test_multi_timer_order(void)
{
    EK_LOG_INFO("--- 5. 多定时器乱序启动与到期排序 ---");

    ek_os_sem_t *sem = ek_os_sem_create(0U);
    TMR_CHECK(!ek_is_err(sem), "create sem for multi-timer order test");
    if (ek_is_err(sem)) return;

    volatile uint32_t seq[3] = { 0U, 0U, 0U };
    volatile uint32_t idx = 0U;

    order_item_t items[3] = {
        { .done_sem = sem, .seq = seq, .idx = &idx, .id = 1U },
        { .done_sem = sem, .seq = seq, .idx = &idx, .id = 2U },
        { .done_sem = sem, .seq = seq, .idx = &idx, .id = 3U },
    };

    ek_os_timer_t *t1 = ek_os_timer_create(_order_cb, &items[0]);
    ek_os_timer_t *t2 = ek_os_timer_create(_order_cb, &items[1]);
    ek_os_timer_t *t3 = ek_os_timer_create(_order_cb, &items[2]);
    TMR_CHECK(!ek_is_err(t1) && !ek_is_err(t2) && !ek_is_err(t3), "create 3 timers");

    if (!ek_is_err(t1) && !ek_is_err(t2) && !ek_is_err(t3))
    {
        /* 故意按 60ms -> 20ms -> 40ms 乱序启动，预期按 id 2 -> 3 -> 1 触发 */
        ek_os_timer_start(t1, EK_OS_MSEC(60), 0);
        ek_os_timer_start(t2, EK_OS_MSEC(20), 0);
        ek_os_timer_start(t3, EK_OS_MSEC(40), 0);

        bool all_ok = true;
        for (int i = 0; i < 3; i++)
        {
            if (ek_os_sem_take(sem, EK_OS_MSEC(300))) all_ok = false;
        }
        TMR_CHECK(all_ok && idx == 3U, "all 3 timers fired");
        TMR_CHECK(seq[0] == 2U && seq[1] == 3U && seq[2] == 1U, "expiry order strictly 20ms -> 40ms -> 60ms");
    }

    if (!ek_is_err(t1)) ek_os_timer_destroy(t1);
    if (!ek_is_err(t2)) ek_os_timer_destroy(t2);
    if (!ek_is_err(t3)) ek_os_timer_destroy(t3);
    ek_os_sem_destroy(sem);
}

static void _test_isr_restrictions(void)
{
    EK_LOG_INFO("--- 6. 中断/回调上下文禁止创建销毁校验 ---");

    ek_os_sem_t *sem = ek_os_sem_create(0U);
    TMR_CHECK(!ek_is_err(sem), "create sem for ISR guard test");
    if (ek_is_err(sem)) return;

    isr_guard_ctx_t ctx = {
        .done_sem = sem,
    };

    EK_OS_TIMER_STATIC_BUF(buf);
    ek_os_timer_t *tmr = ek_os_timer_create_static(buf, sizeof(buf), _isr_guard_cb, &ctx);
    TMR_CHECK(!ek_is_err(tmr), "create static timer for ISR guard");
    if (!ek_is_err(tmr))
    {
        ek_os_timer_start(tmr, EK_OS_MSEC(10), 0);
        TMR_CHECK(!ek_os_sem_take(sem, EK_OS_MSEC(200)), "ISR guard callback fired");
        TMR_CHECK(ctx.create_err == -EPERM, "create() in callback -> -EPERM");
        TMR_CHECK(ctx.create_static_err == -EPERM, "create_static() in callback -> -EPERM");
        TMR_CHECK(ctx.destroy_blocked, "destroy() in callback rejected and handle stayed valid");
        ek_os_timer_destroy(tmr);
    }

    ek_os_sem_destroy(sem);
}

int timer_test_run(void)
{
    s_fail_cnt = 0;

    EK_LOG_INFO("========== Timer Test Start ==========");
    _test_create_and_validation();
    _test_oneshot_and_remaining();
    _test_restart_and_stop();
    _test_periodic_and_cb_control();
    _test_multi_timer_order();
    _test_isr_restrictions();

    if (!s_fail_cnt)
    {
        EK_LOG_INFO("========== Timer Test ALL PASS ==========");
        return 0;
    }

    EK_LOG_ERROR("========== Timer Test FAILED (%d) ==========", s_fail_cnt);
    return -1;
}

#endif /* EKCFG_OS == 1 */
