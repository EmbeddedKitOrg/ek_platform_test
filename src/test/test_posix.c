/**
 * @file test_posix.c
 * @brief POSIX Phase 1 适配层全量自检（clock/sched/pthread/mutex/cond/rwlock/barrier/once/key/sem）
 */

#include "test.h"

#if (EKCFG_OS == 1) && (EKCFG_POSIX == 1)

#    include <errno.h>
#    include <pthread.h>
#    include <sched.h>
#    include <semaphore.h>
#    include <string.h>
#    include <time.h>
#    include <unistd.h>
#    if EKCFG_POSIX_FS == 1
#        include <fcntl.h>
#        include <poll.h>
#        include <sys/ioctl.h>
#        include <sys/stat.h>
#        include "ek/vfs/vfs_core.h"
#    endif

#    include "ek/mem/heap.h"
#    include "ek/os/thread.h"

EK_LOG_MODULE(__FILE_NAME__, EK_LOG_LEVEL_DEBUG);

#    define P_CHECK(cond, tag)                                \
        do                                                    \
        {                                                     \
            if (!(cond))                                      \
            {                                                 \
                EK_LOG_ERROR("test_posix FAIL: %s", (tag));   \
                return -1;                                    \
            }                                                 \
        } while (0)

static void _ts_add_ms(struct timespec *ts, long ms)
{
    ts->tv_sec += ms / 1000L;
    ts->tv_nsec += (ms % 1000L) * 1000000L;
    if (ts->tv_nsec >= 1000000000L)
    {
        ts->tv_sec += 1;
        ts->tv_nsec -= 1000000000L;
    }
}

/* ========================================================================
 * 1. Clock & Sleep
 * ======================================================================== */
static int _test_clock_and_sleep(void)
{
    struct timespec res = { 0, 0 };
    P_CHECK(!clock_getres(CLOCK_MONOTONIC, &res), "clock_getres mono");
    P_CHECK(!clock_getres(CLOCK_REALTIME, &res), "clock_getres real");
    P_CHECK((clock_getres((clockid_t)99, &res) == -1) && (errno == EINVAL), "clock_getres invalid");

    struct timespec t0 = { 0, 0 };
    struct timespec t1 = { 0, 0 };
    P_CHECK(!clock_gettime(CLOCK_MONOTONIC, &t0), "clock_gettime mono t0");

    struct timespec req = { .tv_sec = 0, .tv_nsec = 10000000L }; /* 10ms */
    P_CHECK(!nanosleep(&req, NULL), "nanosleep 10ms");
    P_CHECK(!clock_gettime(CLOCK_MONOTONIC, &t1), "clock_gettime mono t1");

    int64_t diff_ns = ((int64_t)t1.tv_sec - (int64_t)t0.tv_sec) * 1000000000LL + ((int64_t)t1.tv_nsec - (int64_t)t0.tv_nsec);
    P_CHECK(diff_ns >= 8000000LL, "nanosleep elapsed >= 8ms");

    /* TIMER_ABSTIME 绝对时刻休眠 */
    struct timespec abs_t = t1;
    _ts_add_ms(&abs_t, 5);
    P_CHECK(!clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &abs_t, NULL), "clock_nanosleep abstime");
    P_CHECK(!clock_gettime(CLOCK_MONOTONIC, &t1), "clock_gettime after abstime");
    P_CHECK((t1.tv_sec > abs_t.tv_sec) || ((t1.tv_sec == abs_t.tv_sec) && (t1.tv_nsec >= abs_t.tv_nsec)),
            "clock_nanosleep abstime reached");

    /* clock_settime(CLOCK_REALTIME) 校时与读写 */
    struct timespec set_rt = { .tv_sec = 1700000000, .tv_nsec = 123000000L };
    struct timespec get_rt = { 0, 0 };
    P_CHECK(!clock_settime(CLOCK_REALTIME, &set_rt), "clock_settime real");
    P_CHECK(!clock_gettime(CLOCK_REALTIME, &get_rt), "clock_gettime real");
    P_CHECK(get_rt.tv_sec >= 1700000000, "clock_gettime real >= set");
    P_CHECK((clock_settime(CLOCK_MONOTONIC, &set_rt) == -1) && (errno == EINVAL), "clock_settime mono rejected");

    P_CHECK(!usleep(2000U), "usleep 2ms");
    return 0;
}

/* ========================================================================
 * 2. Sched & Thread Lifecycle / Attr / _np Extensions / Detach
 * ======================================================================== */
static sem_t s_join_gate;
static uint8_t s_static_pthread_stack[EK_ALIGN_UP(1024U, 8) + EK_OS_THREAD_TCB_SIZE] __EK_ALIGNED(8);

