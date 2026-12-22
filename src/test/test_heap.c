#include "test.h"

#if EKCFG_HEAP_TLSF == 1

#    include "ek/core/io.h"
#    include "ek_soc.h"

EK_LOG_FILE_TAG("test_heap.c");

/* 四种静态定义宏全部实测：不同大小、不同链接段、自动推导与显式 FL/SL */
EK_DEFINE_HEAP(static_heap, 4096U);
EK_DEFINE_HEAP_IN(section_heap, 2048U, ".bss.test_heap");
EK_DEFINE_HEAP_EX(tiny_ex_heap, 1024U, 10, 1);
EK_DEFINE_HEAP_IN_EX(custom_ex_heap, 8192U, ".bss.test_heap_ex", 14, 3);

/* ========== DWT 纳秒级耗时统计辅助 ========== */

typedef struct
{
    uint64_t sum;
    uint32_t min;
    uint32_t max;
    uint32_t count;
} _heap_dwt_stat_t;

static uint32_t s_dwt_overhead;
static uint32_t s_dwt_core_hz;

static inline uint32_t _dwt_now(void)
{
    __asm__ volatile("" ::: "memory");
    uint32_t c = DWT->CYCCNT;
    __asm__ volatile("" ::: "memory");
    return c;
}

static void _dwt_init(void)
{
    CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
    DWT->CYCCNT = 0U;
    DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;
    __DSB();
    __ISB();

    s_dwt_core_hz = SystemCoreClock ? SystemCoreClock : 240000000U;

    uint32_t min_ov = UINT32_MAX;
    for (uint32_t i = 0U; i < 256U; ++i)
    {
        uint32_t t0 = _dwt_now();
        uint32_t t1 = _dwt_now();
        uint32_t diff = t1 - t0;
        if (diff < min_ov) min_ov = diff;
    }
    s_dwt_overhead = min_ov;
}

static inline uint32_t _cyc_to_ns(uint32_t cyc)
{
    return (uint32_t)(((uint64_t)cyc * 1000000000ULL + (s_dwt_core_hz / 2U)) / s_dwt_core_hz);
}

static void _dwt_stat_init(_heap_dwt_stat_t *st)
{
    st->sum = 0ULL;
    st->min = UINT32_MAX;
    st->max = 0U;
    st->count = 0U;
}

static void _dwt_stat_record(_heap_dwt_stat_t *st, uint32_t raw_cyc)
{
    uint32_t delta = (raw_cyc > s_dwt_overhead) ? (raw_cyc - s_dwt_overhead) : 0U;
    st->sum += delta;
    if (delta < st->min) st->min = delta;
    if (delta > st->max) st->max = delta;
    st->count++;
}

static void _dwt_stat_print(const char *name, const _heap_dwt_stat_t *st)
{
    uint32_t avg = st->count ? (uint32_t)(st->sum / st->count) : 0U;
    ek_printf("  %-30s | %6lu | %6lu | %6lu | %7lu | %7lu | %7lu" CRLF,
              name,
              (unsigned long)avg,
              (unsigned long)st->min,
              (unsigned long)st->max,
              (unsigned long)_cyc_to_ns(avg),
              (unsigned long)_cyc_to_ns(st->min),
              (unsigned long)_cyc_to_ns(st->max));
}

