#include "main.h"

#if EKCFG_SHELL == 1 && EKCFG_BOOT == 1 && EKCFG_VFS == 1

#    include "bsp_spi_flash.h"
#    include "ek/boot/boot.h"
#    include "ek/core/arch.h"
#    include "ek/core/io.h"
#    include "ek/mem/heap.h"
#    include "ek/shell/shell.h"
#    include "ek/vfs/vfs_core.h"

#    if EKCFG_OS == 1
#        include "ek/os/kernel.h"
#        include "ek/os/thread.h"
#    endif

#    define YM_SOH           (0x01U)
#    define YM_STX           (0x02U)
#    define YM_EOT           (0x04U)
#    define YM_ACK           (0x06U)
#    define YM_NAK           (0x15U)
#    define YM_CAN           (0x18U)
#    define YM_CRC_REQ       ('C')
#    define YM_CTRL_C        (0x03U)

#    define YM_PKT_SMALL_SZ  (128U)
#    define YM_PKT_LARGE_SZ  (1024U)
#    define YM_PKT_HDR_SZ    (2U)
#    define YM_PKT_CRC_SZ    (2U)
#    define YM_PKT_BUF_SZ    (YM_PKT_HDR_SZ + YM_PKT_LARGE_SZ + YM_PKT_CRC_SZ)
#    define YM_WRITER_BUF_SZ (256U)
#    define YM_MAX_HANDSHAKE (60U)
#    define YM_MAX_ERRORS    (10U)
#    define YM_FILENAME_CAP  (64U)

typedef struct
{
    ek_boot_meta_t meta;
    ek_boot_writer_t writer;
    size_t meta_got;
    size_t file_size;
    bool writer_active;
} ymodem_rx_ctx_t;

extern const uint8_t _ek_slot1_start[];
extern const uint8_t _ek_slot1_end[];

static int s_ota_flash_fd = -1;
static bool s_slot1_pre_erased = false;
static uint32_t s_pre_erased_addr = 0U;
static size_t s_pre_erased_size = 0U;

static uint16_t _crc16_xmodem(const uint8_t *data, size_t len)
{
    uint16_t crc = 0x0000U;
    for (size_t i = 0U; i < len; i++)
    {
        crc ^= (uint16_t)data[i] << 8U;
        for (uint8_t bit = 0U; bit < 8U; bit++)
        {
            if ((crc & 0x8000U) != 0U)
            {
                crc = (uint16_t)((crc << 1U) ^ 0x1021U);
            }
            else
            {
                crc = (uint16_t)(crc << 1U);
            }
        }
    }
    return crc;
}

static void _delay_ms(uint32_t ms)
{
#    if EKCFG_OS == 1
    ek_os_thread_sleep(EK_OS_MSEC(ms));
#    else
    for (volatile uint32_t i = 0U; i < ms * 10000U; i++)
    {
    }
#    endif
}

static int _uart_write(const uint8_t *buf, size_t len)
{
    ssize_t wr = ek_vfs_write(EK_VFS_STDOUT, buf, len);
    if (wr < 0) return (int)wr;
    return ((size_t)wr == len) ? 0 : -EIO;
}

static int _uart_putc(uint8_t ch)
{
    return _uart_write(&ch, 1U);
}

static int _uart_send_ack_crc(void)
{
    const uint8_t resp[2] = { YM_ACK, YM_CRC_REQ };
    return _uart_write(resp, sizeof(resp));
}

static void _uart_send_cancel(void)
{
    const uint8_t cancel[2] = { YM_CAN, YM_CAN };
    (void)_uart_write(cancel, sizeof(cancel));
}

static int _uart_read_exact(int fd, uint8_t *buf, size_t len, uint32_t byte_timeout_ms)
{
    if (!buf) return -EINVAL;
    if (len == 0U) return 0;

    size_t got = 0U;
#    if EKCFG_OS == 1
    uint64_t last_rx = ek_os_kernel_time();
    uint64_t limit = (uint64_t)EK_OS_MSEC(byte_timeout_ms);
    while (got < len)
    {
        ssize_t rd = ek_vfs_read(fd, buf + got, len - got);
        if (rd > 0)
        {
            got += (size_t)rd;
            last_rx = ek_os_kernel_time();
            continue;
        }
        if (rd < 0 && rd != -EAGAIN) return (int)rd;
        if ((ek_os_kernel_time() - last_rx) >= limit) return -ETIMEDOUT;
        ek_os_thread_sleep(EK_OS_MSEC(1));
    }
#    else
    uint32_t idle = 0U;
    uint32_t limit = byte_timeout_ms * 10000U;
    while (got < len)
    {
        ssize_t rd = ek_vfs_read(fd, buf + got, len - got);
        if (rd > 0)
        {
            got += (size_t)rd;
            idle = 0U;
            continue;
        }
        if (rd < 0 && rd != -EAGAIN) return (int)rd;
        if (idle++ >= limit) return -ETIMEDOUT;
    }
#    endif
    return 0;
}

