/**
 * @file test_event.c
 * @brief RTOS 事件标志组功能与边界测试
 */

#include "test.h"

#if EKCFG_OS == 1

#    include "ek/os/event.h"
#    include "ek/os/kernel.h"
#    include "ek/os/thread.h"

EK_LOG_MODULE(__FILE_NAME__, EK_LOG_LEVEL_DEBUG);

#    define EV_STACK_SIZE (1024U)
#    define EV_HIGH_PRIO  (4U)
#    define EV_MID_PRIO   (6U)
#    define EV_LOW_PRIO   (8U)

#    define EV_BIT0       (1U << 0)
#    define EV_BIT1       (1U << 1)
#    define EV_BIT2       (1U << 2)
#    define EV_BIT3       (1U << 3)
#    define EV_BIT4       (1U << 4)

static int s_fail_cnt;

#    define EV_CHECK(cond, msg)                  \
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
    ek_os_event_t *ev;
    uint32_t want;
    bool wait_all;
    bool reset;
    int64_t timeout;
    volatile bool entered;
    volatile bool done;
    volatile int err;
    volatile uint32_t got;
} ev_waiter_arg_t;

static void *_waiter_thread(void *arg)
{
    ev_waiter_arg_t *w = (ev_waiter_arg_t *)arg;
    uint32_t got = 0U;

    w->entered = true;
    int err = w->wait_all ? ek_os_event_wait_all(w->ev, w->want, w->reset, w->timeout, &got)
                          : ek_os_event_wait(w->ev, w->want, w->reset, w->timeout, &got);
    w->got = got;
    w->err = err;
    w->done = true;

    return NULL;
}

static void _test_create_and_validation(void)
{
    EK_LOG_INFO("--- 1. 创建/销毁与参数校验 ---");

    /* 静态创建非法参数检查 */
    uint8_t small_buf[4] __EK_ALIGNED(EK_OS_EVENT_STATIC_ALIGN);
    ek_os_event_t *bad = ek_os_event_create_static(NULL, EK_OS_EVENT_STATIC_BUF_SIZE);
    EV_CHECK(ek_is_err(bad) && ek_ptr_err(bad) == -EINVAL, "create_static(NULL) -> -EINVAL");

    bad = ek_os_event_create_static(small_buf, sizeof(small_buf));
    EV_CHECK(ek_is_err(bad) && ek_ptr_err(bad) == -EINVAL, "create_static(small) -> -EINVAL");

    EK_OS_EVENT_STATIC_BUF(static_buf);
    ek_os_event_t *se = ek_os_event_create_static(static_buf, sizeof(static_buf));
    EV_CHECK(!ek_is_err(se), "create_static valid");

    uint32_t got = 0xDEADBEEFU;
    EV_CHECK(ek_os_event_wait(se, 0U, false, 0, &got) == -EINVAL, "wait(events=0) -> -EINVAL");
    EV_CHECK(ek_os_event_wait_all(se, 0U, false, 0, &got) == -EINVAL, "wait_all(events=0) -> -EINVAL");
    EV_CHECK(ek_os_event_wait(se, EV_BIT0, false, 0, &got) == -EAGAIN, "wait(timeout=0, empty) -> -EAGAIN");
    EV_CHECK(ek_os_event_wait_all(se, EV_BIT0 | EV_BIT1, false, 0, &got) == -EAGAIN,
             "wait_all(timeout=0, empty) -> -EAGAIN");

    /* 销毁后静态对象 magic 失效 */
    ek_os_event_destroy(se);
    EV_CHECK(ek_os_event_post(se, EV_BIT0) == -ENOENT, "post after static destroy -> -ENOENT");
    EV_CHECK(ek_os_event_wait(se, EV_BIT0, false, 0, &got) == -ENOENT, "wait after static destroy -> -ENOENT");
}