static void _bench_ek_heap_ops(const char *prefix, ek_heap_t *h)
{
    enum
    {
        WARMUP = 16,
        ITERS = 256
    };

    _heap_dwt_stat_t st_alloc64, st_free64, st_memalign, st_realloc;
    _dwt_stat_init(&st_alloc64);
    _dwt_stat_init(&st_free64);
    _dwt_stat_init(&st_memalign);
    _dwt_stat_init(&st_realloc);

    for (int i = 0; i < WARMUP + ITERS; ++i)
    {
        uint32_t t0 = _dwt_now();
        void *p = ek_heap_alloc(h, 64U);
        uint32_t t1 = _dwt_now();
        TEST_ASSERT(p != NULL, "bench ek_heap_alloc(64) failed");

        uint32_t t2 = _dwt_now();
        ek_heap_free(h, p);
        uint32_t t3 = _dwt_now();

        if (i >= WARMUP)
        {
            _dwt_stat_record(&st_alloc64, t1 - t0);
            _dwt_stat_record(&st_free64, t3 - t2);
        }
    }

    for (int i = 0; i < WARMUP + ITERS; ++i)
    {
        uint32_t t0 = _dwt_now();
        void *p = ek_heap_memalign(h, 32U, 128U);
        uint32_t t1 = _dwt_now();
        TEST_ASSERT(p != NULL, "bench ek_heap_memalign failed");
        ek_heap_free(h, p);

        if (i >= WARMUP)
        {
            _dwt_stat_record(&st_memalign, t1 - t0);
        }
    }

    for (int i = 0; i < WARMUP + ITERS; ++i)
    {
        void *p = ek_heap_alloc(h, 64U);
        TEST_ASSERT(p != NULL, "bench ek_heap_realloc pre-alloc failed");

        uint32_t t0 = _dwt_now();
        void *np = ek_heap_realloc(h, p, 256U);
        uint32_t t1 = _dwt_now();
        TEST_ASSERT(np != NULL, "bench ek_heap_realloc failed");
        ek_heap_free(h, np);

        if (i >= WARMUP)
        {
            _dwt_stat_record(&st_realloc, t1 - t0);
        }
    }

    char label[40];
    ek_snprintf(label, sizeof(label), "%s alloc(64)", prefix);
    _dwt_stat_print(label, &st_alloc64);
    ek_snprintf(label, sizeof(label), "%s free(64)", prefix);
    _dwt_stat_print(label, &st_free64);
    ek_snprintf(label, sizeof(label), "%s memalign(32,128)", prefix);
    _dwt_stat_print(label, &st_memalign);
    ek_snprintf(label, sizeof(label), "%s realloc(64->256)", prefix);
    _dwt_stat_print(label, &st_realloc);
}

static void _bench_heap_dwt(void)
{
    enum
    {
        WARMUP = 16,
        ITERS = 256
    };

    _dwt_init();
    TEST_ASSERT(_dwt_now() != 0U || _dwt_now() != 0U, "DWT CYCCNT not running");

    ek_printf(CRLF "==== ek_heap DWT latency (%s, %lu MHz, iters=%u, ov=%lu cyc) ====" CRLF,
              ek_build_mode_str(),
              (unsigned long)(s_dwt_core_hz / 1000000U),
              (unsigned)ITERS,
              (unsigned long)s_dwt_overhead);
    ek_printf("  %-30s | %6s | %6s | %6s | %7s | %7s | %7s" CRLF,
              "Operation",
              "avg(c)",
              "min(c)",
              "max(c)",
              "avg(ns)",
              "min(ns)",
              "max(ns)");
    ek_printf("  -------------------------------+--------+--------+--------+---------+---------+---------" CRLF);

    _heap_dwt_stat_t st_def_alloc64, st_def_free64;
    _dwt_stat_init(&st_def_alloc64);
    _dwt_stat_init(&st_def_free64);

    for (int i = 0; i < WARMUP + ITERS; ++i)
    {
        uint32_t t0 = _dwt_now();
        void *p = ek_malloc(64U);
        uint32_t t1 = _dwt_now();
        TEST_ASSERT(p != NULL, "bench ek_malloc(64) failed");

        uint32_t t2 = _dwt_now();
        ek_free(p);
        uint32_t t3 = _dwt_now();

        if (i >= WARMUP)
        {
            _dwt_stat_record(&st_def_alloc64, t1 - t0);
            _dwt_stat_record(&st_def_free64, t3 - t2);
        }
    }

    _dwt_stat_print("default ek_malloc(64)", &st_def_alloc64);
    _dwt_stat_print("default ek_free(64)", &st_def_free64);

    _bench_ek_heap_ops("static_heap(4K)", static_heap);
    _bench_ek_heap_ops("custom_ex(8K,14/3)", custom_ex_heap);

    ek_printf("============================================================================================" CRLF);
}

/* ========== 功能与压力测试 ========== */

static uint32_t s_heap_rng = 0x20261221U;

static uint32_t _next_rand(void)
{
    uint32_t x = s_heap_rng;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    s_heap_rng = x;
    return x;
}

