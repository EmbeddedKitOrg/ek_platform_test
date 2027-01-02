// clang-format off
/**
 * @file ek_conf.h
 * @brief 由 lib/ek_platform/tools/menuconfig.py 基于 ek.config 自动生成
 * @note 建议通过 menuconfig 更新配置，而非手工修改本文件。
 */

#ifndef EK_CONF_H
#define EK_CONF_H

#define EKCFG_MINIMAL (0)

/* ========================================================================
 * Architecture
 * ======================================================================== */

#define EKCFG_ARCH (1)
#define EKCFG_ARCH_RAM_VECTOR (1)
#define EKCFG_ARCH_IRQ_COUNT (91)

/* ========================================================================
 * Core Services
 * ======================================================================== */

#define EKCFG_EXPORT (1)
#define EKCFG_ERR_NAME (1)
#define EKCFG_NEWLIB (0)
#define EKCFG_IO_LWPRTF (0)
#define EKCFG_LOG (1)
#define EKCFG_LOG_COLOR (1)
#define EKCFG_LOG_BUF_SIZE (128)

/* ========================================================================
 * Memory & Allocator
 * ======================================================================== */

#define EKCFG_STATIC_ALLOC (1)
#define EKCFG_HEAP_TLSF (1)
#define EKCFG_HEAP_SECTION ".tcmram"
#define EKCFG_HEAP_SIZE (65536)
#define EKCFG_SLAB (1)
#define EKCFG_ARENA (1)

/* ========================================================================
 * Containers
 * ======================================================================== */

#define EKCFG_STR (1)
#define EKCFG_STR_VIEW (1)
#define EKCFG_LIST (1)
#define EKCFG_VEC (1)
#define EKCFG_RINGBUF (1)
#define EKCFG_RINGBUF_SPSC (1)
#define EKCFG_STREAMBUF (1)
#define EKCFG_STACK (1)
#define EKCFG_BITSTREAM (0)
#define EKCFG_SNAPSHOT (1)
#define EKCFG_SHARED_PTR (0)

/* ========================================================================
 * Scheduler & RTOS
 * ======================================================================== */

#define EKCFG_EVOKE (0)
#define EKCFG_OS (1)
#define EKCFG_PICOTHREAD (1)
#define EKCFG_PICOTHREAD_SEM (1)
#define EKCFG_PICOTHREAD_MSG (1)
#define EKCFG_PT_PRIO_LOWEST (31)
#define EKCFG_OS_KERNEL_TIMEBASE_HZ (1000000)
#define EKCFG_OS_THREADS_MAX (16)
#define EKCFG_OS_THREAD_MIN_PRIO (31)
#define EKCFG_OS_THREAD_NAME_LEN (16)
#define EKCFG_OS_THREAD_MIN_STACK (256)
#define EKCFG_OS_IDLE_THREAD_STACK (512)
#define EKCFG_OS_KERNEL_STACKOVERFLOW_CHECK (2)
#define EKCFG_OS_KERNEL_STATS (1)
#define EKCFG_OS_KERNEL_TIMESLICE (1)
#define EKCFG_OS_KERNEL_TIMESLICE_MS (1)
#define EKCFG_OS_KERNEL_TIMESLICE_PRIO (0)
#define EKCFG_OS_ISR_WORKQ (1)
#define EKCFG_OS_ISR_WORKQ_PRIO (0)
#define EKCFG_OS_ISR_WORKQ_STACK (1024)
#define EKCFG_OS_TLS (1)
#define EKCFG_OS_TLS_STATIC_SIZE (32)

/* ========================================================================
 * Device & Bus Framework (dev)
 * ======================================================================== */

#define EKCFG_DEV (1)

/* ========================================================================
 * Virtual File System (VFS)
 * ======================================================================== */

#define EKCFG_VFS (1)
#define EKCFG_IO_CONSOLE_PATH "/dev/uart0"
#define EKCFG_VFS_MAX_FDS (16)
#define EKCFG_VFS_MAX_NODES (30)
#define EKCFG_VFS_NAME_LEN (12)
#define EKCFG_VFS_TREE_DUMP_UTF8 (1)

/* ========================================================================
 * Shell
 * ======================================================================== */

#define EKCFG_SHELL (1)
#define EKCFG_SHELL_PROMPT "gd32f470>"
#define EKCFG_SHELL_BUF_SIZE (256)
#define EKCFG_SHELL_CMD_MAX_ARGS (8)
#define EKCFG_SHELL_UTF8 (1)
#define EKCFG_SHELL_BUILTIN_CMDS (1)
#define EKCFG_SHELL_BUILTIN_HELLO (1)
#define EKCFG_SHELL_BUILTIN_ECHO (1)
#define EKCFG_SHELL_BUILTIN_TREE (1)
#define EKCFG_SHELL_BUILTIN_CLEAR (1)
#define EKCFG_SHELL_BUILTIN_VERSION (1)
#define EKCFG_SHELL_BUILTIN_HELP (1)
#define EKCFG_SHELL_BUILTIN_PS (1)
#define EKCFG_SHELL_CMD_THREAD (1)
#define EKCFG_SHELL_CMD_THREAD_DYNAMIC (0)
#define EKCFG_SHELL_CMD_THREAD_STACK (2048)

/* ========================================================================
 * Bootloader
 * ======================================================================== */

#define EKCFG_BOOT (1)
#define EKCFG_BOOT_ROLE (1)
#define EKCFG_BOOT_PROG_ALIGN (4)
#define EKCFG_BOOT_XFER_BUF_SIZE (128)

/* ========================================================================
 * POSIX Compatibility Layer
 * ======================================================================== */

#define EKCFG_POSIX (1)
#define EKCFG_POSIX_PTHREAD (1)
#define EKCFG_POSIX_PTHREAD_DEFAULT_STACK (2048)
#define EKCFG_POSIX_PTHREAD_KEYS_MAX (16)
#define EKCFG_POSIX_SEM (1)
#define EKCFG_POSIX_CLOCK (1)
#define EKCFG_POSIX_FS (1)
#define EKCFG_POSIX_MQUEUE (1)
#define EKCFG_POSIX_MQUEUE_MAX (8)
#define EKCFG_POSIX_MQUEUE_MAX_DESCS (16)
#define EKCFG_POSIX_MQUEUE_DEFAULT_MAXMSG (8)
#define EKCFG_POSIX_MQUEUE_DEFAULT_MSGSIZE (64)
#define EKCFG_POSIX_TIMER (1)
#define EKCFG_POSIX_TIMERS_MAX (16)
#define EKCFG_POSIX_TIMER_WORKQ_STACK (1024)

#endif /* EK_CONF_H */
// clang-format on