static int _uart_read_byte(int fd, uint8_t *out, uint32_t timeout_ms)
{
    return _uart_read_exact(fd, out, 1U, timeout_ms);
}

static void _uart_drain(int fd, uint32_t quiet_ms)
{
    uint8_t dummy[32];
#    if EKCFG_OS == 1
    uint64_t last_rx = ek_os_kernel_time();
    uint64_t limit = (uint64_t)EK_OS_MSEC(quiet_ms);
    for (;;)
    {
        ssize_t rd = ek_vfs_read(fd, dummy, sizeof(dummy));
        if (rd > 0)
        {
            last_rx = ek_os_kernel_time();
            continue;
        }
        if (rd < 0 && rd != -EAGAIN) break;
        if ((ek_os_kernel_time() - last_rx) >= limit) break;
        ek_os_thread_sleep(EK_OS_MSEC(1));
    }
#    else
    uint32_t idle = 0U;
    uint32_t limit = quiet_ms * 10000U;
    for (;;)
    {
        ssize_t rd = ek_vfs_read(fd, dummy, sizeof(dummy));
        if (rd > 0)
        {
            idle = 0U;
            continue;
        }
        if (rd < 0 && rd != -EAGAIN) break;
        if (idle++ >= limit) break;
    }
#    endif
}

static void _parse_block0(const uint8_t *payload, size_t len, char *name_out, size_t name_cap, size_t *size_out)
{
    if (name_out && name_cap > 0U) name_out[0] = '\0';
    if (size_out) *size_out = 0U;
    if (!payload || len == 0U) return;

    size_t name_len = 0U;
    while (name_len < len && payload[name_len] != '\0')
    {
        name_len++;
    }
    if (name_out && name_cap > 0U)
    {
        size_t copy_len = (name_len < (name_cap - 1U)) ? name_len : (name_cap - 1U);
        memcpy(name_out, payload, copy_len);
        name_out[copy_len] = '\0';
    }

    if (!size_out || (name_len + 1U) >= len) return;

    size_t pos = name_len + 1U;
    while (pos < len && payload[pos] == ' ')
    {
        pos++;
    }

    size_t val = 0U;
    bool has_digit = false;
    while (pos < len && payload[pos] >= '0' && payload[pos] <= '9')
    {
        has_digit = true;
        val = (val * 10U) + (size_t)(payload[pos] - '0');
        pos++;
    }
    if (has_digit) *size_out = val;
}

static int _ota_flash_seek(uint32_t addr)
{
    if (s_ota_flash_fd < 0) return -ENODEV;
    ek_off_t pos = ek_vfs_lseek(s_ota_flash_fd, (ek_off_t)addr, SEEK_SET);
    return (pos < 0) ? (int)pos : 0;
}

static int _ota_flash_erase(uint32_t addr, size_t size)
{
    if (s_ota_flash_fd < 0) return -ENODEV;
    if (size == 0U) return -EINVAL;

    if (s_slot1_pre_erased && addr == s_pre_erased_addr && size == s_pre_erased_size)
    {
        s_slot1_pre_erased = false;
        return 0;
    }

    bsp_spi_flash_erase_t req = {
        .addr = addr,
        .size = size,
    };
    return ek_vfs_ioctl(s_ota_flash_fd, BSP_SPI_FLASH_IOCTL_ERASE_RANGE, &req);
}

static int _ota_flash_program(uint32_t addr, const void *buf, size_t size)
{
    if (!buf || size == 0U) return -EINVAL;

    int err = _ota_flash_seek(addr);
    if (err < 0) return err;

    ssize_t wr = ek_vfs_write(s_ota_flash_fd, buf, size);
    if (wr < 0) return (int)wr;
    return ((size_t)wr == size) ? 0 : -EIO;
}

static int _ota_flash_read(uint32_t addr, void *buf, size_t size)
{
    if (!buf || size == 0U) return -EINVAL;

    int err = _ota_flash_seek(addr);
    if (err < 0) return err;

    ssize_t rd = ek_vfs_read(s_ota_flash_fd, buf, size);
    if (rd < 0) return (int)rd;
    return ((size_t)rd == size) ? 0 : -EIO;
}

