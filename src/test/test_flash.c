/**
 * @file test_flash.c
 * @brief SPI NOR Flash Shell 交互测试命令（flash info / read / write / erase）
 */

#include "test.h"

#if EKCFG_DEV == 1 && EKCFG_VFS == 1 && EKCFG_SHELL == 1 && !defined(EK_RUN_THREAD_METRIC) && \
    !defined(EK_RUN_LATENCY_MEASURE) && !defined(EK_RUN_STACKOVERFLOW_TEST)

#    include "bsp_spi_flash.h"
#    include "ek/core/io.h"
#    include "ek/shell/shell.h"
#    include "ek/vfs/vfs_core.h"

#    define FLASH_READ_DEFAULT_LEN (64U)
#    define FLASH_READ_CHUNK_SIZE  (64U)
#    define FLASH_DUMP_LINE_BYTES  (16U)

static void _flash_usage(void)
{
    ek_printf("usage:" CRLF);
    ek_printf("  flash info" CRLF);
    ek_printf("  flash read  <addr> [len]" CRLF);
    ek_printf("  flash write <addr> <arg...>" CRLF);
    ek_printf("  flash erase <addr> <size>" CRLF);
}

static int _parse_u32(const char *str, uint32_t *out)
{
    if (!str || str[0] == '\0' || !out) return -EINVAL;

    uint32_t base = 10U;
    const char *p = str;
    if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X'))
    {
        base = 16U;
        p += 2;
    }
    if (*p == '\0') return -EINVAL;

    uint32_t val = 0U;
    while (*p != '\0')
    {
        uint32_t digit = 0U;
        char c = *p++;
        if (c >= '0' && c <= '9') digit = (uint32_t)(c - '0');
        else if (base == 16U && c >= 'a' && c <= 'f') digit = (uint32_t)(c - 'a' + 10);
        else if (base == 16U && c >= 'A' && c <= 'F') digit = (uint32_t)(c - 'A' + 10);
        else return -EINVAL;

        if (val > (UINT32_MAX - digit) / base) return -ERANGE;
        val = val * base + digit;
    }

    *out = val;
    return 0;
}

static void _dump_hex_lines(uint32_t base_addr, const uint8_t *buf, size_t len)
{
    for (size_t off = 0U; off < len; off += FLASH_DUMP_LINE_BYTES)
    {
        size_t line_len = EK_MIN((size_t)FLASH_DUMP_LINE_BYTES, len - off);
        ek_printf("0x%06lX: ", (unsigned long)(base_addr + (uint32_t)off));

        for (size_t i = 0U; i < FLASH_DUMP_LINE_BYTES; i++)
        {
            if (i < line_len) ek_printf("%02X ", buf[off + i]);
            else ek_printf("   ");
        }

        ek_printf("|");
        for (size_t i = 0U; i < line_len; i++)
        {
            uint8_t ch = buf[off + i];
            ek_printf("%c", (ch >= 0x20U && ch <= 0x7EU) ? (char)ch : '.');
        }
        ek_printf("|" CRLF);
    }
}

static int _flash_do_info(int fd)
{
    bsp_spi_flash_info_t info = { 0 };
    int err = ek_vfs_ioctl(fd, BSP_SPI_FLASH_IOCTL_GET_INFO, &info);
    if (err < 0)
    {
        ek_printf("flash: get info failed (%d)" CRLF, err);
        return err;
    }

    ek_printf("jedec_id    : 0x%06lX" CRLF, (unsigned long)info.jedec_id);
    ek_printf(
        "capacity    : %lu bytes (%lu KB)" CRLF, (unsigned long)info.capacity, (unsigned long)(info.capacity / 1024U));
    ek_printf("sector_size : %lu bytes" CRLF, (unsigned long)info.sector_size);
    ek_printf("page_size   : %lu bytes" CRLF, (unsigned long)info.page_size);
    return 0;
}

static int _flash_do_read(int fd, int argc, char *argv[])
{
    if (argc < 3 || argc > 4)
    {
        ek_printf("usage: flash read <addr> [len]" CRLF);
        return -EINVAL;
    }

    uint32_t addr = 0U;
    uint32_t len = FLASH_READ_DEFAULT_LEN;
    if (_parse_u32(argv[2], &addr) < 0)
    {
        ek_printf("flash: invalid addr '%s'" CRLF, argv[2]);
        return -EINVAL;
    }
    if (argc == 4 && (_parse_u32(argv[3], &len) < 0 || len == 0U))
    {
        ek_printf("flash: invalid len '%s'" CRLF, argv[3]);
        return -EINVAL;
    }

    ek_off_t pos = ek_vfs_lseek(fd, (ek_off_t)addr, SEEK_SET);
    if (pos < 0)
    {
        ek_printf("flash: lseek 0x%06lX failed (%ld)" CRLF, (unsigned long)addr, (long)pos);
        return (int)pos;
    }

    uint8_t buf[FLASH_READ_CHUNK_SIZE];
    uint32_t cur = addr;
    uint32_t remain = len;

    while (remain > 0U)
    {
        size_t chunk = EK_MIN((size_t)remain, sizeof(buf));
        ssize_t n = ek_vfs_read(fd, buf, chunk);
        if (n < 0)
        {
            ek_printf("flash: read at 0x%06lX failed (%ld)" CRLF, (unsigned long)cur, (long)n);
            return (int)n;
        }
        if (n == 0) break;

        _dump_hex_lines(cur, buf, (size_t)n);
        cur += (uint32_t)n;
        remain -= (uint32_t)n;
    }

    return 0;
}