static void *_join_worker(void *arg)
{
    char name[EKCFG_OS_THREAD_NAME_LEN];
    if (pthread_setname_np(pthread_self(), "p_join_w")) return NULL;
    if (pthread_getname_np(pthread_self(), name, sizeof(name))) return NULL;
    if (strcmp(name, "p_join_w")) return NULL;
    if (pthread_setname_np(pthread_self(), "this_name_is_way_too_long_for_tcb") != ERANGE) return NULL;

    sem_wait(&s_join_gate);
    pthread_exit((void *)((uintptr_t)arg + 100U));
}

static void *_static_stack_worker(void *arg)
{
    int policy = 0;
    struct sched_param sp = { 0 };
    if (pthread_getschedparam(pthread_self(), &policy, &sp)) return NULL;
    return (void *)(uintptr_t)((uintptr_t)arg + (uintptr_t)sp.sched_priority);
}

static volatile uint32_t s_detached_done;

static void *_detached_worker(void *arg)
{
    __EK_UNUSED(arg);
    sched_yield();
    __atomic_fetch_add(&s_detached_done, 1U, __ATOMIC_RELEASE);
    return NULL;
}

static int _test_threads_and_sched(void)
{
    int pmin = sched_get_priority_min(SCHED_RR);
    int pmax = sched_get_priority_max(SCHED_RR);
    P_CHECK((pmin >= 1) && (pmax > pmin), "sched priority range");
    P_CHECK((sched_get_priority_min(999) == -1) && (errno == EINVAL), "sched invalid policy");

    struct timespec rr_int = { 0, 0 };
    P_CHECK(!sched_rr_get_interval(0, &rr_int), "sched_rr_get_interval");
    P_CHECK(!sched_yield(), "sched_yield");

    /* join / tryjoin_np / timedjoin_np / setname_np / getname_np */
    P_CHECK(!sem_init(&s_join_gate, 0, 0U), "sem_init join_gate");
    pthread_t th = 0;
    P_CHECK(!pthread_create(&th, NULL, _join_worker, (void *)(uintptr_t)23U), "pthread_create join_worker");
    P_CHECK(!pthread_equal(th, pthread_self()), "pthread_equal diff");
    P_CHECK(pthread_equal(pthread_self(), pthread_self()), "pthread_equal self");

    /* 阻塞在 gate 上，tryjoin_np 应返回 EBUSY，timedjoin_np 应超时 */
    P_CHECK(pthread_tryjoin_np(th, NULL) == EBUSY, "pthread_tryjoin_np EBUSY");
    struct timespec abs_j = { 0, 0 };
    clock_gettime(CLOCK_REALTIME, &abs_j);
    _ts_add_ms(&abs_j, 5);
    P_CHECK(pthread_timedjoin_np(th, NULL, &abs_j) == ETIMEDOUT, "pthread_timedjoin_np ETIMEDOUT");

    P_CHECK(!sem_post(&s_join_gate), "sem_post join_gate");
    void *ret = NULL;
    P_CHECK(!pthread_join(th, &ret), "pthread_join");
    P_CHECK((uintptr_t)ret == 123U, "pthread_join retval");
    P_CHECK(!sem_destroy(&s_join_gate), "sem_destroy join_gate");

    /* 静态栈 + 显式优先级 */
    pthread_attr_t attr;
    P_CHECK(!pthread_attr_init(&attr), "attr_init");
    P_CHECK(!pthread_attr_setstack(&attr, s_static_pthread_stack, sizeof(s_static_pthread_stack)), "attr_setstack");
    P_CHECK(!pthread_attr_setinheritsched(&attr, PTHREAD_EXPLICIT_SCHED), "attr_setinheritsched");
    struct sched_param sp = { .sched_priority = pmin + 2 };
    P_CHECK(!pthread_attr_setschedparam(&attr, &sp), "attr_setschedparam");
    P_CHECK(!pthread_create(&th, &attr, _static_stack_worker, (void *)(uintptr_t)10U), "pthread_create static");
    P_CHECK(!pthread_attr_destroy(&attr), "attr_destroy");
    ret = NULL;
    P_CHECK(!pthread_join(th, &ret), "pthread_join static");
    P_CHECK((uintptr_t)ret == (uintptr_t)(10 + pmin + 2), "static worker prio retval");

    /* PTHREAD_CREATE_DETACHED 批量创建并验证零堆泄漏 */
    s_detached_done = 0U;
    size_t heap_before = ek_heap_used();

    P_CHECK(!pthread_attr_init(&attr), "attr_init detach");
    P_CHECK(!pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED), "attr_setdetachstate");
    P_CHECK(!pthread_attr_setstacksize(&attr, 768U), "attr_setstacksize");

    for (uint32_t i = 0U; i < 8U; i++)
    {
        pthread_t dt = 0;
        P_CHECK(!pthread_create(&dt, &attr, _detached_worker, NULL), "pthread_create detached");
        /* 已分离线程不可 join */
        int jerr = pthread_join(dt, NULL);
        P_CHECK((jerr == EINVAL) || (jerr == ESRCH), "join detached rejected");
    }
    P_CHECK(!pthread_attr_destroy(&attr), "attr_destroy detach");

    /* 等待全部 detached 线程执行完并让 idle 回收其栈 */
    for (int wait = 0; (wait < 100) && (__atomic_load_n(&s_detached_done, __ATOMIC_ACQUIRE) < 8U); wait++)
    {
        usleep(2000U);
    }
    P_CHECK(__atomic_load_n(&s_detached_done, __ATOMIC_ACQUIRE) == 8U, "detached threads completed");
    usleep(5000U);

    size_t heap_after = ek_heap_used();
    P_CHECK(heap_after == heap_before, "detached threads zero heap leak");
    return 0;
}

