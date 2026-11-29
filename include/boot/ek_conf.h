/**
 * @file ek_conf.h 模板
 *
 * 使用方法:
 *   1. 将此文件复制到你的项目 include 路径中，命名为 ek_conf.h
 *   2. 确保你的 include 路径优先级高于 ek_utils/inc/
 *   3. 只保留你需要覆盖的宏，删除其余行
 *      （未定义的宏会从 lib/ek_platform/include/ek/conf_internal.h 取默认值）
 */

#ifndef EK_CONF_H
#define EK_CONF_H

#define EKCFG_MINIMAL         (1)
#define EKCFG_EXPORT          (1)
#define EKCFG_PICOLIBC        (1)
#define EKCFG_IO_LWPRTF       (0)
#define EKCFG_RINGBUF         (1)
#define EKCFG_RINGBUF_SPSC    (1)
#define EKCFG_IO_CONSOLE_PATH "/dev/uart0"
#define EKCFG_STATIC_ALLOC    (1)
#define EKCFG_LOG             (1)
#define EKCFG_LOG_COLOR       (1)
#define EKCFG_ASSERT          (1)
#define EKCFG_VFS             (1)
#define EKCFG_BOOT            (1)
#define EKCFG_BOOT_ROLE       (0)
#define EKCFG_ARCH_RAM_VECTOR (1)
#define EKCFG_ARCH_IRQ_COUNT  (91)

#endif /* EK_CONF_H */
