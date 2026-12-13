#include "bsp_spi_flash.h"
#include "bsp_spi.h"

#if EKCFG_DEV == 1
#    include "ek/core/log.h"
#    include "ek/dev/dev.h"
#    include "ek/dev/spi_bus.h"
#    include "ek/mem/static_alloc.h"

#    if EKCFG_VFS == 1
#        include "ek/vfs/vfs_core.h"
#    endif

#    ifndef SEEK_SET
#        define SEEK_SET (0)
#    endif
#    ifndef SEEK_CUR
#        define SEEK_CUR (1)
#    endif
#    ifndef SEEK_END
#        define SEEK_END (2)
#    endif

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
#    define BSP_SPI_FLASH_MAX_HZ        EK_FREQ_M(15)

#    define SR1_BUSY_MASK               (0x01U)

#    define FLASH_PROG_WAIT_LOOPS       (500000U)
#    define FLASH_ERASE_WAIT_LOOPS      (5000000U)

typedef struct
{
    ek_dev_t dev;
    ek_spi_dev_t spi;
    uint32_t jedec_id;
    uint32_t capacity;
    bool probed;
} bsp_spi_flash_dev_t;

static bsp_spi_flash_dev_t s_flash0;

static int _flash_write_enable(bsp_spi_flash_dev_t *flash)
{
    uint8_t cmd = CMD_WRITE_ENABLE;
    return ek_spi_write(&flash->spi, &cmd, 1U);
}

static int _flash_wait_busy(bsp_spi_flash_dev_t *flash, uint32_t max_loops)
{
    uint8_t cmd = CMD_READ_SR1;
    uint8_t sr1 = 0U;

    for (uint32_t i = 0U; i < max_loops; i++)
    {
        int err = ek_spi_write_then_read(&flash->spi, &cmd, 1U, &sr1, 1U);
        if (err < 0) return err;
        if ((sr1 & SR1_BUSY_MASK) == 0U) return 0;
    }

    return -ETIMEDOUT;
}

static int _flash_probe(bsp_spi_flash_dev_t *flash)
{
    if (flash->probed) return 0;

    uint8_t cmd = CMD_READ_JEDEC_ID;
    uint8_t id[3] = { 0 };

    int err = ek_spi_write_then_read(&flash->spi, &cmd, 1U, id, sizeof(id));
    if (err < 0) return err;

    uint32_t jedec = ((uint32_t)id[0] << 16U) | ((uint32_t)id[1] << 8U) | (uint32_t)id[2];
    // 全 0 或全 FF 说明总线无器件应答；当前使用 24-bit 地址指令，支持 0x10 (64KB) ~ 0x18 (16MB)
    if (jedec == 0x000000U || jedec == 0xFFFFFFU || id[2] < 0x10U || id[2] > 0x18U)
    {
        EK_LOG_ERROR("invalid spi flash jedec id: 0x%06lX", (unsigned long)jedec);
        return -ENODEV;
    }

    flash->jedec_id = jedec;
    flash->capacity = 1UL << id[2];
    flash->probed = true;
    return 0;
}

static int
_flash_erase_unit(bsp_spi_flash_dev_t *flash, uint32_t addr, uint8_t cmd_op, uint32_t unit_size, uint32_t wait_loops)
{
    if (addr >= flash->capacity) return -EINVAL;

    uint32_t aligned_addr = addr & ~(unit_size - 1U);
    int err = _flash_write_enable(flash);
    if (err < 0) return err;

    uint8_t cmd[4] = {
        cmd_op,
        (uint8_t)(aligned_addr >> 16U),
        (uint8_t)(aligned_addr >> 8U),
        (uint8_t)(aligned_addr),
    };
    err = ek_spi_write(&flash->spi, cmd, sizeof(cmd));
    if (err < 0) return err;

    return _flash_wait_busy(flash, wait_loops);
}

static int _flash_erase_sector(bsp_spi_flash_dev_t *flash, uint32_t addr)
{
    return _flash_erase_unit(flash, addr, CMD_SECTOR_ERASE, BSP_SPI_FLASH_SECTOR_SIZE, FLASH_ERASE_WAIT_LOOPS);
}

