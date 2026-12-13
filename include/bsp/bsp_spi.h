/**
 * @file bsp_spi.h
 * @brief GD32F470 SPI4 总线驱动（注册为 ek_spi_bus "spi4"）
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

/** SPI4 总线名称与从机片选编号 */
#define BSP_SPI4_BUS_NAME "spi4"
#define BSP_SPI4_CS_FLASH (0U)

#ifdef __cplusplus
extern "C"
{
#endif

/**
 * @brief 初始化 SPI4 外设与 GPIO 引脚
 */
void bsp_spi4_init(void);

#ifdef __cplusplus
}
#endif

#endif /* BSP_SPI_H */