/* ========================================================================
 * 3. Mutex (INITIALIZER / NORMAL / ERRORCHECK / RECURSIVE / TIMEDLOCK)
 * ======================================================================== */
static pthread_mutex_t s_static_mtx = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t s_rec_mtx = PTHREAD_RECURSIVE_MUTEX_INITIALIZER_NP;
static volatile uint32_t s_mtx_counter;

static void *_mtx_worker(void *arg)
{
    uint32_t rounds = (uint32_t)(uintptr_t)arg;
    for (uint32_t i = 0U; i < rounds; i++)
    {
        if (pthread_mutex_lock(&s_static_mtx)) return NULL;
        uint32_t v = s_mtx_counter;
        if (!(i & 7U)) sched_yield();
        s_mtx_counter = v + 1U;
        if (pthread_mutex_unlock(&s_static_mtx)) return NULL;
    }
    return (void *)(uintptr_t)1U;
}

static void *_mtx_holder(void *arg)
{
    pthread_mutex_t *m = (pthread_mutex_t *)arg;
    if (pthread_mutex_lock(m)) return NULL;
    usleep(15000U);
    pthread_mutex_unlock(m);
    return (void *)(uintptr_t)1U;
}

static int _test_mutex(void)
{
    /* 1. PTHREAD_MUTEX_INITIALIZER 并发竞争 */
    s_mtx_counter = 0U;
    pthread_t t[3];
    for (int i = 0; i < 3; i++)
    {
        P_CHECK(!pthread_create(&t[i], NULL, _mtx_worker, (void *)(uintptr_t)40U), "mtx_worker create");
    }
    for (int i = 0; i < 3; i++)
    {
        void *r = NULL;
        P_CHECK(!pthread_join(t[i], &r) && (r != NULL), "mtx_worker join");
    }
    P_CHECK(s_mtx_counter == 120U, "mtx counter == 120");

    /* 2. PTHREAD_RECURSIVE_MUTEX_INITIALIZER_NP 递归加锁 */
    P_CHECK(!pthread_mutex_lock(&s_rec_mtx), "rec lock 1");
    P_CHECK(!pthread_mutex_lock(&s_rec_mtx), "rec lock 2");
    P_CHECK(!pthread_mutex_trylock(&s_rec_mtx), "rec trylock 3");
    P_CHECK(!pthread_mutex_unlock(&s_rec_mtx), "rec unlock 1");
    P_CHECK(!pthread_mutex_unlock(&s_rec_mtx), "rec unlock 2");
    P_CHECK(!pthread_mutex_unlock(&s_rec_mtx), "rec unlock 3");
    P_CHECK(pthread_mutex_unlock(&s_rec_mtx) == EPERM, "rec extra unlock EPERM");

    /* 3. ERRORCHECK 与 timedlock */
    pthread_mutexattr_t ma;
    pthread_mutex_t ec_mtx;
    P_CHECK(!pthread_mutexattr_init(&ma), "mutexattr_init");
    P_CHECK(!pthread_mutexattr_settype(&ma, PTHREAD_MUTEX_ERRORCHECK), "mutexattr_settype EC");
    P_CHECK(!pthread_mutex_init(&ec_mtx, &ma), "mutex_init EC");
    P_CHECK(!pthread_mutexattr_destroy(&ma), "mutexattr_destroy");

    P_CHECK(!pthread_mutex_lock(&ec_mtx), "EC lock");
    P_CHECK(pthread_mutex_lock(&ec_mtx) == EDEADLK, "EC relock EDEADLK");
    P_CHECK(pthread_mutex_trylock(&ec_mtx) == EBUSY, "EC trylock EBUSY");
    P_CHECK(pthread_mutex_destroy(&ec_mtx) == EBUSY, "EC destroy while locked EBUSY");
    P_CHECK(!pthread_mutex_unlock(&ec_mtx), "EC unlock");
    P_CHECK(pthread_mutex_unlock(&ec_mtx) == EPERM, "EC unlock when unlocked EPERM");

    pthread_t holder = 0;
    P_CHECK(!pthread_create(&holder, NULL, _mtx_holder, &ec_mtx), "mtx_holder create");
    usleep(3000U);

    struct timespec abs_t = { 0, 0 };
    clock_gettime(CLOCK_REALTIME, &abs_t);
    _ts_add_ms(&abs_t, 5);
    P_CHECK(pthread_mutex_timedlock(&ec_mtx, &abs_t) == ETIMEDOUT, "mutex_timedlock ETIMEDOUT");
    P_CHECK(!pthread_join(holder, NULL), "mtx_holder join");
    P_CHECK(!pthread_mutex_destroy(&ec_mtx), "mutex_destroy EC");

    return 0;
}