static const ek_boot_flash_ops_t s_ota_flash_ops = {
    .erase = _ota_flash_erase,
    .program = _ota_flash_program,
    .read = _ota_flash_read,
};

static int _ymodem_read_packet(int uart_fd, uint8_t start_ch, uint8_t *pkt_buf, uint8_t *seq_out, size_t *len_out)
{
    size_t payload_len = (start_ch == YM_STX) ? YM_PKT_LARGE_SZ : YM_PKT_SMALL_SZ;
    size_t frame_len = YM_PKT_HDR_SZ + payload_len + YM_PKT_CRC_SZ;

    int err = _uart_read_exact(uart_fd, pkt_buf, frame_len, 1000U);
    if (err < 0) return err;

    if ((pkt_buf[0] ^ pkt_buf[1]) != 0xFFU) return -EBADMSG;

    uint16_t rx_crc =
        ((uint16_t)pkt_buf[YM_PKT_HDR_SZ + payload_len] << 8U) | (uint16_t)pkt_buf[YM_PKT_HDR_SZ + payload_len + 1U];
    if (_crc16_xmodem(&pkt_buf[YM_PKT_HDR_SZ], payload_len) != rx_crc) return -EBADMSG;

    *seq_out = pkt_buf[0];
    *len_out = payload_len;
    return 0;
}

static int _ymodem_confirm_cancel(int uart_fd)
{
    uint8_t next = 0U;
    if (_uart_read_byte(uart_fd, &next, 200U) == 0 && next == YM_CAN) return -ECANCELED;
    return -EAGAIN;
}

static int _ymodem_wait_block0(int uart_fd, uint8_t *pkt_buf, char *name_out, size_t name_cap, size_t *size_out)
{
    for (uint32_t attempt = 0U; attempt < YM_MAX_HANDSHAKE; attempt++)
    {
        int err = _uart_putc(YM_CRC_REQ);
        if (err < 0) return err;

        uint8_t ch = 0U;
        err = _uart_read_byte(uart_fd, &ch, 1000U);
        if (err == -ETIMEDOUT) continue;
        if (err < 0) return err;

        if (ch == YM_CTRL_C) return -ECANCELED;
        if (ch == YM_CAN)
        {
            if (_ymodem_confirm_cancel(uart_fd) == -ECANCELED) return -ECANCELED;
            _uart_drain(uart_fd, 50U);
            continue;
        }

        if (ch != YM_SOH && ch != YM_STX)
        {
            _uart_drain(uart_fd, 50U);
            continue;
        }

        uint8_t seq = 0U;
        size_t payload_len = 0U;
        if (_ymodem_read_packet(uart_fd, ch, pkt_buf, &seq, &payload_len) < 0 || seq != 0U)
        {
            _uart_drain(uart_fd, 50U);
            continue;
        }

        const uint8_t *payload = &pkt_buf[YM_PKT_HDR_SZ];
        if (payload[0] == '\0')
        {
            (void)_uart_putc(YM_ACK);
            return -ENODATA;
        }

        _parse_block0(payload, payload_len, name_out, name_cap, size_out);
        (void)_uart_send_ack_crc();
        return 0;
    }

    return -ETIMEDOUT;
}

static int _ymodem_feed_payload(
    ymodem_rx_ctx_t *ctx, const ek_boot_ops_t *ops, uint8_t *writer_buf, const uint8_t *payload, size_t len)
{
    const uint8_t *ptr = payload;
    size_t left = len;

    // OTA 包以 32 字节元数据开头，攒齐后立即校验并擦除 SLOT1
    if (ctx->meta_got < sizeof(ctx->meta))
    {
        size_t need = sizeof(ctx->meta) - ctx->meta_got;
        size_t copy_len = (left < need) ? left : need;
        memcpy(((uint8_t *)&ctx->meta) + ctx->meta_got, ptr, copy_len);
        ctx->meta_got += copy_len;
        ptr += copy_len;
        left -= copy_len;

        if (ctx->meta_got == sizeof(ctx->meta))
        {
            if (ctx->file_size > 0U && ctx->file_size < (sizeof(ctx->meta) + ctx->meta.image_size))
            {
                return -EINVAL;
            }
            int err = ek_boot_writer_init(&ctx->writer, ops, writer_buf, YM_WRITER_BUF_SZ, &ctx->meta);
            if (err < 0) return err;
            ctx->writer_active = true;
        }
    }

    if (ctx->writer_active && left > 0U)
    {
        size_t remain = ctx->meta.image_size - ctx->writer.written;
        size_t chunk = (left < remain) ? left : remain;
        if (chunk > 0U)
        {
            return ek_boot_writer_write(&ctx->writer, ptr, chunk);
        }
    }

    return 0;
}