static int _flash_erase_block64k(bsp_spi_flash_dev_t *flash, uint32_t addr)
{
    return _flash_erase_unit(
        flash, addr, CMD_BLOCK_ERASE_64K, BSP_SPI_FLASH_BLOCK64K_SIZE, FLASH_ERASE_WAIT_LOOPS * 2U);
}

static int _flash_page_program(bsp_spi_flash_dev_t *flash, uint32_t addr, const uint8_t *data, size_t len)
{
    int err = _flash_write_enable(flash);
    if (err < 0) return err;

    // 借助两段 SPI 传输在单次片选期间零拷贝连续发送指令头与页数据
    uint8_t cmd[4] = {
        CMD_PAGE_PROGRAM,
        (uint8_t)(addr >> 16U),
        (uint8_t)(addr >> 8U),
        (uint8_t)(addr),
    };
    err = ek_spi_write_then_write(&flash->spi, cmd, sizeof(cmd), data, len);
    if (err < 0) return err;

    return _flash_wait_busy(flash, FLASH_PROG_WAIT_LOOPS);
}

static int _flash_open(ek_dev_t *dev, int flags)
{
    __EK_UNUSED(flags);
    bsp_spi_flash_dev_t *flash = EK_CONTAINER_OF(dev, bsp_spi_flash_dev_t, dev);
    return _flash_probe(flash);
}

static int _flash_close(ek_dev_t *dev)
{
    __EK_UNUSED(dev);
    return 0;
}

static ssize_t _flash_read(ek_dev_t *dev, void *buf, size_t count, ek_off_t *offset, int flags)
{
    __EK_UNUSED(flags);
    bsp_spi_flash_dev_t *flash = EK_CONTAINER_OF(dev, bsp_spi_flash_dev_t, dev);
    if (!flash->probed || !offset) return -EINVAL;
    if (count == 0U) return 0;
    if (!buf || *offset < 0) return -EINVAL;

    uint32_t pos = (uint32_t)(*offset);
    if (pos >= flash->capacity) return 0;

    size_t to_read = EK_MIN(count, (size_t)(flash->capacity - pos));

    uint8_t cmd[4] = {
        CMD_READ_DATA,
        (uint8_t)(pos >> 16U),
        (uint8_t)(pos >> 8U),
        (uint8_t)(pos),
    };
    int err = ek_spi_write_then_read(&flash->spi, cmd, sizeof(cmd), buf, to_read);
    if (err < 0) return err;

    *offset += (ek_off_t)to_read;
    return (ssize_t)to_read;
}