/* ========================================================================
 * 4. Condvar (INITIALIZER / MONOTONIC / signal / broadcast / timedwait)
 * ======================================================================== */
static pthread_mutex_t s_cv_mtx = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t s_cv_static = PTHREAD_COND_INITIALIZER;
static volatile int s_cv_ready;
static volatile int s_cv_woke_cnt;

static void *_cv_waiter(void *arg)
{
    __EK_UNUSED(arg);
    pthread_mutex_lock(&s_cv_mtx);
    while (!s_cv_ready)
    {
        pthread_cond_wait(&s_cv_static, &s_cv_mtx);
    }
    s_cv_woke_cnt++;
    pthread_mutex_unlock(&s_cv_mtx);
    return (void *)(uintptr_t)1U;
}

static int _test_condvar(void)
{
    /* broadcast 唤醒两个等待者 */
    s_cv_ready = 0;
    s_cv_woke_cnt = 0;
    pthread_t w1 = 0, w2 = 0;
    P_CHECK(!pthread_create(&w1, NULL, _cv_waiter, NULL), "cv waiter 1");
    P_CHECK(!pthread_create(&w2, NULL, _cv_waiter, NULL), "cv waiter 2");
    usleep(5000U);

    P_CHECK(!pthread_mutex_lock(&s_cv_mtx), "cv lock");
    s_cv_ready = 1;
    P_CHECK(!pthread_cond_broadcast(&s_cv_static), "cv broadcast");
    P_CHECK(!pthread_mutex_unlock(&s_cv_mtx), "cv unlock");

    P_CHECK(!pthread_join(w1, NULL), "cv join w1");
    P_CHECK(!pthread_join(w2, NULL), "cv join w2");
    P_CHECK(s_cv_woke_cnt == 2, "cv woke_cnt == 2");

    /* CLOCK_MONOTONIC condattr + timedwait 超时 */
    pthread_condattr_t ca;
    pthread_cond_t mono_cv;
    clockid_t clk = CLOCK_REALTIME;
    P_CHECK(!pthread_condattr_init(&ca), "condattr_init");
    P_CHECK(!pthread_condattr_setclock(&ca, CLOCK_MONOTONIC), "condattr_setclock MONO");
    P_CHECK(!pthread_condattr_getclock(&ca, &clk) && (clk == CLOCK_MONOTONIC), "condattr_getclock MONO");
    P_CHECK(!pthread_cond_init(&mono_cv, &ca), "cond_init MONO");
    P_CHECK(!pthread_condattr_destroy(&ca), "condattr_destroy");

    struct timespec abs_m = { 0, 0 };
    clock_gettime(CLOCK_MONOTONIC, &abs_m);
    _ts_add_ms(&abs_m, 6);

    P_CHECK(!pthread_mutex_lock(&s_cv_mtx), "mono_cv lock");
    P_CHECK(pthread_cond_timedwait(&mono_cv, &s_cv_mtx, &abs_m) == ETIMEDOUT, "mono_cv timedwait ETIMEDOUT");
    P_CHECK(!pthread_mutex_unlock(&s_cv_mtx), "mono_cv unlock");
    P_CHECK(!pthread_cond_destroy(&mono_cv), "mono_cv destroy");

    return 0;
}

/* ========================================================================
 * 5. RWLock & Barrier & pthread_once
 * ======================================================================== */
static pthread_rwlock_t s_rwlock = PTHREAD_RWLOCK_INITIALIZER;
static pthread_barrier_t s_bar;
static volatile uint32_t s_bar_serial_cnt;
static pthread_once_t s_once_outer = PTHREAD_ONCE_INIT;
static pthread_once_t s_once_inner = PTHREAD_ONCE_INIT;
static volatile uint32_t s_once_outer_calls;
static volatile uint32_t s_once_inner_calls;

static void _once_inner_fn(void)
{
    __atomic_fetch_add(&s_once_inner_calls, 1U, __ATOMIC_RELAXED);
}

static void _once_outer_fn(void)
{
    usleep(5000U);
    pthread_once(&s_once_inner, _once_inner_fn);
    __atomic_fetch_add(&s_once_outer_calls, 1U, __ATOMIC_RELAXED);
}