static int _flash_do_write(int fd, int argc, char *argv[])
{
    if (argc < 4)
    {
        ek_printf("usage: flash write <addr> <arg...>" CRLF);
        return -EINVAL;
    }

    uint32_t addr = 0U;
    if (_parse_u32(argv[2], &addr) < 0)
    {
        ek_printf("flash: invalid addr '%s'" CRLF, argv[2]);
        return -EINVAL;
    }

    ek_off_t pos = ek_vfs_lseek(fd, (ek_off_t)addr, SEEK_SET);
    if (pos < 0)
    {
        ek_printf("flash: lseek 0x%06lX failed (%ld)" CRLF, (unsigned long)addr, (long)pos);
        return (int)pos;
    }

    size_t total = 0U;
    for (int i = 3; i < argc; i++)
    {
        if (i > 3)
        {
            const char sp = ' ';
            ssize_t n = ek_vfs_write(fd, &sp, 1U);
            if (n != 1)
            {
                ek_printf("flash: write failed (%ld)" CRLF, (long)n);
                return (n < 0) ? (int)n : -EIO;
            }
            total++;
        }

        size_t slen = strlen(argv[i]);
        if (slen == 0U) continue;

        ssize_t n = ek_vfs_write(fd, argv[i], slen);
        if (n < 0 || (size_t)n != slen)
        {
            ek_printf("flash: write failed (%ld)" CRLF, (long)n);
            return (n < 0) ? (int)n : -EIO;
        }
        total += (size_t)n;
    }

    ek_printf("flash: wrote %lu bytes at 0x%06lX" CRLF, (unsigned long)total, (unsigned long)addr);
    return 0;
}

static int _flash_do_erase(int fd, int argc, char *argv[])
{
    if (argc != 4)
    {
        ek_printf("usage: flash erase <addr> <size>" CRLF);
        return -EINVAL;
    }

    uint32_t addr = 0U;
    uint32_t size = 0U;
    if (_parse_u32(argv[2], &addr) < 0)
    {
        ek_printf("flash: invalid addr '%s'" CRLF, argv[2]);
        return -EINVAL;
    }
    if (_parse_u32(argv[3], &size) < 0 || size == 0U)
    {
        ek_printf("flash: invalid size '%s'" CRLF, argv[3]);
        return -EINVAL;
    }

    const bsp_spi_flash_erase_t req = {
        .addr = addr,
        .size = size,
    };

    int err = ek_vfs_ioctl(fd, BSP_SPI_FLASH_IOCTL_ERASE_RANGE, (void *)&req);
    if (err < 0)
    {
        ek_printf("flash: erase 0x%06lX (+%lu) failed (%d)" CRLF, (unsigned long)addr, (unsigned long)size, err);
        return err;
    }

    ek_printf("flash: erased 0x%06lX (+%lu bytes, 4KB-aligned)" CRLF, (unsigned long)addr, (unsigned long)size);
    return 0;
}

static int _cmd_flash(int argc, char *argv[], void *sh)
{
    __EK_UNUSED(sh);

    if (argc < 2 || strcmp(argv[1], "help") == 0)
    {
        _flash_usage();
        return (argc < 2) ? -EINVAL : 0;
    }

    int fd = ek_vfs_open(BSP_SPI_FLASH_VFS_PATH, O_RDWR);
    if (fd < 0)
    {
        ek_printf("flash: open %s failed (%d)" CRLF, BSP_SPI_FLASH_VFS_PATH, fd);
        return fd;
    }

    int err = 0;
    if (strcmp(argv[1], "info") == 0)
    {
        err = _flash_do_info(fd);
    }
    else if (strcmp(argv[1], "read") == 0)
    {
        err = _flash_do_read(fd, argc, argv);
    }
    else if (strcmp(argv[1], "write") == 0)
    {
        err = _flash_do_write(fd, argc, argv);
    }
    else if (strcmp(argv[1], "erase") == 0)
    {
        err = _flash_do_erase(fd, argc, argv);
    }
    else
    {
        ek_printf("flash: unknown subcommand '%s'" CRLF, argv[1]);
        _flash_usage();
        err = -EINVAL;
    }

    ek_vfs_close(fd);
    return err;
}

EK_DEFINE_SHELL_CMD(flash, _cmd_flash);

#endif