static int _ymodem_finish_eot(int uart_fd, uint8_t *pkt_buf)
{
    (void)_uart_send_ack_crc();

    for (uint32_t attempt = 0U; attempt < 3U; attempt++)
    {
        uint8_t ch = 0U;
        int err = _uart_read_byte(uart_fd, &ch, 1000U);
        if (err == -ETIMEDOUT)
        {
            (void)_uart_putc(YM_CRC_REQ);
            continue;
        }
        if (err == 0 && (ch == YM_SOH || ch == YM_STX))
        {
            uint8_t seq = 0U;
            size_t payload_len = 0U;
            if (_ymodem_read_packet(uart_fd, ch, pkt_buf, &seq, &payload_len) == 0 && seq == 0U &&
                pkt_buf[YM_PKT_HDR_SZ] == '\0')
            {
                (void)_uart_putc(YM_ACK);
            }
        }
        break;
    }
    return 0;
}

static int
_ymodem_recv_to_slot1(int uart_fd, const ek_boot_ops_t *ops, char *name_out, size_t name_cap, ek_boot_meta_t *meta_out)
{
    uint8_t *pkt_buf = ek_malloc(YM_PKT_BUF_SZ);
    uint8_t *writer_buf = ek_malloc(YM_WRITER_BUF_SZ);
    if (!pkt_buf || !writer_buf)
    {
        ek_free_safely(pkt_buf);
        ek_free_safely(writer_buf);
        return -ENOMEM;
    }

    ymodem_rx_ctx_t ctx;
    memset(&ctx, 0, sizeof(ctx));

    int err = _ymodem_wait_block0(uart_fd, pkt_buf, name_out, name_cap, &ctx.file_size);
    if (err < 0) goto cleanup;

    uint8_t expected_seq = 1U;
    uint8_t eot_count = 0U;
    uint8_t err_count = 0U;
    bool got_first_data = false;
    bool eot_done = false;

    while (err_count < YM_MAX_ERRORS)
    {
        uint8_t ch = 0U;
        uint32_t rx_timeout = got_first_data ? 3000U : 1000U;
        err = _uart_read_byte(uart_fd, &ch, rx_timeout);
        if (err == -ETIMEDOUT)
        {
            _uart_drain(uart_fd, 50U);
            // 首包数据尚未到达前按 YMODEM 规范重发 'C'（而非 NAK），避免桥接芯片缓冲导致发送端卡死在等 'C'
            (void)_uart_putc(got_first_data ? YM_NAK : YM_CRC_REQ);
            err_count++;
            continue;
        }
        if (err < 0) goto cleanup;

        if (ch == YM_CTRL_C)
        {
            _uart_send_cancel();
            err = -ECANCELED;
            goto cleanup;
        }

        if (ch == YM_CAN)
        {
            if (_ymodem_confirm_cancel(uart_fd) == -ECANCELED)
            {
                err = -ECANCELED;
                goto cleanup;
            }
            _uart_drain(uart_fd, 50U);
            err_count++;
            continue;
        }

        if (ch == YM_EOT)
        {
            if (eot_count == 0U)
            {
                eot_count = 1U;
                (void)_uart_putc(YM_NAK);
                continue;
            }
            (void)_ymodem_finish_eot(uart_fd, pkt_buf);
            eot_done = true;
            break;
        }

        if (ch != YM_SOH && ch != YM_STX)
        {
            _uart_drain(uart_fd, 50U);
            (void)_uart_putc(YM_NAK);
            err_count++;
            continue;
        }

        eot_count = 0U;
        uint8_t seq = 0U;
        size_t payload_len = 0U;
        if (_ymodem_read_packet(uart_fd, ch, pkt_buf, &seq, &payload_len) < 0)
        {
            _uart_drain(uart_fd, 50U);
            (void)_uart_putc(YM_NAK);
            err_count++;
            continue;
        }

        if (seq == (uint8_t)(expected_seq - 1U))
        {
            (void)_uart_putc(YM_ACK);
            err_count = 0U;
            continue;
        }

        if (seq != expected_seq)
        {
            _uart_send_cancel();
            err = -EPROTO;
            goto cleanup;
        }

        err = _ymodem_feed_payload(&ctx, ops, writer_buf, &pkt_buf[YM_PKT_HDR_SZ], payload_len);
        if (err < 0)
        {
            _uart_send_cancel();
            goto cleanup;
        }

        (void)_uart_putc(YM_ACK);
        got_first_data = true;
        expected_seq++;
        err_count = 0U;
    }

    if (!eot_done)
    {
        _uart_send_cancel();
        err = -EIO;
        goto cleanup;
    }

    if (!ctx.writer_active)
    {
        err = -ENODATA;
        goto cleanup;
    }

    // 留出时间让发送端（如 tio）退出 YMODEM 状态并切回普通终端输出
    _delay_ms(50U);

    err = ek_boot_writer_finish(&ctx.writer);
    if (err == 0 && meta_out) *meta_out = ctx.meta;

cleanup:
    ek_free_safely(pkt_buf);
    ek_free_safely(writer_buf);
    return err;
}

