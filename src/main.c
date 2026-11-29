#include "main.h"
#include "test.h"

#include "bsp_uart.h"
#include "bsp_led.h"
#include "bsp_timer.h"
#include "bsp_os_timer.h"

#include "ek/core/export.h"
#include "ek/core/log.h"
#include "ek/os/kernel.h"
#include "ek/sched/picothread.h"
#include "ek/vfs/vfs_core.h"

EK_LOG_MODULE(__FILE_NAME__, EK_LOG_LEVEL_NONE);

int main(void)
{
    // evoke_test();
    // picothread_test_init();
    // ringbuf_test();
    // stack_test();
    // snapshot_test();
    // str_test();
    // str_view_test();
    // vec_test();
    // vfs_test();
    // shell_test();
    EK_LOG_INFO("hello (%s)", ek_build_mode_str());

#if EKCFG_RTOS == 1
    EK_LOG_INFO("main: entering RTOS");

    {
        extern uint32_t _sram_vtor_start[];
        extern void ek_arch_start_first_thread(void);
        extern void ek_arch_switch_thread(void);
        uint32_t *vt = (uint32_t *)(uintptr_t)SCB->VTOR;
        EK_LOG_INFO("VTOR=0x%08lx sram=0x%08lx heap=%lu",
                    (unsigned long)SCB->VTOR,
                    (unsigned long)(uintptr_t)_sram_vtor_start,
                    (unsigned long)ek_heap_total_size());
        EK_LOG_INFO("svc   vec=0x%08lx want=0x%08lx",
                    (unsigned long)vt[11],
                    (unsigned long)(uintptr_t)ek_arch_start_first_thread);
        EK_LOG_INFO(
            "pendsv vec=0x%08lx want=0x%08lx", (unsigned long)vt[14], (unsigned long)(uintptr_t)ek_arch_switch_thread);
    }

#    if defined(EK_RUN_THREAD_METRIC)
    extern void tm_main(void);
    EK_LOG_INFO("main: starting Thread-Metric benchmark");
    tm_main();
#    elif defined(EK_RUN_LATENCY_MEASURE)
    extern void lm_main(void);
    EK_LOG_INFO("main: starting latency_measure benchmark");
    lm_main();
#    elif defined(EK_RUN_STACKOVERFLOW_TEST)
    EK_LOG_INFO("main: starting stack overflow test");
    os_stackoverflow_test();
    ek_os_kernel_start(&g_bsp_os_timer_ops);
#    else
#        if EKCFG_SHELL == 1
    shell_test();
    EK_LOG_INFO("main: shell thread created, starting kernel");
#        else
    os_test(); /* 创建自检线程，内核启动后才开始运行 */
    EK_LOG_INFO("main: os_test done, starting kernel");
#        endif
    ek_os_kernel_start(&g_bsp_os_timer_ops);
#    endif
    EK_LOG_ERROR("main: kernel start returned unexpectedly");
#endif

    while (1)
    {
    }
}

uint32_t ek_port_log_get_tick(void)
{
#if EKCFG_RTOS == 1
    return (uint32_t)(ek_os_kernel_time() / 1000UL);
#endif
    return 0;
}

