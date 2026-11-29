/**
 * @file bsp_spi_flash.h
 * @brief 外部 SPI NOR Flash 驱动（挂载于 /dev/bus/spi4/flash0）
 *
 * 遵循标准 JEDEC 25Q 指令集（兼容 GD25Qxx / W25Qxx 等），
 * 首次 open 时自动读取 JEDEC ID (0x9F) 探测芯片容量。
 */

#ifndef BSP_SPI_FLASH_H
#define BSP_SPI_FLASH_H

#include "main.h"

/** VFS 设备路径与基础参数 */
#define BSP_SPI_FLASH_DEV_NAME    "flash0"
#define BSP_SPI_FLASH_VFS_PATH    "/dev/bus/spi4/flash0"
#define BSP_SPI_FLASH_PAGE_SIZE   (256U)
#define BSP_SPI_FLASH_SECTOR_SIZE (4096U)

/** ioctl 请求码 */
#define BSP_SPI_FLASH_IOCTL_GET_INFO     (0x01U) /**< 获取芯片信息，arg: bsp_spi_flash_info_t * */
#define BSP_SPI_FLASH_IOCTL_ERASE_SECTOR (0x02U) /**< 擦除单个 4KB 扇区，arg: const uint32_t *addr */
#define BSP_SPI_FLASH_IOCTL_ERASE_RANGE \
    (0x03U) /**< 擦除指定范围（按 4KB 扇区覆盖），arg: const bsp_spi_flash_erase_t * */
#define BSP_SPI_FLASH_IOCTL_ERASE_CHIP (0x04U) /**< 整片擦除，arg: NULL */

/**
 * @brief SPI NOR Flash 芯片信息
 */
typedef struct
{
    uint32_t jedec_id; /**< 24-bit JEDEC ID: [23:16]=厂商, [15:8]=类型, [7:0]=容量码 */
    uint32_t capacity; /**< 总容量（字节） */
    uint32_t sector_size; /**< 最小擦除扇区大小（字节，4096） */
    uint32_t page_size; /**< 最大页编程大小（字节，256） */
} bsp_spi_flash_info_t;

/**
 * @brief 范围擦除参数（用于 BSP_SPI_FLASH_IOCTL_ERASE_RANGE）
 */
typedef struct
{
    uint32_t addr; /**< 起始字节偏移 */
    size_t size; /**< 待擦除字节数 */
} bsp_spi_flash_erase_t;

#endif /* BSP_SPI_FLASH_H */
