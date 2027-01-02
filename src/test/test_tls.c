/**
 * @file test_tls.c
 * @brief RTOS 线程局部存储（TLS）自检：_Thread_local 初值/清零/对齐、每线程 errno 与 libc 互通、抢占隔离及退出回收零泄漏
 */

#include "test.h"

#if (EKCFG_OS == 1) && (EKCFG_OS_TLS == 1)

#    include <errno.h>
#    include <stdlib.h>

#    include "ek/os/barrier.h"
#    include "ek/os/kernel.h"
#    include "ek/os/sem.h"
#    include "ek/os/thread.h"

EK_LOG_MODULE(__FILE_NAME__, EK_LOG_LEVEL_DEBUG);

#    define TLS_MAGIC_INIT (0x5A6B7C8DU)
#    define TLS_WORKERS    (4U)
#    define TLS_ROUNDS     (64U)
#    define TLS_PRIO_WORK  (6U)
#    define TLS_STACK_SIZE (768U)

/* 覆盖非零初值（.tdata）、零初值（.tbss）、16 字节过对齐与全局非静态线程局部变量 */
static _Thread_local uint32_t s_tl_magic = TLS_MAGIC_INIT;
static _Thread_local uint64_t s_tl_acc64;
static _Thread_local uint8_t s_tl_aligned16[16] __EK_ALIGNED(16) = { 0x11U, 0x22U, 0x33U, 0x44U };
_Thread_local int g_tl_common_val;

typedef struct
{
    uint32_t id;
    int err_code;
    uintptr_t magic_addr;
    uintptr_t errno_addr;
    bool ok;
} tls_worker_ctx_t;

static ek_os_barrier_t *s_tls_bar;
static uint8_t s_static_tls_thrd_buf[EK_ALIGN_UP(TLS_STACK_SIZE, 8) + EK_OS_THREAD_TCB_SIZE] __EK_ALIGNED(8);

static void *_tls_worker(void *arg)
{
    tls_worker_ctx_t *ctx = (tls_worker_ctx_t *)arg;
    bool pass = true;

    /* 1. 校验每个新建线程拿到的都是干净初值 */
    if (s_tl_magic != TLS_MAGIC_INIT) pass = false;
    if (s_tl_acc64) pass = false;
    if (g_tl_common_val) pass = false;
    if ((uintptr_t)&s_tl_aligned16[0] & 15U) pass = false;
    if ((s_tl_aligned16[0] != 0x11U) || (s_tl_aligned16[3] != 0x44U) || s_tl_aligned16[15]) pass = false;
    if (errno) pass = false;

    ctx->magic_addr = (uintptr_t)&s_tl_magic;
    ctx->errno_addr = (uintptr_t)&errno;

    /* 2. 验证与 libc 内部 errno 共享同一线程私有槽位（strtoul 溢出写入 ERANGE） */
    unsigned long ovf = strtoul("999999999999999999999999999999", NULL, 10);
    __EK_UNUSED(ovf);
    if (errno != ERANGE) pass = false;

    /* 写入本线程独有的错误码与初值，对齐到屏障等待其它线程同时并发修改 */
    errno = ctx->err_code;
    g_tl_common_val = (int)(ctx->id * 100U + 7U);
    ek_os_barrier_wait(s_tls_bar, EK_OS_FOREVER);

    /* 3. 多轮主动让出与休眠交错切换，验证 TLS 变量与 errno 互不串扰 */
    uint64_t expect_acc = 0ULL;
    for (uint32_t r = 1U; r <= TLS_ROUNDS; r++)
    {
        s_tl_magic ^= (ctx->id << 16U) ^ r;
        s_tl_acc64 += (uint64_t)ctx->id * 1000ULL + r;
        expect_acc += (uint64_t)ctx->id * 1000ULL + r;
        s_tl_aligned16[ctx->id & 15U] = (uint8_t)(r + ctx->id);

        if (r & 1U)
        {
            ek_os_thread_yield();
        }
        else if (!(r & 15U))
        {
            ek_os_thread_sleep(EK_OS_MSEC(1));
        }

        if (errno != ctx->err_code)
        {
            pass = false;
            break;
        }
        if (g_tl_common_val != (int)(ctx->id * 100U + 7U))
        {
            pass = false;
            break;
        }
        if (s_tl_acc64 != expect_acc)
        {
            pass = false;
            break;
        }
        if (s_tl_aligned16[ctx->id & 15U] != (uint8_t)(r + ctx->id))
        {
            pass = false;
            break;
        }
    }

    ctx->ok = pass;
    return pass ? (void *)(intptr_t)1 : NULL;
}

static void *_reap_worker(void *arg)
{
    uint32_t seq = (uint32_t)(uintptr_t)arg;
    if ((s_tl_magic != TLS_MAGIC_INIT) || s_tl_acc64 || errno)
    {
        return NULL;
    }

    s_tl_magic = 0xCAFE0000U | seq;
    s_tl_acc64 = (uint64_t)seq << 32U;
    s_tl_aligned16[0] = (uint8_t)seq;
    g_tl_common_val = (int)seq;
    errno = EAGAIN;

    if ((s_tl_magic != (0xCAFE0000U | seq)) || (errno != EAGAIN))
    {
        return NULL;
    }
    return (void *)(intptr_t)1;
}