static int _cmd_bootloader(int argc, char *argv[], void *sh)
{
    __EK_UNUSED(sh);

    bool do_reboot = false;
    if (argc == 2 && strcmp(argv[1], "reboot") == 0)
    {
        do_reboot = true;
    }
    else if (argc != 1)
    {
        ek_printf("usage: bootloader [reboot]" CRLF);
        return -EINVAL;
    }

    int uart_fd = ek_vfs_open("/dev/uart0", O_RDONLY | O_NONBLOCK);
    if (uart_fd < 0)
    {
        ek_printf("bootloader: open /dev/uart0 failed (%d)" CRLF, uart_fd);
        return uart_fd;
    }

    s_ota_flash_fd = ek_vfs_open(BSP_SPI_FLASH_VFS_PATH, O_RDWR);
    if (s_ota_flash_fd < 0)
    {
        int err = s_ota_flash_fd;
        s_ota_flash_fd = -1;
        ek_vfs_close(uart_fd);
        ek_printf("bootloader: open %s failed (%d)" CRLF, BSP_SPI_FLASH_VFS_PATH, err);
        return err;
    }

    // 在 YMODEM 握手前先完成整区擦除，避免收到 Block 1 后擦 Flash 超时引发发送端重传错位
    uint32_t slot1_addr = (uint32_t)(uintptr_t)_ek_slot1_start;
    size_t slot1_size = (size_t)((uintptr_t)_ek_slot1_end - (uintptr_t)_ek_slot1_start);
    s_slot1_pre_erased = false;
    ek_printf("bootloader: erasing slot1..." CRLF);
    int erase_err = _ota_flash_erase(slot1_addr, slot1_size);
    if (erase_err < 0)
    {
        ek_vfs_close(s_ota_flash_fd);
        s_ota_flash_fd = -1;
        ek_vfs_close(uart_fd);
        ek_printf("bootloader: erase slot1 failed (%d)" CRLF, erase_err);
        return erase_err;
    }
    s_pre_erased_addr = slot1_addr;
    s_pre_erased_size = slot1_size;
    s_slot1_pre_erased = true;

    ek_printf("Press Ctrl-T y in tio and send build/main_ota.bin (Ctrl-C to cancel)" CRLF);
    _uart_drain(uart_fd, 50U);

    const ek_boot_ops_t ops = {
        .slot1 = &s_ota_flash_ops,
    };
    char filename[YM_FILENAME_CAP] = { 0 };
    ek_boot_meta_t meta = { 0 };

    int err = _ymodem_recv_to_slot1(uart_fd, &ops, filename, sizeof(filename), &meta);
    s_slot1_pre_erased = false;

    ek_vfs_close(s_ota_flash_fd);
    s_ota_flash_fd = -1;
    ek_vfs_close(uart_fd);

    if (err == 0)
    {
        ek_printf("bootloader: ok file=%s ver=%lu size=%lu crc=0x%08lX" CRLF,
                  filename[0] ? filename : "-",
                  (unsigned long)meta.version,
                  (unsigned long)meta.image_size,
                  (unsigned long)meta.image_crc);
        if (do_reboot)
        {
            ek_printf("bootloader: rebooting..." CRLF);
            _delay_ms(50U);
            ek_arch_reboot();
        }
        return 0;
    }

    // 失败退出时同样留出时间，防止终端退出 YMODEM 模式时吞掉报错首字符
    _delay_ms(100U);
    if (err == -ECANCELED)
    {
        ek_printf("bootloader: canceled" CRLF);
    }
    else
    {
        ek_printf("bootloader: failed (%d)" CRLF, err);
    }
    return err;
}

EK_DEFINE_SHELL_CMD_SYNC(bootloader, _cmd_bootloader);

#endif /* EKCFG_SHELL == 1 && EKCFG_BOOT == 1 && EKCFG_VFS == 1 */