static void _stress_ek_heap(const char *tag, ek_heap_t *h)
{
    const size_t unused0 = ek_heap_get_unused(h);
    const size_t total = ek_heap_get_total_size(h);
    TEST_ASSERT(total > 0U && unused0 > 0U, "heap initial size invalid");
    TEST_ASSERT_EQ(ek_heap_get_used(h), 0U, "heap should start empty");

    enum
    {
        NSLOTS = 12
    };
    void *ptrs[NSLOTS] = { 0 };
    size_t sizes[NSLOTS] = { 0 };
    uint8_t tags[NSLOTS] = { 0 };

    size_t max_alloc = total / 10U;
    if (max_alloc < 24U) max_alloc = 24U;
    if (max_alloc > 384U) max_alloc = 384U;

    for (int iter = 0; iter < 200; ++iter)
    {
        int idx = (int)(_next_rand() % NSLOTS);
        uint32_t op = _next_rand() % 4U;
        if (ptrs[idx] == NULL)
        {
            size_t sz = (_next_rand() % max_alloc) + 1U;
            if (op == 0U)
            {
                size_t align = (size_t)1U << ((_next_rand() % 4U) + 3U); /* 8..64 */
                ptrs[idx] = ek_heap_memalign(h, align, sz);
                if (ptrs[idx]) TEST_ASSERT(((uintptr_t)ptrs[idx] % align) == 0U, "ek_heap_memalign misaligned");
            }
            else if (op == 1U)
            {
                ptrs[idx] = ek_heap_calloc(h, sz, 1U);
                if (ptrs[idx])
                {
                    const uint8_t *b = (const uint8_t *)ptrs[idx];
                    for (size_t k = 0; k < sz; ++k) TEST_ASSERT_EQ(b[k], 0U, "ek_heap_calloc not zeroed");
                }
            }
            else
            {
                ptrs[idx] = ek_heap_alloc(h, sz);
            }
            if (ptrs[idx])
            {
                sizes[idx] = sz;
                tags[idx] = (uint8_t)((iter & 0xFF) | 1U);
                memset(ptrs[idx], tags[idx], sz);
            }
        }
        else if (op == 0U)
        {
            size_t new_sz = (_next_rand() % max_alloc) + 1U;
            size_t keep = (sizes[idx] < new_sz) ? sizes[idx] : new_sz;
            uint8_t *np = (uint8_t *)ek_heap_realloc(h, ptrs[idx], new_sz);
            if (np)
            {
                for (size_t k = 0; k < keep; ++k) TEST_ASSERT_EQ(np[k], tags[idx], "ek_heap_realloc corrupted");
                ptrs[idx] = np;
                sizes[idx] = new_sz;
                memset(np, tags[idx], new_sz);
            }
        }
        else
        {
            const uint8_t *p = (const uint8_t *)ptrs[idx];
            for (size_t k = 0; k < sizes[idx]; ++k) TEST_ASSERT_EQ(p[k], tags[idx], "payload corrupted");
            ek_heap_free_safely(h, ptrs[idx]);
            sizes[idx] = 0U;
        }
    }

    for (int i = 0; i < NSLOTS; ++i)
    {
        if (ptrs[i])
        {
            const uint8_t *p = (const uint8_t *)ptrs[i];
            for (size_t k = 0; k < sizes[i]; ++k) TEST_ASSERT_EQ(p[k], tags[i], "payload corrupted at cleanup");
            ek_heap_free_safely(h, ptrs[i]);
        }
    }

    TEST_ASSERT_EQ(ek_heap_get_used(h), 0U, "ek_heap leaked used bytes");
    TEST_ASSERT_EQ(ek_heap_get_unused(h), unused0, "ek_heap unused did not recover");
    TEST_ASSERT_EQ(tlsf_check(h->tlsf), 0, "ek_heap tlsf_check failed");

    EK_LOG_INFO("ek_heap[%s] total=%uB ctrl=%uB max_blk=%uB PASS",
                tag,
                (unsigned)total,
                (unsigned)tlsf_size_of(h->tlsf),
                (unsigned)tlsf_block_size_max_of(h->tlsf));
}

