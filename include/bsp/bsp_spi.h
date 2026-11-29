/**
 * @file bsp_spi.h
 * @brief GD32F470 SPI4 总线驱动（基于 VFS 总线框架 /dev/bus/spi4）
 *
 * 原理图引脚分配（梁山派 GD32F470）：
 * - PF6: SPI4_CS0 (软件片选，接外部 NOR Flash /CS，板载 10k 上拉)
 * - PF7: SPI4_CLK (GPIO_AF_5)
 * - PF8: SPI4_MISO (GPIO_AF_5)
 * - PF9: SPI4_MOSI (GPIO_AF_5)
 */

#ifndef BSP_SPI_H
#define BSP_SPI_H

#include "main.h"

#if EKCFG_VFS == 1
#    include "ek/vfs/vfs_bus.h"
#endif

#define BSP_SPI4           SPI4
#define BSP_SPI4_RCU       RCU_SPI4
#define BSP_SPI4_GPIO_RCU  RCU_GPIOF
#define BSP_SPI4_GPIO_PORT GPIOF
#define BSP_SPI4_GPIO_AF   GPIO_AF_5

#define BSP_SPI4_CS0_PORT  GPIOF
#define BSP_SPI4_CS0_PIN   GPIO_PIN_6
#define BSP_SPI4_SCK_PIN   GPIO_PIN_7
#define BSP_SPI4_MISO_PIN  GPIO_PIN_8
#define BSP_SPI4_MOSI_PIN  GPIO_PIN_9

/** SPI4 VFS 总线名（完整路径 /dev/bus/spi4） */
#define BSP_SPI4_BUS_NAME "spi4"

/** SPI4 从机片选编号（对应 ek_vfs_bus_ops_t::xfer 的 addr 参数） */
#define BSP_SPI4_CS_FLASH (0U)

#ifdef __cplusplus
extern "C"
{
#endif

/**
 * @brief 初始化 SPI4 外设与 GPIO 引脚
 */
void bsp_spi4_init(void);

#if EKCFG_VFS == 1
/**
 * @brief 获取已注册的 SPI4 VFS 总线对象指针
 * @return 总线对象指针（用于挂载设备数据面直接调用 ops->xfer）
 */
ek_vfs_bus_t *bsp_spi4_get_bus(void);
#endif

#ifdef __cplusplus
}
#endif

#endif /* BSP_SPI_H */
