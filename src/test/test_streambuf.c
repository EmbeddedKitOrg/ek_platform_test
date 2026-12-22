#include "test.h"
#include "ek/container/streambuf.h"

#if EKCFG_STREAMBUF == 1

EK_LOG_FILE_TAG("test_streambuf.c");

EK_DEFINE_STREAMBUF(s_static_sb, 16U);

void streambuf_test(void)
{
    uint8_t rx[32];
    const uint8_t pat16[16] = {
        0x10U, 0x11U, 0x12U, 0x13U, 0x14U, 0x15U, 0x16U, 0x17U, 0x18U, 0x19U, 0x1AU, 0x1BU, 0x1CU, 0x1DU, 0x1EU, 0x1FU,
    };

    /* 1. 静态自动注册、满写满读、peek 与零堆开销 */
    TEST_ASSERT(ek_static_alloc_get_init_error() == 0, "static alloc init failed");
    TEST_ASSERT(s_static_sb != NULL, "static streambuf is NULL");
    TEST_ASSERT((uint8_t *)s_static_sb->data == (uint8_t *)s_static_sb + sizeof(*s_static_sb),
                "static streambuf data not inline");
    TEST_ASSERT_EQ(ek_streambuf_cap(s_static_sb), 16U, "static streambuf cap mismatch");

    ek_streambuf_reset(s_static_sb);
    TEST_ASSERT(ek_streambuf_is_empty(s_static_sb), "static streambuf should start empty");
    TEST_ASSERT(!ek_streambuf_is_full(s_static_sb), "static streambuf should not be full");
    TEST_ASSERT_EQ(ek_streambuf_used(s_static_sb), 0U, "used should be 0");
    TEST_ASSERT_EQ(ek_streambuf_avail(s_static_sb), 16U, "avail should be 16");

    const size_t unused_before = ek_heap_unused();

    TEST_ASSERT_EQ(ek_streambuf_write(s_static_sb, pat16, sizeof(pat16)), 16U, "full write failed");
    TEST_ASSERT(ek_streambuf_is_full(s_static_sb), "streambuf should be full");
    TEST_ASSERT_EQ(ek_streambuf_used(s_static_sb), 16U, "used should be 16");
    TEST_ASSERT_EQ(ek_streambuf_avail(s_static_sb), 0U, "avail should be 0");
    TEST_ASSERT_EQ(ek_streambuf_write(s_static_sb, pat16, 4U), 0U, "write on full should return 0");

    memset(rx, 0, sizeof(rx));
    TEST_ASSERT_EQ(ek_streambuf_peek(s_static_sb, rx, 6U), 6U, "peek failed");
    TEST_ASSERT(memcmp(rx, pat16, 6U) == 0, "peek data mismatch");
    TEST_ASSERT_EQ(ek_streambuf_used(s_static_sb), 16U, "peek should not consume bytes");

    memset(rx, 0, sizeof(rx));
    TEST_ASSERT_EQ(ek_streambuf_read(s_static_sb, rx, 20U), 16U, "read clamped size mismatch");
    TEST_ASSERT(memcmp(rx, pat16, 16U) == 0, "full read data mismatch");
    TEST_ASSERT(ek_streambuf_is_empty(s_static_sb), "streambuf should be empty after read");
    TEST_ASSERT_EQ(ek_heap_unused(), unused_before, "static streambuf used heap");

    /* 2. 跨尾两段读写与无符号溢出回绕 */
    const uint8_t pat12[12] = { 1U, 2U, 3U, 4U, 5U, 6U, 7U, 8U, 9U, 10U, 11U, 12U };
    TEST_ASSERT_EQ(ek_streambuf_write(s_static_sb, pat16, 10U), 10U, "advance write failed");
    TEST_ASSERT_EQ(ek_streambuf_read(s_static_sb, rx, 10U), 10U, "advance read failed");
    TEST_ASSERT_EQ(ek_streambuf_write(s_static_sb, pat12, sizeof(pat12)), 12U, "wrap write failed");
    TEST_ASSERT_EQ(ek_streambuf_used(s_static_sb), 12U, "wrap used mismatch");
    TEST_ASSERT_EQ(ek_streambuf_avail(s_static_sb), 4U, "wrap avail mismatch");

    memset(rx, 0, sizeof(rx));
    TEST_ASSERT_EQ(ek_streambuf_peek(s_static_sb, rx, sizeof(pat12)), 12U, "wrap peek failed");
    TEST_ASSERT(memcmp(rx, pat12, sizeof(pat12)) == 0, "wrap peek data mismatch");

    memset(rx, 0, sizeof(rx));
    TEST_ASSERT_EQ(ek_streambuf_read(s_static_sb, rx, sizeof(pat12)), 12U, "wrap read failed");
    TEST_ASSERT(memcmp(rx, pat12, sizeof(pat12)) == 0, "wrap read data mismatch");
    TEST_ASSERT(ek_streambuf_is_empty(s_static_sb), "wrap read should empty buffer");

    static EK_STREAMBUF_STATIC_BUF(wrap_buf, 16U);
    ek_streambuf_t *wrap_sb = ek_streambuf_create_static(wrap_buf, sizeof(wrap_buf), 16U);
    TEST_ASSERT(!ek_is_err(wrap_sb), "create overflow test streambuf failed");
    ek_atomic_store(&wrap_sb->in, SIZE_MAX - 5U);
    ek_atomic_store(&wrap_sb->out, SIZE_MAX - 5U);
    TEST_ASSERT_EQ(ek_streambuf_write(wrap_sb, pat12, sizeof(pat12)), 12U, "overflow wrap write failed");
    TEST_ASSERT(ek_atomic_load(&wrap_sb->in) < ek_atomic_load(&wrap_sb->out), "in should wrap past SIZE_MAX");
    TEST_ASSERT_EQ(ek_streambuf_used(wrap_sb), 12U, "overflow used mismatch");
    TEST_ASSERT_EQ(ek_streambuf_avail(wrap_sb), 4U, "overflow avail mismatch");
    memset(rx, 0, sizeof(rx));
    TEST_ASSERT_EQ(ek_streambuf_read(wrap_sb, rx, sizeof(pat12)), 12U, "overflow wrap read failed");
    TEST_ASSERT(memcmp(rx, pat12, sizeof(pat12)) == 0, "overflow wrap data mismatch");
    TEST_ASSERT(ek_streambuf_is_empty(wrap_sb), "overflow streambuf should be empty");
    ek_streambuf_destroy_safely(wrap_sb);

    /* 3. skip 与 reset */
    TEST_ASSERT_EQ(ek_streambuf_write(s_static_sb, pat16, 10U), 10U, "skip setup write failed");
    TEST_ASSERT_EQ(ek_streambuf_skip(s_static_sb, 4U), 4U, "skip 4 failed");
    TEST_ASSERT_EQ(ek_streambuf_used(s_static_sb), 6U, "used after skip(4) mismatch");
    TEST_ASSERT_EQ(ek_streambuf_skip(s_static_sb, 10U), 6U, "skip clamp failed");
    TEST_ASSERT(ek_streambuf_is_empty(s_static_sb), "streambuf should be empty after skip");

    TEST_ASSERT_EQ(ek_streambuf_write(s_static_sb, pat16, 8U), 8U, "reset setup write failed");
    ek_streambuf_reset(s_static_sb);
    TEST_ASSERT(ek_streambuf_is_empty(s_static_sb), "streambuf should be empty after reset");
    TEST_ASSERT_EQ(ek_streambuf_avail(s_static_sb), 16U, "avail after reset mismatch");

    /* 4. DMA 零拷贝线性区（跨尾两段提交与消费） */
    TEST_ASSERT_EQ(ek_streambuf_write(s_static_sb, pat16, 12U), 12U, "linear setup write failed");
    TEST_ASSERT_EQ(ek_streambuf_skip(s_static_sb, 12U), 12U, "linear setup skip failed");

    uint8_t *wptr = NULL;
    size_t wlen = ek_streambuf_write_linear(s_static_sb, &wptr);
    TEST_ASSERT_EQ(wlen, 4U, "first write_linear length mismatch");
    TEST_ASSERT(wptr != NULL, "first write_linear ptr is NULL");
    memcpy(wptr, pat12, 4U);
    TEST_ASSERT_EQ(ek_streambuf_commit(s_static_sb, 4U), 4U, "first commit failed");

    wlen = ek_streambuf_write_linear(s_static_sb, &wptr);
    TEST_ASSERT_EQ(wlen, 12U, "second write_linear length mismatch");
    TEST_ASSERT(wptr != NULL, "second write_linear ptr is NULL");
    memcpy(wptr, pat12 + 4U, 8U);
    TEST_ASSERT_EQ(ek_streambuf_commit(s_static_sb, 8U), 8U, "second commit failed");
    TEST_ASSERT_EQ(ek_streambuf_used(s_static_sb), 12U, "used after linear commit mismatch");

    const uint8_t *rptr = NULL;
    size_t rlen = ek_streambuf_read_linear(s_static_sb, &rptr);
    TEST_ASSERT_EQ(rlen, 4U, "first read_linear length mismatch");
    TEST_ASSERT(rptr != NULL && memcmp(rptr, pat12, 4U) == 0, "first read_linear data mismatch");
    TEST_ASSERT_EQ(ek_streambuf_skip(s_static_sb, 4U), 4U, "first linear skip failed");

    rlen = ek_streambuf_read_linear(s_static_sb, &rptr);
    TEST_ASSERT_EQ(rlen, 8U, "second read_linear length mismatch");
    TEST_ASSERT(rptr != NULL && memcmp(rptr, pat12 + 4U, 8U) == 0, "second read_linear data mismatch");
    TEST_ASSERT_EQ(ek_streambuf_skip(s_static_sb, 8U), 8U, "second linear skip failed");
    TEST_ASSERT(ek_streambuf_is_empty(s_static_sb), "streambuf should be empty after linear read");
    TEST_ASSERT_EQ(ek_streambuf_read_linear(s_static_sb, &rptr), 0U, "read_linear on empty should return 0");
    TEST_ASSERT(rptr == NULL, "read_linear on empty should set ptr NULL");

    /* 5. 动态创建与安全销毁防泄漏 */
    const size_t unused_dyn = ek_heap_unused();
    ek_streambuf_t *dyn_sb = ek_streambuf_create(32U);
    TEST_ASSERT(!ek_is_err(dyn_sb), "dynamic streambuf create failed");
    TEST_ASSERT((uint8_t *)dyn_sb->data == (uint8_t *)dyn_sb + sizeof(*dyn_sb), "dynamic streambuf data not inline");
    TEST_ASSERT_EQ(ek_streambuf_cap(dyn_sb), 32U, "dynamic cap mismatch");
    TEST_ASSERT_EQ(ek_streambuf_write(dyn_sb, pat16, sizeof(pat16)), 16U, "dynamic write failed");
    memset(rx, 0, sizeof(rx));
    TEST_ASSERT_EQ(ek_streambuf_read(dyn_sb, rx, sizeof(pat16)), 16U, "dynamic read failed");
    TEST_ASSERT(memcmp(rx, pat16, sizeof(pat16)) == 0, "dynamic read data mismatch");
    ek_streambuf_destroy_safely(dyn_sb);
    TEST_ASSERT(dyn_sb == NULL, "destroy_safely should clear handle");
    TEST_ASSERT_EQ(ek_heap_unused(), unused_dyn, "dynamic streambuf leaked memory");

    /* 6. 参数边界与静态销毁后拒绝访问 */
    TEST_ASSERT_EQ(ek_ptr_err(ek_streambuf_create(0U)), -EINVAL, "create(0) should return -EINVAL");
    TEST_ASSERT_EQ(ek_ptr_err(ek_streambuf_create(1U)), -EINVAL, "create(1) should return -EINVAL");

    alignas(ek_streambuf_t) uint8_t unaligned_buf[EK_STREAMBUF_STATIC_BUF_SIZE(16U) + sizeof(void *)];
    TEST_ASSERT_EQ(ek_ptr_err(ek_streambuf_create_static(NULL, EK_STREAMBUF_STATIC_BUF_SIZE(16U), 16U)),
                   -EINVAL,
                   "create_static(NULL) should return -EINVAL");
    TEST_ASSERT_EQ(ek_ptr_err(ek_streambuf_create_static(unaligned_buf + 1U, EK_STREAMBUF_STATIC_BUF_SIZE(16U), 16U)),
                   -EINVAL,
                   "create_static unaligned should return -EINVAL");

    EK_STREAMBUF_STATIC_BUF(local_buf, 16U);
    TEST_ASSERT_EQ(ek_ptr_err(ek_streambuf_create_static(local_buf, EK_STREAMBUF_STATIC_BUF_SIZE(16U) - 1U, 16U)),
                   -EINVAL,
                   "create_static undersized should return -EINVAL");

    ek_streambuf_t *local_sb = ek_streambuf_create_static(local_buf, sizeof(local_buf), 16U);
    TEST_ASSERT(!ek_is_err(local_sb), "local static streambuf create failed");
    TEST_ASSERT_EQ(ek_streambuf_write(local_sb, pat12, 4U), 4U, "local static write failed");
    ek_streambuf_destroy(local_sb);

    TEST_ASSERT_EQ(ek_streambuf_cap(local_sb), 0U, "destroyed cap should be 0");
    TEST_ASSERT_EQ(ek_streambuf_used(local_sb), 0U, "destroyed used should be 0");
    TEST_ASSERT_EQ(ek_streambuf_avail(local_sb), 0U, "destroyed avail should be 0");
    TEST_ASSERT(ek_streambuf_is_empty(local_sb), "destroyed is_empty should be true");
    TEST_ASSERT(!ek_streambuf_is_full(local_sb), "destroyed is_full should be false");
    TEST_ASSERT_EQ(ek_streambuf_write(local_sb, pat12, 4U), 0U, "destroyed write should return 0");
    TEST_ASSERT_EQ(ek_streambuf_read(local_sb, rx, 4U), 0U, "destroyed read should return 0");
    TEST_ASSERT_EQ(ek_streambuf_peek(local_sb, rx, 4U), 0U, "destroyed peek should return 0");
    TEST_ASSERT_EQ(ek_streambuf_skip(local_sb, 4U), 0U, "destroyed skip should return 0");
    TEST_ASSERT_EQ(ek_streambuf_read_linear(local_sb, &rptr), 0U, "destroyed read_linear should return 0");
    TEST_ASSERT_EQ(ek_streambuf_write_linear(local_sb, &wptr), 0U, "destroyed write_linear should return 0");
    TEST_ASSERT_EQ(ek_streambuf_commit(local_sb, 4U), 0U, "destroyed commit should return 0");

    EK_LOG_INFO("streambuf test passed");
}

#endif /* EKCFG_STREAMBUF == 1 */