static void *_bar_once_worker(void *arg)
{
    __EK_UNUSED(arg);
    if (pthread_once(&s_once_outer, _once_outer_fn)) return NULL;
    if (__atomic_load_n(&s_once_outer_calls, __ATOMIC_ACQUIRE) != 1U) return NULL;
    if (__atomic_load_n(&s_once_inner_calls, __ATOMIC_ACQUIRE) != 1U) return NULL;

    for (int round = 0; round < 3; round++)
    {
        int r = pthread_barrier_wait(&s_bar);
        if (r == PTHREAD_BARRIER_SERIAL_THREAD)
        {
            __atomic_fetch_add(&s_bar_serial_cnt, 1U, __ATOMIC_RELAXED);
        }
        else if (r)
        {
            return NULL;
        }
    }
    return (void *)(uintptr_t)1U;
}

static void *_rw_reader(void *arg)
{
    sem_t *gate = (sem_t *)arg;
    if (pthread_rwlock_rdlock(&s_rwlock)) return NULL;
    sem_post(gate);
    usleep(10000U);
    pthread_rwlock_unlock(&s_rwlock);
    return (void *)(uintptr_t)1U;
}

static int _test_rwlock_barrier_once(void)
{
    /* RWLock：多读者共享 + 写者互斥 + timedwrlock 超时 */
    sem_t r_gate;
    P_CHECK(!sem_init(&r_gate, 0, 0U), "rw r_gate init");
    pthread_t r1 = 0, r2 = 0;
    P_CHECK(!pthread_create(&r1, NULL, _rw_reader, &r_gate), "rw reader 1");
    P_CHECK(!pthread_create(&r2, NULL, _rw_reader, &r_gate), "rw reader 2");
    P_CHECK(!sem_wait(&r_gate), "rw wait r1");
    P_CHECK(!sem_wait(&r_gate), "rw wait r2");

    P_CHECK(pthread_rwlock_trywrlock(&s_rwlock) == EBUSY, "rw trywrlock EBUSY");
    struct timespec abs_rw = { 0, 0 };
    clock_gettime(CLOCK_REALTIME, &abs_rw);
    _ts_add_ms(&abs_rw, 4);
    P_CHECK(pthread_rwlock_timedwrlock(&s_rwlock, &abs_rw) == ETIMEDOUT, "rw timedwrlock ETIMEDOUT");

    P_CHECK(!pthread_join(r1, NULL), "rw join r1");
    P_CHECK(!pthread_join(r2, NULL), "rw join r2");
    P_CHECK(!sem_destroy(&r_gate), "rw r_gate destroy");

    P_CHECK(!pthread_rwlock_wrlock(&s_rwlock), "rw wrlock");
    P_CHECK(pthread_rwlock_tryrdlock(&s_rwlock) == EBUSY, "rw tryrdlock while wrlocked EBUSY");
    P_CHECK(!pthread_rwlock_unlock(&s_rwlock), "rw wr unlock");

    /* Barrier (3 线程 x 3 轮 = 恰好 3 次 SERIAL_THREAD) + 嵌套 pthread_once */
    s_bar_serial_cnt = 0U;
    s_once_outer.state = 0U;
    s_once_inner.state = 0U;
    s_once_outer_calls = 0U;
    s_once_inner_calls = 0U;

    P_CHECK(!pthread_barrier_init(&s_bar, NULL, 3U), "barrier_init 3");
    pthread_t bt[3];
    for (int i = 0; i < 3; i++)
    {
        P_CHECK(!pthread_create(&bt[i], NULL, _bar_once_worker, NULL), "bar_once create");
    }
    for (int i = 0; i < 3; i++)
    {
        void *r = NULL;
        P_CHECK(!pthread_join(bt[i], &r) && (r != NULL), "bar_once join");
    }
    P_CHECK(!pthread_barrier_destroy(&s_bar), "barrier_destroy");
    P_CHECK(s_bar_serial_cnt == 3U, "barrier serial count == 3");
    P_CHECK((s_once_outer_calls == 1U) && (s_once_inner_calls == 1U), "pthread_once nested == 1");

    return 0;
}

/* ========================================================================
 * 6. TSD Keys (pthread_key_* + Destructor) & Semaphore timedwait
 * ======================================================================== */
static pthread_key_t s_tsd_key;
static volatile uint32_t s_tsd_dtor_sum;

static void _tsd_destructor(void *val)
{
    uintptr_t v = (uintptr_t)val;
    __atomic_fetch_add(&s_tsd_dtor_sum, (uint32_t)v, __ATOMIC_RELAXED);
    /* 测试析构器内重新 setspecific 的多轮迭代（v==10 再触发一轮 v==1） */
    if (v == 10U)
    {
        pthread_setspecific(s_tsd_key, (void *)(uintptr_t)1U);
    }
}

