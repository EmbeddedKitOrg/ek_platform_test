#include "bsp_spi_flash.h"
#include "bsp_spi.h"

#if EKCFG_VFS == 1
#    include "ek/core/log.h"
#    include "ek/vfs/vfs_bus.h"
#    include "ek/vfs/vfs_core.h"

EK_LOG_MODULE(__FILE_NAME__, EK_LOG_LEVEL_WARN);

#    define CMD_WRITE_ENABLE            (0x06U)
#    define CMD_READ_SR1                (0x05U)
#    define CMD_READ_DATA               (0x03U)
#    define CMD_PAGE_PROGRAM            (0x02U)
#    define CMD_SECTOR_ERASE            (0x20U)
#    define CMD_BLOCK_ERASE_64K         (0xD8U)
#    define CMD_CHIP_ERASE              (0xC7U)
#    define CMD_READ_JEDEC_ID           (0x9FU)

#    define BSP_SPI_FLASH_BLOCK64K_SIZE (65536U)

#    define SR1_BUSY_MASK               (0x01U)

#    define FLASH_PROG_WAIT_LOOPS       (500000U)
#    define FLASH_ERASE_WAIT_LOOPS      (5000000U)

typedef struct
{
    ek_vfs_bus_t *(*get_bus)(void);
    uint16_t cs_addr;
    uint32_t jedec_id;
    uint32_t capacity;
    bool probed;
} bsp_spi_flash_dev_t;

static bsp_spi_flash_dev_t s_flash0_dev = {
    .get_bus = bsp_spi4_get_bus,
    .cs_addr = BSP_SPI4_CS_FLASH,
};

static int _flash_xfer(bsp_spi_flash_dev_t *dev, const uint8_t *tx, size_t tx_len, uint8_t *rx, size_t rx_len)
{
    ek_vfs_bus_t *bus = dev->get_bus();
    if (!bus || !bus->ops || !bus->ops->xfer) return -ENODEV;
    return bus->ops->xfer(bus, dev->cs_addr, (const char *)tx, tx_len, rx, rx_len);
}

static int _flash_write_enable(bsp_spi_flash_dev_t *dev)
{
    uint8_t cmd = CMD_WRITE_ENABLE;
    return _flash_xfer(dev, &cmd, 1U, NULL, 0U);
}

static int _flash_wait_busy(bsp_spi_flash_dev_t *dev, uint32_t max_loops)
{
    uint8_t cmd = CMD_READ_SR1;
    uint8_t sr1 = 0U;

    for (uint32_t i = 0U; i < max_loops; i++)
    {
        int err = _flash_xfer(dev, &cmd, 1U, &sr1, 1U);
        if (err < 0) return err;
        if ((sr1 & SR1_BUSY_MASK) == 0U) return 0;
    }

    return -ETIMEDOUT;
}

static int _flash_probe(bsp_spi_flash_dev_t *dev)
{
    if (dev->probed) return 0;

    uint8_t cmd = CMD_READ_JEDEC_ID;
    uint8_t id[3] = { 0 };

    int err = _flash_xfer(dev, &cmd, 1U, id, sizeof(id));
    if (err < 0) return err;

    uint32_t jedec = ((uint32_t)id[0] << 16U) | ((uint32_t)id[1] << 8U) | (uint32_t)id[2];
    // 全 0 或全 FF 说明总线无器件应答；当前使用 24-bit 地址指令，支持 0x10 (64KB) ~ 0x18 (16MB)
    if (jedec == 0x000000U || jedec == 0xFFFFFFU || id[2] < 0x10U || id[2] > 0x18U)
    {
        EK_LOG_ERROR("invalid spi flash jedec id: 0x%06lX", (unsigned long)jedec);
        return -ENODEV;
    }

    dev->jedec_id = jedec;
    dev->capacity = 1UL << id[2];
    dev->probed = true;
    return 0;
}

static int
_flash_erase_unit(bsp_spi_flash_dev_t *dev, uint32_t addr, uint8_t cmd_op, uint32_t unit_size, uint32_t wait_loops)
{
    if (addr >= dev->capacity) return -EINVAL;

    uint32_t aligned_addr = addr & ~(unit_size - 1U);
    int err = _flash_write_enable(dev);
    if (err < 0) return err;

    uint8_t cmd[4] = {
        cmd_op,
        (uint8_t)(aligned_addr >> 16U),
        (uint8_t)(aligned_addr >> 8U),
        (uint8_t)(aligned_addr),
    };
    err = _flash_xfer(dev, cmd, sizeof(cmd), NULL, 0U);
    if (err < 0) return err;

    return _flash_wait_busy(dev, wait_loops);
}