int tls_test_run(void)
{
    int fails = 0;
    EK_LOG_INFO("==== tls_test started ====");

    int saved_errno = errno;
    uint32_t saved_magic = s_tl_magic;
    errno = EPERM;
    s_tl_magic = 0x13572468U;

    s_tls_bar = ek_os_barrier_create(TLS_WORKERS);
    if (ek_is_err_or_null(s_tls_bar))
    {
        EK_LOG_ERROR("FAIL: create barrier for tls_test");
        errno = saved_errno;
        s_tl_magic = saved_magic;
        return 1;
    }

    tls_worker_ctx_t ctx[TLS_WORKERS];
    int tids[TLS_WORKERS];
    const int err_codes[TLS_WORKERS] = { EINVAL, ENOENT, EBUSY, ETIMEDOUT };

    for (uint32_t i = 0U; i < TLS_WORKERS; i++)
    {
        memset(&ctx[i], 0, sizeof(ctx[i]));
        ctx[i].id = i + 1U;
        ctx[i].err_code = err_codes[i];

        if (!i)
        {
            tids[i] = ek_os_thread_create_static(
                "tls_stat", _tls_worker, &ctx[i], TLS_PRIO_WORK, s_static_tls_thrd_buf, sizeof(s_static_tls_thrd_buf));
        }
        else
        {
            tids[i] = ek_os_thread_create("tls_dyn", _tls_worker, &ctx[i], TLS_PRIO_WORK, TLS_STACK_SIZE);
        }

        if (tids[i] <= 0)
        {
            EK_LOG_ERROR("FAIL: create tls worker %u -> %d", (unsigned int)i, tids[i]);
            fails++;
        }
    }

    for (uint32_t i = 0U; i < TLS_WORKERS; i++)
    {
        if (tids[i] > 0)
        {
            void *ret = NULL;
            int jerr = ek_os_thread_join(tids[i], EK_OS_SEC(5), &ret);
            if (jerr || !ret || !ctx[i].ok)
            {
                EK_LOG_ERROR("FAIL: worker %u failed (join=%d ok=%d)", (unsigned int)i, jerr, (int)ctx[i].ok);
                fails++;
            }
        }
    }

    ek_os_barrier_destroy(s_tls_bar);
    s_tls_bar = NULL;

    /* 校验各并发线程的 TLS 变量地址与 errno 地址两两互异 */
    bool distinct_addrs = true;
    for (uint32_t i = 0U; i < TLS_WORKERS; i++)
    {
        if (!ctx[i].magic_addr || !ctx[i].errno_addr || (ctx[i].magic_addr == (uintptr_t)&s_tl_magic) ||
            (ctx[i].errno_addr == (uintptr_t)&errno))
        {
            distinct_addrs = false;
        }
        for (uint32_t j = i + 1U; j < TLS_WORKERS; j++)
        {
            if ((ctx[i].magic_addr == ctx[j].magic_addr) || (ctx[i].errno_addr == ctx[j].errno_addr))
            {
                distinct_addrs = false;
            }
        }
    }

    if (distinct_addrs)
    {
        EK_LOG_INFO("PASS: per-thread _Thread_local & errno addresses are isolated");
    }
    else
    {
        EK_LOG_ERROR("FAIL: duplicate TLS or errno addresses across threads");
        fails++;
    }

    /* 校验调用者线程自身的 TLS 与 errno 未被子线程污染 */
    if ((errno == EPERM) && (s_tl_magic == 0x13572468U))
    {
        EK_LOG_INFO("PASS: caller thread TLS & errno preserved across switches");
    }
    else
    {
        EK_LOG_ERROR(
            "FAIL: caller thread TLS/errno corrupted (errno=%d magic=0x%08lx)", errno, (unsigned long)s_tl_magic);
        fails++;
    }

#    if EKCFG_HEAP_TLSF == 1
    /* 连续创建并回收 16 次线程，验证 TLS / emutls 资源在 join 后零内存泄漏 */
    size_t heap_baseline = 0U;
    bool reap_ok = true;

    for (uint32_t i = 0U; i < 16U; i++)
    {
        int tid =
            ek_os_thread_create("tls_reap", _reap_worker, (void *)(uintptr_t)(i + 1U), TLS_PRIO_WORK, TLS_STACK_SIZE);
        void *ret = NULL;
        if ((tid <= 0) || ek_os_thread_join(tid, EK_OS_SEC(2), &ret) || !ret)
        {
            reap_ok = false;
            break;
        }
        if (!i)
        {
            heap_baseline = ek_heap_used();
        }
    }

    size_t heap_after = ek_heap_used();
    if (reap_ok && (heap_after == heap_baseline))
    {
        EK_LOG_INFO("PASS: TLS repeated create/join zero heap leak (used=%lu)", (unsigned long)heap_after);
    }
    else
    {
        EK_LOG_ERROR("FAIL: TLS create/join leak or error (ok=%d base=%lu after=%lu)",
                     (int)reap_ok,
                     (unsigned long)heap_baseline,
                     (unsigned long)heap_after);
        fails++;
    }
#    endif

    errno = saved_errno;
    s_tl_magic = saved_magic;

    if (!fails)
    {
        EK_LOG_INFO("==== tls_test ALL PASS ====");
    }
    else
    {
        EK_LOG_ERROR("==== tls_test FAILED (%d) ====", fails);
    }
    return fails;
}

#endif /* (EKCFG_OS == 1) && (EKCFG_OS_TLS == 1) */