static void _test_fast_path_and_ops(void)
{
    EK_LOG_INFO("--- 2. 快路径 ANY/ALL 与 set/set_masked/clear ---");

    ek_os_event_t *e = ek_os_event_create();
    EV_CHECK(!ek_is_err(e), "ek_os_event_create");
    if (ek_is_err(e)) return;

    uint32_t got = 0U;

    /* post 增量置位 + ANY 不清位 + got 只返回期望位 */
    EV_CHECK(ek_os_event_post(e, EV_BIT0 | EV_BIT2) == 0, "post(BIT0|BIT2)");
    EV_CHECK(ek_os_event_wait(e, EV_BIT0 | EV_BIT1, false, 0, &got) == 0 && got == EV_BIT0,
             "wait ANY fast path filters got to BIT0");

    /* reset=true 清除已请求的 BIT0，不影响 BIT2 */
    got = 0U;
    EV_CHECK(ek_os_event_wait(e, EV_BIT0, true, 0, &got) == 0 && got == EV_BIT0, "wait ANY reset=true consumes BIT0");
    EV_CHECK(ek_os_event_wait(e, EV_BIT0, false, 0, &got) == -EAGAIN, "BIT0 cleared after reset=true");
    EV_CHECK(ek_os_event_wait(e, EV_BIT2, false, 0, &got) == 0 && got == EV_BIT2, "BIT2 preserved");

    /* wait_all 快路径 */
    EV_CHECK(ek_os_event_wait_all(e, EV_BIT1 | EV_BIT2, false, 0, &got) == -EAGAIN, "wait_all partial -> -EAGAIN");
    EV_CHECK(ek_os_event_post(e, EV_BIT1) == 0, "post(BIT1)");
    got = 0U;
    EV_CHECK(ek_os_event_wait_all(e, EV_BIT1 | EV_BIT2, true, 0, &got) == 0 && got == (EV_BIT1 | EV_BIT2),
             "wait_all fast path match & clear");
    EV_CHECK(ek_os_event_wait(e, EV_BIT1 | EV_BIT2, false, 0, &got) == -EAGAIN, "BIT1|BIT2 cleared");

    /* set_masked 原子局部更新 */
    EV_CHECK(ek_os_event_post(e, EV_BIT0 | EV_BIT1 | EV_BIT3) == 0, "post(BIT0|BIT1|BIT3)");
    EV_CHECK(ek_os_event_set_masked(e, EV_BIT2, EV_BIT1 | EV_BIT2) == 0, "set_masked(BIT2, BIT1|BIT2)");
    got = 0U;
    EV_CHECK(ek_os_event_wait_all(e, EV_BIT0 | EV_BIT2 | EV_BIT3, false, 0, &got) == 0 &&
                 got == (EV_BIT0 | EV_BIT2 | EV_BIT3),
             "set_masked updated BIT1->0, BIT2->1 and kept BIT0|BIT3");
    EV_CHECK(ek_os_event_wait(e, EV_BIT1, false, 0, &got) == -EAGAIN, "set_masked cleared BIT1");

    /* set 全量覆写 + clear 清位 */
    EV_CHECK(ek_os_event_set(e, EV_BIT4) == 0, "set(BIT4) replaces all bits");
    EV_CHECK(ek_os_event_wait(e, EV_BIT0 | EV_BIT2 | EV_BIT3, false, 0, &got) == -EAGAIN, "set cleared old bits");
    EV_CHECK(ek_os_event_wait(e, EV_BIT4, false, 0, &got) == 0 && got == EV_BIT4, "set kept BIT4");
    EV_CHECK(ek_os_event_clear(e, EV_BIT4) == 0, "clear(BIT4)");
    EV_CHECK(ek_os_event_wait(e, EV_BIT4, false, 0, &got) == -EAGAIN, "BIT4 cleared");

    ek_os_event_destroy(e);
}

static void _test_blocking_and_timeout(void)
{
    EK_LOG_INFO("--- 3. 阻塞等待（ALL）与超时 ---");

    ek_os_event_t *e = ek_os_event_create();
    EV_CHECK(!ek_is_err(e), "create event for blocking test");
    if (ek_is_err(e)) return;

    /* 超时返回 -ETIMEDOUT */
    uint32_t got = 0x1234U;
    EV_CHECK(ek_os_event_wait(e, EV_BIT0, true, EK_OS_MSEC(20), &got) == -ETIMEDOUT, "wait timeout -> -ETIMEDOUT");

    /* 阻塞等 ALL：先发 BIT0 不应唤醒，再发 BIT1 后唤醒并清位 */
    ev_waiter_arg_t w = {
        .ev = e,
        .want = EV_BIT0 | EV_BIT1,
        .wait_all = true,
        .reset = true,
        .timeout = EK_OS_MSEC(200),
    };
    int tid = ek_os_thread_create("ev_all", _waiter_thread, &w, EV_HIGH_PRIO, EV_STACK_SIZE);
    EV_CHECK(tid > 0, "create waiter thread");

    ek_os_thread_sleep(EK_OS_MSEC(10));
    EV_CHECK(w.entered && !w.done, "waiter blocked on wait_all");

    ek_os_event_post(e, EV_BIT0);
    ek_os_thread_sleep(EK_OS_MSEC(10));
    EV_CHECK(!w.done, "partial post(BIT0) does not wake wait_all");

    ek_os_event_post(e, EV_BIT1 | EV_BIT3);
    ek_os_thread_join(tid, EK_OS_FOREVER, NULL);
    EV_CHECK(w.done && w.err == 0 && w.got == (EV_BIT0 | EV_BIT1), "second post(BIT1) woke wait_all with BIT0|BIT1");

    /* 确认 BIT0|BIT1 已由 post 原子清掉，未请求的 BIT3 仍保留 */
    got = 0U;
    EV_CHECK(ek_os_event_wait(e, EV_BIT0 | EV_BIT1, false, 0, &got) == -EAGAIN, "wait_all reset cleared BIT0|BIT1");
    EV_CHECK(ek_os_event_wait(e, EV_BIT3, false, 0, &got) == 0 && got == EV_BIT3, "unrequested BIT3 preserved");

    ek_os_event_destroy(e);
}

