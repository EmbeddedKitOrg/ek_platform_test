// clang-format off
/**
 * @file ek_conf.h
 * @brief 由 lib/ek_platform/tools/menuconfig.py 基于 boot.config 自动生成
 * @note 建议通过 menuconfig 更新配置，而非手工修改本文件。
 */

#ifndef EK_CONF_H
#define EK_CONF_H

/* ========================================================================
 * 平台 / 运行环境
 * ======================================================================== */

#define EKCFG_MINIMAL (1)
#define EKCFG_NEWLIB (0)
#define EKCFG_IO_LWPRTF (0)
#define EKCFG_STATIC_ALLOC (1)
#define EKCFG_IO_CONSOLE_PATH "/dev/uart0"

/* ========================================================================
 * Arch 架构模块
 * ======================================================================== */

#define EKCFG_ARCH (1)
#define EKCFG_ARCH_RAM_VECTOR (1)
#define EKCFG_ARCH_IRQ_COUNT (91)

/* ========================================================================
 * Export / Assert / Log 核心服务
 * ======================================================================== */

#define EKCFG_EXPORT (1)
#define EKCFG_ASSERT (1)
#define EKCFG_LOG (1)
#define EKCFG_LOG_COLOR (1)
#define EKCFG_LOG_BUF_SIZE (128)

/* ========================================================================
 * Heap 内存堆模块
 * ======================================================================== */

#define EKCFG_HEAP_TLSF (0)

/* ========================================================================
 * 容器与工具模块
 * ======================================================================== */

#define EKCFG_STR (0)
#define EKCFG_STR_VIEW (0)
#define EKCFG_LIST (1)
#define EKCFG_VEC (0)
#define EKCFG_RINGBUF (1)
#define EKCFG_RINGBUF_SPSC (1)
#define EKCFG_STREAMBUF (1)
#define EKCFG_STACK (0)
#define EKCFG_BITSTREAM (0)
#define EKCFG_SNAPSHOT (0)
#define EKCFG_SHARED_PTR (0)

/* ========================================================================
 * 调度器与微线程
 * ======================================================================== */

#define EKCFG_EVOKE (0)
#define EKCFG_PICOTHREAD (0)
#define EKCFG_RTOS (0)

/* ========================================================================
 * 设备与总线框架 (dev)
 * ======================================================================== */

#define EKCFG_DEV (1)

/* ========================================================================
 * VFS 虚拟文件系统
 * ======================================================================== */

#define EKCFG_VFS (1)
#define EKCFG_VFS_MAX_FDS (16)
#define EKCFG_VFS_MAX_NODES (30)
#define EKCFG_VFS_NAME_LEN (12)
#define EKCFG_VFS_TREE_DUMP_UTF8 (0)

/* ========================================================================
 * Shell 模块
 * ======================================================================== */

#define EKCFG_SHELL (0)

/* ========================================================================
 * Bootloader
 * ======================================================================== */

#define EKCFG_BOOT (1)
#define EKCFG_BOOT_ROLE (0)
#define EKCFG_BOOT_PROG_ALIGN (4)
#define EKCFG_BOOT_XFER_BUF_SIZE (128)

#endif /* EK_CONF_H */
// clang-format on