static ssize_t _flash_write(ek_dev_t *dev, const void *buf, size_t count, ek_off_t *offset, int flags)
{
    __EK_UNUSED(flags);
    bsp_spi_flash_dev_t *flash = EK_CONTAINER_OF(dev, bsp_spi_flash_dev_t, dev);
    if (!flash->probed || !offset) return -EINVAL;
    if (count == 0U) return 0;
    if (!buf || *offset < 0) return -EINVAL;

    uint32_t pos = (uint32_t)(*offset);
    if (pos >= flash->capacity) return -ENOSPC;

    size_t to_write = EK_MIN(count, (size_t)(flash->capacity - pos));
    const uint8_t *src = (const uint8_t *)buf;
    size_t written = 0U;

    while (written < to_write)
    {
        uint32_t cur = pos + (uint32_t)written;
        size_t page_rem = BSP_SPI_FLASH_PAGE_SIZE - (cur & (BSP_SPI_FLASH_PAGE_SIZE - 1U));
        size_t chunk = to_write - written;
        if (chunk > page_rem) chunk = page_rem;

        int err = _flash_page_program(flash, cur, src + written, chunk);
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

static ek_off_t _flash_lseek(ek_dev_t *dev, ek_off_t offset, int whence, ek_off_t *current)
{
    bsp_spi_flash_dev_t *flash = EK_CONTAINER_OF(dev, bsp_spi_flash_dev_t, dev);
    if (!flash->probed || !current) return -EINVAL;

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
            base = (ek_off_t)flash->capacity;
            break;
        default:
            return -EINVAL;
    }

    ek_off_t target = base + offset;
    if (target < 0 || target > (ek_off_t)flash->capacity) return -EINVAL;

    *current = target;
    return target;
}

static int _flash_ioctl(ek_dev_t *dev, uint32_t request, void *arg)
{
    bsp_spi_flash_dev_t *flash = EK_CONTAINER_OF(dev, bsp_spi_flash_dev_t, dev);
    if (!flash->probed) return -EINVAL;

    switch (request)
    {
        case BSP_SPI_FLASH_IOCTL_GET_INFO:
            {
                if (!arg) return -EINVAL;
                bsp_spi_flash_info_t *info = (bsp_spi_flash_info_t *)arg;
                info->jedec_id = flash->jedec_id;
                info->capacity = flash->capacity;
                info->sector_size = BSP_SPI_FLASH_SECTOR_SIZE;
                info->page_size = BSP_SPI_FLASH_PAGE_SIZE;
                return 0;
            }
        case BSP_SPI_FLASH_IOCTL_ERASE_SECTOR:
            {
                if (!arg) return -EINVAL;
                uint32_t addr = *(const uint32_t *)arg;
                return _flash_erase_sector(flash, addr);
            }
        case BSP_SPI_FLASH_IOCTL_ERASE_RANGE:
            {
                if (!arg) return -EINVAL;
                const bsp_spi_flash_erase_t *req = (const bsp_spi_flash_erase_t *)arg;
                if (req->size == 0U) return 0;
                if (req->addr >= flash->capacity || req->size > (size_t)(flash->capacity - req->addr)) return -EINVAL;

                uint32_t start = req->addr & ~(BSP_SPI_FLASH_SECTOR_SIZE - 1U);
                uint32_t end = req->addr + (uint32_t)req->size;
                uint32_t cur = start;
                while (cur < end)
                {
                    if ((cur & (BSP_SPI_FLASH_BLOCK64K_SIZE - 1U)) == 0U && (end - cur) >= BSP_SPI_FLASH_BLOCK64K_SIZE)
                    {
                        int err = _flash_erase_block64k(flash, cur);
                        if (err < 0) return err;
                        cur += BSP_SPI_FLASH_BLOCK64K_SIZE;
                    }
                    else
                    {
                        int err = _flash_erase_sector(flash, cur);
                        if (err < 0) return err;
                        cur += BSP_SPI_FLASH_SECTOR_SIZE;
                    }
                }
                return 0;
            }
        case BSP_SPI_FLASH_IOCTL_ERASE_CHIP:
            {
                int err = _flash_write_enable(flash);
                if (err < 0) return err;

                uint8_t cmd = CMD_CHIP_ERASE;
                err = ek_spi_write(&flash->spi, &cmd, 1U);
                if (err < 0) return err;

                return _flash_wait_busy(flash, FLASH_ERASE_WAIT_LOOPS * 10U);
            }
        default:
            return -ENOTSUP;
    }
}

static const ek_dev_ops_t s_flash_dev_ops = {
    .open = _flash_open,
    .read = _flash_read,
    .write = _flash_write,
    .lseek = _flash_lseek,
    .ioctl = _flash_ioctl,
    .close = _flash_close,
};

#    if EKCFG_STATIC_ALLOC == 1
static int _static_alloc_init_flash0(void)
{
    ek_spi_bus_t *bus = ek_spi_bus_find(BSP_SPI4_BUS_NAME);
    if (!bus) return -ENODEV;

    static const ek_spi_cfg_t cfg = {
        .max_hz = BSP_SPI_FLASH_MAX_HZ,
        .mode = EK_SPI_MODE_0,
        .bits_per_word = 8U,
    };

    int err = ek_spi_dev_init(&s_flash0.spi, bus, BSP_SPI4_CS_FLASH, &cfg);
    if (err < 0) return err;

    return ek_dev_register(&s_flash0.dev, BSP_SPI_FLASH_DEV_NAME, &s_flash_dev_ops, NULL, EK_DEV_FLAG_NONE);
}

EK_STATIC_ALLOC_REGISTER(flash0, EK_STATIC_ALLOC_ORDER_DEV, _static_alloc_init_flash0);
#    endif

#endif /* EKCFG_DEV == 1 */