static void _test_broadcast_and_unified_clear(void)
{
    EK_LOG_INFO("--- 4. 多等待者广播唤醒与统一清位 ---");

    ek_os_event_t *e = ek_os_event_create();
    EV_CHECK(!ek_is_err(e), "create event for broadcast test");
    if (ek_is_err(e)) return;

    ev_waiter_arg_t w_hi = {
        .ev = e,
        .want = EV_BIT0 | EV_BIT1,
        .wait_all = false,
        .reset = true,
        .timeout = EK_OS_MSEC(200),
    };
    ev_waiter_arg_t w_lo = {
        .ev = e,
        .want = EV_BIT0 | EV_BIT2,
        .wait_all = false,
        .reset = true,
        .timeout = EK_OS_MSEC(200),
    };

    int tid_hi = ek_os_thread_create("ev_hi", _waiter_thread, &w_hi, EV_HIGH_PRIO, EV_STACK_SIZE);
    int tid_lo = ek_os_thread_create("ev_lo", _waiter_thread, &w_lo, EV_LOW_PRIO, EV_STACK_SIZE);
    EV_CHECK(tid_hi > 0 && tid_lo > 0, "create high/low priority waiters");

    ek_os_thread_sleep(EK_OS_MSEC(10));
    EV_CHECK(w_hi.entered && !w_hi.done && w_lo.entered && !w_lo.done, "both waiters blocked");

    /* 一次 post(BIT0) 应同时唤醒两个都带 reset=true 的等待者，最后统一清掉 BIT0 */
    ek_os_event_post(e, EV_BIT0);
    ek_os_thread_join(tid_hi, EK_OS_FOREVER, NULL);
    ek_os_thread_join(tid_lo, EK_OS_FOREVER, NULL);

    EV_CHECK(w_hi.done && w_hi.err == 0 && w_hi.got == EV_BIT0, "high-prio waiter woke with BIT0");
    EV_CHECK(w_lo.done && w_lo.err == 0 && w_lo.got == EV_BIT0, "low-prio waiter also woke with BIT0");

    uint32_t got = 0U;
    EV_CHECK(ek_os_event_wait(e, EV_BIT0, false, 0, &got) == -EAGAIN, "BIT0 cleared after broadcast");

    ek_os_event_destroy(e);
}

static void _test_interrupt_and_destroy(void)
{
    EK_LOG_INFO("--- 5. interrupt 打断与 destroy 取消 ---");

    ek_os_event_t *e = ek_os_event_create();
    EV_CHECK(!ek_is_err(e), "create event for interrupt/destroy test");
    if (ek_is_err(e)) return;

    /* 测试 ek_os_thread_interrupt() 打断阻塞等待 */
    ev_waiter_arg_t w_intr = {
        .ev = e,
        .want = EV_BIT0,
        .wait_all = false,
        .reset = true,
        .timeout = EK_OS_FOREVER,
    };
    int tid_intr = ek_os_thread_create("ev_intr", _waiter_thread, &w_intr, EV_MID_PRIO, EV_STACK_SIZE);
    EV_CHECK(tid_intr > 0, "create interruptible waiter");

    ek_os_thread_sleep(EK_OS_MSEC(10));
    EV_CHECK(ek_os_thread_interrupt(tid_intr) == 0, "ek_os_thread_interrupt");
    ek_os_thread_join(tid_intr, EK_OS_FOREVER, NULL);
    EV_CHECK(w_intr.done && w_intr.err == -EINTR, "waiter returned -EINTR");

    /* 测试 ek_os_event_destroy() 唤醒并返回 -ECANCELED */
    ev_waiter_arg_t w_dest = {
        .ev = e,
        .want = EV_BIT1,
        .wait_all = false,
        .reset = false,
        .timeout = EK_OS_FOREVER,
    };
    int tid_dest = ek_os_thread_create("ev_dest", _waiter_thread, &w_dest, EV_MID_PRIO, EV_STACK_SIZE);
    EV_CHECK(tid_dest > 0, "create destroy-cancel waiter");

    ek_os_thread_sleep(EK_OS_MSEC(10));
    ek_os_event_destroy(e);
    ek_os_thread_join(tid_dest, EK_OS_FOREVER, NULL);
    EV_CHECK(w_dest.done && w_dest.err == -ECANCELED, "waiter returned -ECANCELED on destroy");
}

int event_test_run(void)
{
    s_fail_cnt = 0;

    EK_LOG_INFO("========== Event Test Start ==========");
    _test_create_and_validation();
    _test_fast_path_and_ops();
    _test_blocking_and_timeout();
    _test_broadcast_and_unified_clear();
    _test_interrupt_and_destroy();

    if (s_fail_cnt == 0)
    {
        EK_LOG_INFO("========== Event Test ALL PASS ==========");
        return 0;
    }

    EK_LOG_ERROR("========== Event Test FAILED (%d) ==========", s_fail_cnt);
    return -1;
}

#endif /* EKCFG_OS == 1 */
