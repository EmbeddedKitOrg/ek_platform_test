#include "main.h"
#include "bsp_spi_flash.h"
#include "ek/boot/boot.h"
#include "ek/core/log.h"
#include "ek/vfs/vfs_core.h"

EK_LOG_MODULE(__FILE_NAME__, EK_LOG_LEVEL_INFO);

#define FMC_FLASH_BASE (0x08000000UL)
#define FMC_FLASH_END  (0x08100000UL)
#define FMC_ALL_FLAGS  \
    (FMC_FLAG_END | FMC_FLAG_OPERR | FMC_FLAG_WPERR | FMC_FLAG_PGMERR | FMC_FLAG_PGSERR | FMC_FLAG_RDDERR)

typedef struct
{
    uint32_t start;
    uint32_t size;
    uint32_t sector_num;
} fmc_sector_desc_t;

// GD32F470ZG 1MB 主闪存扇区表（前 4 个 16KB + 1 个 64KB + 7 个 128KB）
static const fmc_sector_desc_t s_fmc_sectors[] = {
    { 0x08000000UL, 16UL * 1024UL,  CTL_SECTOR_NUMBER_0  },
    { 0x08004000UL, 16UL * 1024UL,  CTL_SECTOR_NUMBER_1  },
    { 0x08008000UL, 16UL * 1024UL,  CTL_SECTOR_NUMBER_2  },
    { 0x0800C000UL, 16UL * 1024UL,  CTL_SECTOR_NUMBER_3  },
    { 0x08010000UL, 64UL * 1024UL,  CTL_SECTOR_NUMBER_4  },
    { 0x08020000UL, 128UL * 1024UL, CTL_SECTOR_NUMBER_5  },
    { 0x08040000UL, 128UL * 1024UL, CTL_SECTOR_NUMBER_6  },
    { 0x08060000UL, 128UL * 1024UL, CTL_SECTOR_NUMBER_7  },
    { 0x08080000UL, 128UL * 1024UL, CTL_SECTOR_NUMBER_8  },
    { 0x080A0000UL, 128UL * 1024UL, CTL_SECTOR_NUMBER_9  },
    { 0x080C0000UL, 128UL * 1024UL, CTL_SECTOR_NUMBER_10 },
    { 0x080E0000UL, 128UL * 1024UL, CTL_SECTOR_NUMBER_11 },
};

static int s_spi_flash_fd = -1;

static bool _fmc_range_valid(uint32_t addr, size_t size)
{
    if (size == 0U || addr < FMC_FLASH_BASE || addr >= FMC_FLASH_END) return false;
    return size <= (size_t)(FMC_FLASH_END - addr);
}

static void _fmc_clear_flags(void)
{
    fmc_flag_clear(FMC_ALL_FLAGS);
}

static int _fmc_erase(uint32_t addr, size_t size)
{
    if (!_fmc_range_valid(addr, size)) return -EINVAL;

    uint32_t end = addr + (uint32_t)size;
    int err = 0;

    fmc_unlock();
    _fmc_clear_flags();

    for (size_t i = 0U; i < (sizeof(s_fmc_sectors) / sizeof(s_fmc_sectors[0])); i++)
    {
        uint32_t sec_start = s_fmc_sectors[i].start;
        uint32_t sec_end = sec_start + s_fmc_sectors[i].size;
        if (sec_end <= addr || sec_start >= end) continue;

        if (fmc_sector_erase(s_fmc_sectors[i].sector_num) != FMC_READY)
        {
            err = -EIO;
            break;
        }
    }

    fmc_lock();
    return err;
}

static int _fmc_program(uint32_t addr, const void *buf, size_t size)
{
    if (!buf || !_fmc_range_valid(addr, size)) return -EINVAL;

    const uint8_t *src = (const uint8_t *)buf;
    size_t offset = 0U;
    int err = 0;

    fmc_unlock();
    _fmc_clear_flags();

    // 若起始非 4 字节对齐，先按字节写到字边界
    while (offset < size && (((addr + (uint32_t)offset) & 3U) != 0U))
    {
        if (fmc_byte_program(addr + (uint32_t)offset, src[offset]) != FMC_READY)
        {
            err = -EIO;
            goto out;
        }
        offset++;
    }

    while ((size - offset) >= sizeof(uint32_t))
    {
        uint32_t word = 0U;
        memcpy(&word, &src[offset], sizeof(word));
        if (fmc_word_program(addr + (uint32_t)offset, word) != FMC_READY)
        {
            err = -EIO;
            goto out;
        }
        offset += sizeof(word);
    }

    while (offset < size)
    {
        if (fmc_byte_program(addr + (uint32_t)offset, src[offset]) != FMC_READY)
        {
            err = -EIO;
            goto out;
        }
        offset++;
    }

out:
    fmc_lock();
    return err;
}

static int _fmc_read(uint32_t addr, void *buf, size_t size)
{
    if (!buf || !_fmc_range_valid(addr, size)) return -EINVAL;
    memcpy(buf, (const void *)(uintptr_t)addr, size);
    return 0;
}

static int _spi_flash_seek(uint32_t addr)
{
    if (s_spi_flash_fd < 0) return -ENODEV;
    ek_off_t pos = ek_vfs_lseek(s_spi_flash_fd, (ek_off_t)addr, SEEK_SET);
    return (pos < 0) ? (int)pos : 0;
}

static int _spi_flash_erase(uint32_t addr, size_t size)
{
    if (s_spi_flash_fd < 0) return -ENODEV;
    if (size == 0U) return -EINVAL;

    bsp_spi_flash_erase_t req = {
        .addr = addr,
        .size = size,
    };
    return ek_vfs_ioctl(s_spi_flash_fd, BSP_SPI_FLASH_IOCTL_ERASE_RANGE, &req);
}

static int _spi_flash_program(uint32_t addr, const void *buf, size_t size)
{
    if (!buf || size == 0U) return -EINVAL;

    int err = _spi_flash_seek(addr);
    if (err < 0) return err;

    ssize_t wr = ek_vfs_write(s_spi_flash_fd, buf, size);
    if (wr < 0) return (int)wr;
    return ((size_t)wr == size) ? 0 : -EIO;
}

static int _spi_flash_read(uint32_t addr, void *buf, size_t size)
{
    if (!buf || size == 0U) return -EINVAL;

    int err = _spi_flash_seek(addr);
    if (err < 0) return err;

    ssize_t rd = ek_vfs_read(s_spi_flash_fd, buf, size);
    if (rd < 0) return (int)rd;
    return ((size_t)rd == size) ? 0 : -EIO;
}

static const ek_boot_flash_ops_t s_fmc_flash_ops = {
    .erase = _fmc_erase,
    .program = _fmc_program,
    .read = _fmc_read,
};

static const ek_boot_flash_ops_t s_spi_flash_ops = {
    .erase = _spi_flash_erase,
    .program = _spi_flash_program,
    .read = _spi_flash_read,
};

void ek_boot_main(void)
{
    EK_LOG_INFO("bootloader starting...");

    s_spi_flash_fd = ek_vfs_open(BSP_SPI_FLASH_VFS_PATH, O_RDWR);
    if (s_spi_flash_fd < 0)
    {
        EK_LOG_WARN("open %s failed (%d), fallback to slot0 only", BSP_SPI_FLASH_VFS_PATH, s_spi_flash_fd);
    }

    const ek_boot_ops_t boot_ops = {
        .slot0 = &s_fmc_flash_ops,
        .slot1 = &s_spi_flash_ops,
    };
    ek_boot_run(&boot_ops);
}