static int _flash_erase_sector(bsp_spi_flash_dev_t *dev, uint32_t addr)
{
    return _flash_erase_unit(dev, addr, CMD_SECTOR_ERASE, BSP_SPI_FLASH_SECTOR_SIZE, FLASH_ERASE_WAIT_LOOPS);
}

static int _flash_erase_block64k(bsp_spi_flash_dev_t *dev, uint32_t addr)
{
    return _flash_erase_unit(dev, addr, CMD_BLOCK_ERASE_64K, BSP_SPI_FLASH_BLOCK64K_SIZE, FLASH_ERASE_WAIT_LOOPS * 2U);
}

static int _flash_page_program(bsp_spi_flash_dev_t *dev, uint32_t addr, const uint8_t *data, size_t len)
{
    int err = _flash_write_enable(dev);
    if (err < 0) return err;

    // 单次 xfer 内保持 CS 拉低连续发出 4 字节指令+地址与最多 256 字节页数据
    uint8_t frame[4U + BSP_SPI_FLASH_PAGE_SIZE];
    frame[0] = CMD_PAGE_PROGRAM;
    frame[1] = (uint8_t)(addr >> 16U);
    frame[2] = (uint8_t)(addr >> 8U);
    frame[3] = (uint8_t)(addr);
    memcpy(&frame[4], data, len);

    err = _flash_xfer(dev, frame, 4U + len, NULL, 0U);
    if (err < 0) return err;

    return _flash_wait_busy(dev, FLASH_PROG_WAIT_LOOPS);
}

static int _flash_open(void *node_priv, int flags, void **file_priv)
{
    __EK_UNUSED(flags);
    bsp_spi_flash_dev_t *dev = (bsp_spi_flash_dev_t *)node_priv;
    if (!dev) return -EINVAL;

    int err = _flash_probe(dev);
    if (err < 0) return err;

    *file_priv = dev;
    return 0;
}

static int _flash_close(void *file_priv)
{
    __EK_UNUSED(file_priv);
    return 0;
}

static ssize_t _flash_read(void *file_priv, void *buf, size_t count, ek_off_t *offset)
{
    bsp_spi_flash_dev_t *dev = (bsp_spi_flash_dev_t *)file_priv;
    if (!dev || !dev->probed || !offset) return -EINVAL;
    if (count == 0U) return 0;
    if (!buf) return -EINVAL;

    if (*offset < 0) return -EINVAL;
    uint32_t pos = (uint32_t)(*offset);
    if (pos >= dev->capacity) return 0;

    size_t avail = (size_t)(dev->capacity - pos);
    size_t to_read = count < avail ? count : avail;

    uint8_t cmd[4] = {
        CMD_READ_DATA,
        (uint8_t)(pos >> 16U),
        (uint8_t)(pos >> 8U),
        (uint8_t)(pos),
    };
    int err = _flash_xfer(dev, cmd, sizeof(cmd), (uint8_t *)buf, to_read);
    if (err < 0) return err;

    *offset += (ek_off_t)to_read;
    return (ssize_t)to_read;
}

static ssize_t _flash_write(void *file_priv, const void *buf, size_t count, ek_off_t *offset)
{
    bsp_spi_flash_dev_t *dev = (bsp_spi_flash_dev_t *)file_priv;
    if (!dev || !dev->probed || !offset) return -EINVAL;
    if (count == 0U) return 0;
    if (!buf) return -EINVAL;

    if (*offset < 0) return -EINVAL;
    uint32_t pos = (uint32_t)(*offset);
    if (pos >= dev->capacity) return -ENOSPC;

    size_t avail = (size_t)(dev->capacity - pos);
    size_t to_write = count < avail ? count : avail;
    const uint8_t *src = (const uint8_t *)buf;
    size_t written = 0U;

    while (written < to_write)
    {
        uint32_t cur = pos + (uint32_t)written;
        size_t page_rem = BSP_SPI_FLASH_PAGE_SIZE - (cur & (BSP_SPI_FLASH_PAGE_SIZE - 1U));
        size_t chunk = to_write - written;
        if (chunk > page_rem) chunk = page_rem;

        int err = _flash_page_program(dev, cur, src + written, chunk);
        if (err < 0)
        {
            if (written > 0U)
            {
                *offset += (ek_off_t)written;
                return (ssize_t)written;
            }
            return err;
        }

        written += chunk;
    }

    *offset += (ek_off_t)written;
    return (ssize_t)written;
}