static void *_tsd_worker(void *arg)
{
    if (pthread_getspecific(s_tsd_key) != NULL) return NULL;
    if (pthread_setspecific(s_tsd_key, arg)) return NULL;
    sched_yield();
    if (pthread_getspecific(s_tsd_key) != arg) return NULL;
    return (void *)(uintptr_t)1U;
}

static int _test_tsd_and_sem(void)
{
    /* TSD key + destructor + 零堆泄漏 */
    s_tsd_dtor_sum = 0U;
    size_t before = ek_heap_used();

    P_CHECK(!pthread_key_create(&s_tsd_key, _tsd_destructor), "key_create");
    pthread_t kt1 = 0, kt2 = 0;
    P_CHECK(!pthread_create(&kt1, NULL, _tsd_worker, (void *)(uintptr_t)10U), "tsd worker 1");
    P_CHECK(!pthread_create(&kt2, NULL, _tsd_worker, (void *)(uintptr_t)20U), "tsd worker 2");

    void *r1 = NULL, *r2 = NULL;
    P_CHECK(!pthread_join(kt1, &r1) && (r1 != NULL), "tsd join 1");
    P_CHECK(!pthread_join(kt2, &r2) && (r2 != NULL), "tsd join 2");
    P_CHECK(!pthread_key_delete(s_tsd_key), "key_delete");

    /* kt1: 10 + 1 (二轮析构), kt2: 20 => 总计 31 */
    P_CHECK(s_tsd_dtor_sum == 31U, "tsd destructor sum == 31");

    size_t after = ek_heap_used();
    P_CHECK(after == before, "tsd zero heap leak");

    /* Semaphore trywait / getvalue / timedwait */
    sem_t sem;
    int sval = -1;
    P_CHECK(!sem_init(&sem, 0, 1U), "sem_init 1");
    P_CHECK(!sem_getvalue(&sem, &sval) && (sval == 1), "sem_getvalue 1");
    P_CHECK(!sem_trywait(&sem), "sem_trywait ok");
    P_CHECK((sem_trywait(&sem) == -1) && (errno == EAGAIN), "sem_trywait EAGAIN");

    struct timespec abs_s = { 0, 0 };
    clock_gettime(CLOCK_REALTIME, &abs_s);
    _ts_add_ms(&abs_s, 5);
    P_CHECK((sem_timedwait(&sem, &abs_s) == -1) && (errno == ETIMEDOUT), "sem_timedwait ETIMEDOUT");

    P_CHECK(!sem_post(&sem), "sem_post");
    /* 计数 > 0 时即使 abstime 非法也应直接获取成功 */
    struct timespec bad_ts = { .tv_sec = 0, .tv_nsec = -1 };
    P_CHECK(!sem_timedwait(&sem, &bad_ts), "sem_timedwait immediate ignores bad abstime");
    P_CHECK(!sem_destroy(&sem), "sem_destroy");

    return 0;
}

#    if EKCFG_POSIX_FS == 1
/* ========================================================================
 * 7. POSIX File I/O & Poll (VFS bridge)
 * ======================================================================== */
#        define PMEM_SIZE          (64U)
#        define PMEM_IOCTL_SET_TAG (0x1001UL)
#        define PMEM_IOCTL_GET_TAG (0x1002UL)

typedef struct
{
    uint8_t data[PMEM_SIZE];
    uint32_t tag;
    volatile uint32_t poll_mask;
} pmem_dev_t;

static pmem_dev_t s_pmem;

static ssize_t _pmem_read(void *priv, void *buf, size_t count, ek_off_t *offset)
{
    pmem_dev_t *d = (pmem_dev_t *)priv;
    if (!d || !offset || (*offset < 0)) return -EINVAL;
    if ((size_t)*offset >= PMEM_SIZE) return 0;

    size_t avail = PMEM_SIZE - (size_t)*offset;
    size_t n = (count < avail) ? count : avail;
    memcpy(buf, &d->data[*offset], n);
    *offset += (ek_off_t)n;
    return (ssize_t)n;
}

static ssize_t _pmem_write(void *priv, const void *buf, size_t count, ek_off_t *offset)
{
    pmem_dev_t *d = (pmem_dev_t *)priv;
    if (!d || !offset || (*offset < 0)) return -EINVAL;
    if ((size_t)*offset >= PMEM_SIZE) return 0;

    size_t avail = PMEM_SIZE - (size_t)*offset;
    size_t n = (count < avail) ? count : avail;
    memcpy(&d->data[*offset], buf, n);
    *offset += (ek_off_t)n;
    return (ssize_t)n;
}

static ek_off_t _pmem_lseek(void *priv, ek_off_t offset, int whence, ek_off_t *current)
{
    __EK_UNUSED(priv);
    if (!current) return -EINVAL;

    ek_off_t base = 0;
    switch (whence)
    {
        case SEEK_SET:
            base = 0;
            break;
        case SEEK_CUR:
            base = *current;
            break;
        case SEEK_END:
            base = (ek_off_t)PMEM_SIZE;
            break;
        default:
            return -EINVAL;
    }

    ek_off_t next = base + offset;
    if ((next < 0) || (next > (ek_off_t)PMEM_SIZE)) return -EINVAL;
    *current = next;
    return next;
}