void heap_test(void)
{
    TEST_ASSERT(ek_static_alloc_get_init_error() == 0, "static alloc init failed");
    TEST_ASSERT(static_heap != NULL, "EK_DEFINE_HEAP handle is NULL");
    TEST_ASSERT(section_heap != NULL, "EK_DEFINE_HEAP_IN handle is NULL");
    TEST_ASSERT(tiny_ex_heap != NULL, "EK_DEFINE_HEAP_EX handle is NULL");
    TEST_ASSERT(custom_ex_heap != NULL, "EK_DEFINE_HEAP_IN_EX handle is NULL");

    /* ========== 1. 验证默认堆与 ek_heap_default() 一致 ========== */
    ek_heap_t *def = ek_heap_default();
    TEST_ASSERT(def != NULL, "ek_heap_default returned NULL");
    const size_t def_used0 = ek_heap_used();
    const size_t def_unused0 = ek_heap_unused();
    TEST_ASSERT_EQ(ek_heap_get_total_size(def), ek_heap_total_size(), "default total mismatch");
    TEST_ASSERT_EQ(ek_heap_get_used(def), def_used0, "default used mismatch");
    TEST_ASSERT_EQ(ek_heap_get_unused(def), def_unused0, "default unused mismatch");

    ek_heap_stat_t st = { 0 };
    TEST_ASSERT_EQ(ek_heap_get_stat(def, &st), 0, "ek_heap_get_stat(def) failed");
    TEST_ASSERT_EQ(st.total, ek_heap_total_size(), "def stat.total mismatch");
    TEST_ASSERT_EQ(st.used, def_used0, "def stat.used mismatch");
    TEST_ASSERT_EQ(st.unused, def_unused0, "def stat.unused mismatch");

    /* ========== 2. 验证每个独立堆拥有独立的 TLSF 控制块规格 ========== */
    /* tiny_ex_heap(10,1)=124B < section_heap(auto 11,2)=188B < static_heap(auto 12,2)=208B < custom_ex(14,3)=388B */
    TEST_ASSERT_EQ(tlsf_size_of(tiny_ex_heap->tlsf), tlsf_size(10, 1), "tiny_ex_heap ctrl mismatch");
    TEST_ASSERT_EQ(tlsf_size_of(section_heap->tlsf), tlsf_size(11, 2), "section_heap ctrl mismatch");
    TEST_ASSERT_EQ(tlsf_size_of(static_heap->tlsf), tlsf_size(12, 2), "static_heap ctrl mismatch");
    TEST_ASSERT_EQ(tlsf_size_of(custom_ex_heap->tlsf), tlsf_size(14, 3), "custom_ex_heap ctrl mismatch");
    TEST_ASSERT_EQ(tlsf_block_size_max_of(custom_ex_heap->tlsf), 16384U, "custom_ex_heap max_blk mismatch");

    /* ========== 3. 四组静态定义堆各自压测并验证与默认堆完全隔离 ========== */
    _stress_ek_heap("static_4K", static_heap);
    _stress_ek_heap("section_2K", section_heap);
    _stress_ek_heap("tiny_ex_1K", tiny_ex_heap);
    _stress_ek_heap("custom_ex_8K", custom_ex_heap);

    TEST_ASSERT_EQ(ek_heap_used(), def_used0, "custom heaps touched default heap used");
    TEST_ASSERT_EQ(ek_heap_unused(), def_unused0, "custom heaps touched default heap unused");

    /* ========== 4. 独立堆扩池（验证 custom_ex_heap(FL=14) 可挂 12KB 副池，超 8KB 初始大小） ========== */
    static EK_HEAP_STATIC_BUF(s_extra_pool, 12288U);
    pool_t ep = ek_heap_pool_add(custom_ex_heap, s_extra_pool, sizeof(s_extra_pool));
    TEST_ASSERT(ep != NULL, "ek_heap_pool_add 12KB to FL=14 heap failed");
    TEST_ASSERT(ek_pool_total_size(ep) > 12000U, "extra pool total too small");
    TEST_ASSERT_EQ(ek_pool_used(ep), 0U, "extra pool should start unused");
    void *big = ek_heap_alloc(custom_ex_heap, 10000U);
    TEST_ASSERT(big != NULL, "alloc 10KB from 12KB extra pool failed");
    TEST_ASSERT(ek_pool_used(ep) >= 10000U, "10KB alloc not served from extra pool");
    ek_heap_free_safely(custom_ex_heap, big);
    TEST_ASSERT_EQ(ek_pool_used(ep), 0U, "extra pool leaked");
    ek_heap_pool_remove(custom_ex_heap, ep);

    /* 同样的 12KB 副池挂到 tiny_ex_heap(FL=10, max=1KB) 必须安全拒绝 */
    TEST_ASSERT(ek_heap_pool_add(tiny_ex_heap, s_extra_pool, sizeof(s_extra_pool)) == NULL,
                "12KB pool on FL=10 heap should be rejected");

    /* ========== 5. 手动 ek_heap_create_static_ex + destroy 后拒绝访问 ========== */
    static EK_HEAP_STATIC_BUF(s_local_buf, 1024U);
    const ek_heap_cfg_t cfg = { .max_pool_size = 4096U, .fl_index_max = 0U, .sl_index_log2 = 1U };
    ek_heap_t *lh = ek_heap_create_static_ex(s_local_buf, sizeof(s_local_buf), &cfg);
    TEST_ASSERT(!ek_is_err(lh), "ek_heap_create_static_ex failed");
    TEST_ASSERT_EQ(tlsf_block_size_max_of(lh->tlsf), 4096U, "max_pool_size auto fl mismatch");
    TEST_ASSERT_EQ(tlsf_size_of(lh->tlsf), tlsf_size(12, 1), "explicit sl=1 ctrl mismatch");

    void *lp = ek_heap_alloc(lh, 64U);
    TEST_ASSERT(lp != NULL, "alloc on local heap failed");
    ek_heap_free(lh, lp);

    ek_heap_t *stale = lh;
    ek_heap_destroy_safely(lh);
    TEST_ASSERT(lh == NULL, "ek_heap_destroy_safely did not clear handle");
    TEST_ASSERT(ek_heap_alloc(stale, 16U) == NULL, "alloc on destroyed heap should fail");
    TEST_ASSERT(ek_heap_calloc(stale, 2U, 8U) == NULL, "calloc on destroyed heap should fail");
    TEST_ASSERT(ek_heap_memalign(stale, 8U, 16U) == NULL, "memalign on destroyed heap should fail");
    TEST_ASSERT(ek_heap_realloc(stale, NULL, 16U) == NULL, "realloc on destroyed heap should fail");
    TEST_ASSERT_EQ(ek_heap_get_total_size(stale), 0U, "total_size on destroyed heap should be 0");
    TEST_ASSERT_EQ(ek_heap_get_unused(stale), 0U, "unused on destroyed heap should be 0");
    TEST_ASSERT_EQ(ek_heap_get_used(stale), 0U, "used on destroyed heap should be 0");
    TEST_ASSERT_EQ(ek_heap_get_stat(stale, &st), -ENOENT, "get_stat on destroyed heap should return -ENOENT");
    ek_heap_free(stale, (void *)0x1234U);
    ek_heap_destroy(stale);

    /* ========== 6. 参数与边界校验 ========== */
    const size_t min_10_1 = ek_heap_min_size(10, 1);
    TEST_ASSERT_EQ(min_10_1, ek_heap_min_size(0, 0), "ek_heap_min_size(0,0) mismatch");
    TEST_ASSERT_EQ(ek_heap_min_size(9, 2), 0U, "ek_heap_min_size invalid fl should be 0");
    TEST_ASSERT_EQ(ek_heap_min_size(12, 6), 0U, "ek_heap_min_size invalid sl should be 0");
    TEST_ASSERT_EQ(
        ek_ptr_err(ek_heap_create_static(NULL, 1024U)), -EINVAL, "create_static(NULL) should return -EINVAL");
    TEST_ASSERT_EQ(ek_ptr_err(ek_heap_create_static(s_local_buf + 1U, sizeof(s_local_buf) - 1U)),
                   -EINVAL,
                   "unaligned create_static should return -EINVAL");
    const ek_heap_cfg_t cfg_min = { .max_pool_size = 0U, .fl_index_max = 10U, .sl_index_log2 = 1U };
    TEST_ASSERT_EQ(ek_ptr_err(ek_heap_create_static_ex(s_local_buf, min_10_1 - 1U, &cfg_min)),
                   -EINVAL,
                   "below min_size should return -EINVAL");
    ek_heap_t *exact_min = ek_heap_create_static_ex(s_local_buf, min_10_1, &cfg_min);
    TEST_ASSERT(!ek_is_err(exact_min), "exact min_size should succeed");
    ek_heap_destroy(exact_min);
    ek_heap_destroy(ek_err_ptr(-EINVAL));

    TEST_ASSERT(ek_heap_calloc(static_heap, SIZE_MAX, 2U) == NULL, "calloc overflow should fail");
    TEST_ASSERT(ek_heap_memalign(static_heap, 0U, 16U) == NULL, "memalign align=0 should fail");
    TEST_ASSERT(ek_heap_memalign(static_heap, 24U, 16U) == NULL, "memalign non-pow2 should fail");
    TEST_ASSERT_EQ(ek_heap_get_stat(NULL, &st), -ENOENT, "get_stat(NULL) should return -ENOENT");
    TEST_ASSERT_EQ(ek_heap_get_stat(static_heap, NULL), -EINVAL, "get_stat(h, NULL) should return -EINVAL");

    /* ========== 7. DWT 纳秒级耗时统计 ========== */
    _bench_heap_dwt();

    TEST_ASSERT_EQ(ek_heap_used(), def_used0, "heap_test leaked default heap used");
    TEST_ASSERT_EQ(ek_heap_unused(), def_unused0, "heap_test leaked default heap unused");
    EK_LOG_INFO("heap test ALL PASS (min_10_1=%uB, def_unused=%uB)", (unsigned)min_10_1, (unsigned)ek_heap_unused());
}

#endif /* EKCFG_HEAP_TLSF == 1 */