static ek_off_t _flash_lseek(void *file_priv, ek_off_t offset, int whence, ek_off_t *current)
{
    bsp_spi_flash_dev_t *dev = (bsp_spi_flash_dev_t *)file_priv;
    if (!dev || !dev->probed || !current) return -EINVAL;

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
            base = (ek_off_t)dev->capacity;
            break;
        default:
            return -EINVAL;
    }

    ek_off_t target = base + offset;
    if (target < 0 || target > (ek_off_t)dev->capacity) return -EINVAL;

    *current = target;
    return target;
}

static int _flash_ioctl(void *file_priv, uint32_t request, void *arg)
{
    bsp_spi_flash_dev_t *dev = (bsp_spi_flash_dev_t *)file_priv;
    if (!dev || !dev->probed) return -EINVAL;

    switch (request)
    {
        case BSP_SPI_FLASH_IOCTL_GET_INFO:
            {
                if (!arg) return -EINVAL;
                bsp_spi_flash_info_t *info = (bsp_spi_flash_info_t *)arg;
                info->jedec_id = dev->jedec_id;
                info->capacity = dev->capacity;
                info->sector_size = BSP_SPI_FLASH_SECTOR_SIZE;
                info->page_size = BSP_SPI_FLASH_PAGE_SIZE;
                return 0;
            }
        case BSP_SPI_FLASH_IOCTL_ERASE_SECTOR:
            {
                if (!arg) return -EINVAL;
                uint32_t addr = *(const uint32_t *)arg;
                return _flash_erase_sector(dev, addr);
            }
        case BSP_SPI_FLASH_IOCTL_ERASE_RANGE:
            {
                if (!arg) return -EINVAL;
                const bsp_spi_flash_erase_t *req = (const bsp_spi_flash_erase_t *)arg;
                if (req->size == 0U) return 0;
                if (req->addr >= dev->capacity || req->size > (size_t)(dev->capacity - req->addr)) return -EINVAL;

                uint32_t start = req->addr & ~(BSP_SPI_FLASH_SECTOR_SIZE - 1U);
                uint32_t end = req->addr + (uint32_t)req->size;
                uint32_t cur = start;
                while (cur < end)
                {
                    if ((cur & (BSP_SPI_FLASH_BLOCK64K_SIZE - 1U)) == 0U && (end - cur) >= BSP_SPI_FLASH_BLOCK64K_SIZE)
                    {
                        int err = _flash_erase_block64k(dev, cur);
                        if (err < 0) return err;
                        cur += BSP_SPI_FLASH_BLOCK64K_SIZE;
                    }
                    else
                    {
                        int err = _flash_erase_sector(dev, cur);
                        if (err < 0) return err;
                        cur += BSP_SPI_FLASH_SECTOR_SIZE;
                    }
                }
                return 0;
            }
        case BSP_SPI_FLASH_IOCTL_ERASE_CHIP:
            {
                int err = _flash_write_enable(dev);
                if (err < 0) return err;

                uint8_t cmd = CMD_CHIP_ERASE;
                err = _flash_xfer(dev, &cmd, 1U, NULL, 0U);
                if (err < 0) return err;

                return _flash_wait_busy(dev, FLASH_ERASE_WAIT_LOOPS * 10U);
            }
        default:
            return -ENOTSUP;
    }
}

static const ek_vfs_ops_t s_flash_vfs_ops = {
    .open = _flash_open,
    .read = _flash_read,
    .write = _flash_write,
    .lseek = _flash_lseek,
    .ioctl = _flash_ioctl,
    .close = _flash_close,
};

EK_DEFINE_VFS_BUS_DEV(s_spi_flash0, BSP_SPI4_BUS_NAME, BSP_SPI_FLASH_DEV_NAME, &s_flash_vfs_ops, &s_flash0_dev);

#endif /* EKCFG_VFS == 1 */