static int _pmem_ioctl(void *priv, uint32_t request, void *arg)
{
    pmem_dev_t *d = (pmem_dev_t *)priv;
    if (!d) return -EINVAL;

    if (request == PMEM_IOCTL_SET_TAG)
    {
        if (!arg) return -EINVAL;
        d->tag = *(const uint32_t *)arg;
        return 0;
    }
    if (request == PMEM_IOCTL_GET_TAG)
    {
        if (!arg) return -EINVAL;
        *(uint32_t *)arg = d->tag;
        return 0;
    }
    return -ENOTTY;
}

static int _pmem_poll(void *priv, uint32_t events)
{
    pmem_dev_t *d = (pmem_dev_t *)priv;
    return (int)(__atomic_load_n(&d->poll_mask, __ATOMIC_ACQUIRE) & events);
}

static const ek_vfs_ops_t s_pmem_ops = {
    .read = _pmem_read,
    .write = _pmem_write,
    .lseek = _pmem_lseek,
    .ioctl = _pmem_ioctl,
    .poll = _pmem_poll,
};

static void *_poll_trigger_worker(void *arg)
{
    pmem_dev_t *d = (pmem_dev_t *)arg;
    usleep(6000U);
    __atomic_store_n(&d->poll_mask, (uint32_t)POLLIN, __ATOMIC_RELEASE);
    return NULL;
}

