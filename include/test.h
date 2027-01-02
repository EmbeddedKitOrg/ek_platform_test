#ifndef TEST_H
#define TEST_H

#include "main.h"

#include "ek/core/log.h"
#include "ek/mem/heap.h"
#include "ek/core/export.h"

#define TEST_FAIL(msg)             \
    do                             \
    {                              \
        EK_LOG_ERROR("%s", (msg)); \
        exit(1);                   \
    } while (0)

#define TEST_ASSERT(cond, msg) \
    do                         \
    {                          \
        if (!(cond))           \
        {                      \
            TEST_FAIL(msg);    \
        }                      \
    } while (0)

#define TEST_ASSERT_EQ(a, b, msg) \
    do                            \
    {                             \
        if ((a) != (b))           \
        {                         \
            TEST_FAIL(msg);       \
        }                         \
    } while (0)

#define PI (3.1415926f)

typedef struct
{
    uint8_t name;
    float score;
} student_t;

void picothread_test_init(void);
void heap_test(void);
void ringbuf_test(void);
void streambuf_test(void);
void stack_test(void);
void str_test(void);
void str_view_test(void);
void vec_test(void);
void snapshot_test(void);
void evoke_test(void);
void vfs_test(void);
void shell_test(void);
void os_test(void);
int os_test_run(void);
int workq_test_run(void);
int timeslice_test_run(void);
int event_test_run(void);
int timer_test_run(void);
int os_conformance_test(void);
void os_stackoverflow_test(void);
int fpu_test(void);
#if (EKCFG_OS == 1) && (EKCFG_OS_TLS == 1)
int tls_test_run(void);
#endif
#if (EKCFG_OS == 1) && (EKCFG_POSIX == 1)
int posix_test_run(void);
#endif

#endif // TEST_H