static int _test_vfs_posix(void)
{
    int nodes_before = ek_vfs_node_avail();

    /* 1. mkdir / stat / access / rmdir 语义校验 */
    P_CHECK(!mkdir("/posix_tmp", 0755U), "mkdir /posix_tmp");
    P_CHECK((mkdir("/posix_tmp", 0755U) == -1) && (errno == EEXIST), "mkdir dup EEXIST");
    P_CHECK((mkdir("/posix_tmp/no_parent/child", 0755U) == -1) && (errno == ENOENT), "mkdir missing parent ENOENT");
    P_CHECK(!mkdir("/posix_tmp/sub", 0755U), "mkdir /posix_tmp/sub");

    struct stat st;
    P_CHECK(!stat("/posix_tmp", &st) && S_ISDIR(st.st_mode), "stat dir");
    P_CHECK(!access("/posix_tmp/sub", F_OK | R_OK), "access dir");
    P_CHECK((rmdir("/posix_tmp") == -1) && (errno == ENOTEMPTY), "rmdir non-empty ENOTEMPTY");
    P_CHECK(!rmdir("/posix_tmp/sub"), "rmdir sub");
    P_CHECK(!rmdir("/posix_tmp"), "rmdir parent");
    P_CHECK((access("/posix_tmp", F_OK) == -1) && (errno == ENOENT), "access removed ENOENT");

    /* 2. 注册虚拟内存设备测试 open/read/write/lseek/pread/pwrite/ioctl/fcntl/fstat/isatty/poll */
    memset(&s_pmem, 0, sizeof(s_pmem));
    P_CHECK(!ek_vfs_register("/dev/posix_mem", EK_VFS_DEV, &s_pmem_ops, &s_pmem), "register /dev/posix_mem");

    int fd = open("/dev/posix_mem", O_RDWR);
    P_CHECK(fd >= 3, "open /dev/posix_mem");

    P_CHECK(!fstat(fd, &st) && S_ISCHR(st.st_mode) && (st.st_size == (off_t)PMEM_SIZE), "fstat pmem size");
    P_CHECK(!isatty(fd) && (errno == ENOTTY), "isatty seekable dev -> ENOTTY");
    P_CHECK(isatty(STDOUT_FILENO) == 1, "isatty stdout == 1");
    P_CHECK(!isatty(99) && (errno == EBADF), "isatty invalid fd -> EBADF");

    /* write / lseek / pwrite / pread / read */
    P_CHECK(write(fd, "hello", 5U) == 5, "write hello");
    P_CHECK(lseek(fd, 0, SEEK_CUR) == 5, "lseek cur == 5");

    P_CHECK(pwrite(fd, "XY", 2U, 10) == 2, "pwrite @10");
    P_CHECK(lseek(fd, 0, SEEK_CUR) == 5, "pwrite preserves offset");

    char buf[16];
    memset(buf, 0, sizeof(buf));
    P_CHECK((pread(fd, buf, 2U, 10) == 2) && !memcmp(buf, "XY", 2U), "pread @10");
    P_CHECK(lseek(fd, 0, SEEK_CUR) == 5, "pread preserves offset");

    P_CHECK(lseek(fd, 0, SEEK_SET) == 0, "lseek set 0");
    memset(buf, 0, sizeof(buf));
    P_CHECK((read(fd, buf, 5U) == 5) && !memcmp(buf, "hello", 5U), "read hello");

    /* fcntl F_GETFL / F_SETFL / F_GETFD */
    int fl = fcntl(fd, F_GETFL);
    P_CHECK((fl >= 0) && ((fl & O_ACCMODE) == O_RDWR), "fcntl F_GETFL");
    P_CHECK(!fcntl(fd, F_SETFL, O_NONBLOCK | O_APPEND), "fcntl F_SETFL");
    fl = fcntl(fd, F_GETFL);
    P_CHECK(((fl & O_ACCMODE) == O_RDWR) && (fl & O_NONBLOCK) && (fl & O_APPEND), "fcntl flags updated");
    P_CHECK(fcntl(fd, F_GETFD) == 0, "fcntl F_GETFD");

    /* ioctl & fsync */
    uint32_t tag_in = 0x1234ABCDU;
    uint32_t tag_out = 0U;
    P_CHECK(!ioctl(fd, PMEM_IOCTL_SET_TAG, &tag_in), "ioctl set tag");
    P_CHECK(!ioctl(fd, PMEM_IOCTL_GET_TAG, &tag_out) && (tag_out == tag_in), "ioctl get tag");
    P_CHECK((ioctl(fd, 0x9999UL, NULL) == -1) && (errno == ENOTTY), "ioctl unknown ENOTTY");
    P_CHECK(!fsync(fd), "fsync ok");

    /* poll: 非阻塞/超时/POLLNVAL/负 fd/跨线程唤醒/stdout POLLOUT */
    struct pollfd pfds[3];
    pfds[0].fd = fd;
    pfds[0].events = (short)POLLIN;
    pfds[1].fd = -1;
    pfds[1].events = (short)POLLIN;
    P_CHECK(poll(pfds, 2U, 0) == 0, "poll nonblock 0");
    P_CHECK(poll(pfds, 2U, 4) == 0, "poll timeout 4ms");

    pfds[2].fd = 99;
    pfds[2].events = (short)POLLIN;
    P_CHECK((poll(pfds, 3U, 0) == 1) && (pfds[2].revents == (short)POLLNVAL) && !pfds[1].revents, "poll POLLNVAL");

    pthread_t trig = 0;
    P_CHECK(!pthread_create(&trig, NULL, _poll_trigger_worker, &s_pmem), "poll trigger thread");
    P_CHECK((poll(&pfds[0], 1U, 100) == 1) && (pfds[0].revents == (short)POLLIN), "poll cross-thread POLLIN");
    P_CHECK(!pthread_join(trig, NULL), "poll trigger join");

    struct pollfd out_pfd = { .fd = STDOUT_FILENO, .events = (short)POLLOUT, .revents = 0 };
    P_CHECK((poll(&out_pfd, 1U, 0) == 1) && (out_pfd.revents & (short)POLLOUT), "poll stdout POLLOUT");

    /* close & unregister & 确认无节点泄漏 */
    P_CHECK(!close(fd), "close pmem");
    P_CHECK((close(fd) == -1) && (errno == EBADF), "double close EBADF");
    P_CHECK(!ek_vfs_unregister("/dev/posix_mem"), "unregister /dev/posix_mem");
    P_CHECK(ek_vfs_node_avail() == nodes_before, "vfs node count restored");

    return 0;
}
#    endif /* EKCFG_POSIX_FS == 1 */

int posix_test_run(void)
{
    EK_LOG_INFO("========== test_posix start ==========");

    if (_test_clock_and_sleep()) return -1;
    EK_LOG_INFO("[PASS] clock & sleep");

    if (_test_threads_and_sched()) return -1;
    EK_LOG_INFO("[PASS] threads, sched, _np & detached reap");

    if (_test_mutex()) return -1;
    EK_LOG_INFO("[PASS] mutex (initializer/normal/errorcheck/recursive/timedlock)");

    if (_test_condvar()) return -1;
    EK_LOG_INFO("[PASS] condvar (initializer/monotonic/broadcast/timedwait)");

    if (_test_rwlock_barrier_once()) return -1;
    EK_LOG_INFO("[PASS] rwlock, barrier (SERIAL_THREAD) & nested pthread_once");

    if (_test_tsd_and_sem()) return -1;
    EK_LOG_INFO("[PASS] pthread_key TSD destructors & semaphore");

#    if EKCFG_POSIX_FS == 1
    if (_test_vfs_posix()) return -1;
    EK_LOG_INFO("[PASS] vfs posix file I/O (open/read/write/lseek/pread/pwrite/ioctl/fcntl/stat/poll)");
#    endif

    EK_LOG_INFO("========== test_posix ALL PASS ==========");
    return 0;
}

#endif /* (EKCFG_OS == 1) && (EKCFG_POSIX == 1) */
