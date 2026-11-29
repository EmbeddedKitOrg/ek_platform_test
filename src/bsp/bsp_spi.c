#include "bsp_spi.h"
#include "ek/core/export.h"

#define SPI_WAIT_TIMEOUT (100000U)

typedef struct
{
    uint32_t port;
    uint32_t pin;
} bsp_spi_cs_pin_t;

typedef struct
{
    uint32_t periph;
    const bsp_spi_cs_pin_t *cs_pins;
    size_t cs_count;
} bsp_spi_priv_t;

static const bsp_spi_cs_pin_t s_spi4_cs_pins[] = {
    [BSP_SPI4_CS_FLASH] = { .port = BSP_SPI4_CS0_PORT, .pin = BSP_SPI4_CS0_PIN },
};

static bsp_spi_priv_t s_spi4_priv = {
    .periph = BSP_SPI4,
    .cs_pins = s_spi4_cs_pins,
    .cs_count = sizeof(s_spi4_cs_pins) / sizeof(s_spi4_cs_pins[0]),
};

static void _spi4_hw_config(void)
{
    spi_parameter_struct spi_init_struct;

    spi_i2s_deinit(BSP_SPI4);
    spi_struct_para_init(&spi_init_struct);

    // APB2 = 120 MHz，8 分频为 15 MHz，Mode 0（CPOL=0, CPHA=0）兼容全系 25Q Flash
    spi_init_struct.trans_mode = SPI_TRANSMODE_FULLDUPLEX;
    spi_init_struct.device_mode = SPI_MASTER;
    spi_init_struct.frame_size = SPI_FRAMESIZE_8BIT;
    spi_init_struct.clock_polarity_phase = SPI_CK_PL_LOW_PH_1EDGE;
    spi_init_struct.nss = SPI_NSS_SOFT;
    spi_init_struct.prescale = SPI_PSC_8;
    spi_init_struct.endian = SPI_ENDIAN_MSB;

    spi_init(BSP_SPI4, &spi_init_struct);
    spi_enable(BSP_SPI4);
}

void bsp_spi4_init(void)
{
    rcu_periph_clock_enable(BSP_SPI4_GPIO_RCU);
    rcu_periph_clock_enable(BSP_SPI4_RCU);

    // SCK / MISO / MOSI 复用为 AF5
    gpio_af_set(BSP_SPI4_GPIO_PORT, BSP_SPI4_GPIO_AF, BSP_SPI4_SCK_PIN | BSP_SPI4_MISO_PIN | BSP_SPI4_MOSI_PIN);
    gpio_mode_set(
        BSP_SPI4_GPIO_PORT, GPIO_MODE_AF, GPIO_PUPD_NONE, BSP_SPI4_SCK_PIN | BSP_SPI4_MISO_PIN | BSP_SPI4_MOSI_PIN);
    gpio_output_options_set(BSP_SPI4_GPIO_PORT,
                            GPIO_OTYPE_PP,
                            GPIO_OSPEED_50MHZ,
                            BSP_SPI4_SCK_PIN | BSP_SPI4_MISO_PIN | BSP_SPI4_MOSI_PIN);

    // 软件片选默认拉高释放从机
    gpio_bit_set(BSP_SPI4_CS0_PORT, BSP_SPI4_CS0_PIN);
    gpio_mode_set(BSP_SPI4_CS0_PORT, GPIO_MODE_OUTPUT, GPIO_PUPD_PULLUP, BSP_SPI4_CS0_PIN);
    gpio_output_options_set(BSP_SPI4_CS0_PORT, GPIO_OTYPE_PP, GPIO_OSPEED_50MHZ, BSP_SPI4_CS0_PIN);

    _spi4_hw_config();
}

EK_EXPORT_BOARD(bsp_spi4_init, EXPORT_ORDER_BOARD_SPI);

#if EKCFG_VFS == 1

static int _spi_txrx_byte(uint32_t periph, uint8_t tx_byte, uint8_t *rx_byte)
{
    uint32_t timeout = SPI_WAIT_TIMEOUT;
    while (RESET == spi_i2s_flag_get(periph, SPI_FLAG_TBE))
    {
        if (--timeout == 0U) return -ETIMEDOUT;
    }

    spi_i2s_data_transmit(periph, tx_byte);

    timeout = SPI_WAIT_TIMEOUT;
    while (RESET == spi_i2s_flag_get(periph, SPI_FLAG_RBNE))
    {
        if (--timeout == 0U) return -ETIMEDOUT;
    }

    uint8_t val = (uint8_t)spi_i2s_data_receive(periph);
    if (rx_byte) *rx_byte = val;
    return 0;
}

static int _spi_wait_idle(uint32_t periph)
{
    uint32_t timeout = SPI_WAIT_TIMEOUT;
    while (SET == spi_i2s_flag_get(periph, SPI_FLAG_TRANS))
    {
        if (--timeout == 0U) return -ETIMEDOUT;
    }
    return 0;
}

static int _spi_bus_xfer(ek_vfs_bus_t *bus, uint16_t addr, const char *tx, size_t tx_len, uint8_t *rx, size_t rx_len)
{
    if (!bus || !bus->priv) return -EINVAL;
    if (tx_len == 0U && rx_len == 0U) return -EINVAL;
    if ((tx_len > 0U && !tx) || (rx_len > 0U && !rx)) return -EINVAL;

    bsp_spi_priv_t *priv = (bsp_spi_priv_t *)bus->priv;
    if (addr >= priv->cs_count) return -ENODEV;

    const bsp_spi_cs_pin_t *cs = &priv->cs_pins[addr];
    int err = 0;

    // 清除残留 RX 数据，避免上次异常留下脏字节
    if (SET == spi_i2s_flag_get(priv->periph, SPI_FLAG_RBNE))
    {
        (void)spi_i2s_data_receive(priv->periph);
    }

    gpio_bit_reset(cs->port, cs->pin);

    for (size_t i = 0U; i < tx_len; i++)
    {
        err = _spi_txrx_byte(priv->periph, (uint8_t)tx[i], NULL);
        if (err < 0) goto out;
    }

    for (size_t i = 0U; i < rx_len; i++)
    {
        err = _spi_txrx_byte(priv->periph, 0xFFU, &rx[i]);
        if (err < 0) goto out;
    }

    err = _spi_wait_idle(priv->periph);

out:
    gpio_bit_set(cs->port, cs->pin);
    return err;
}

static int _spi_bus_reset(ek_vfs_bus_t *bus)
{
    if (!bus || !bus->priv) return -EINVAL;

    bsp_spi_priv_t *priv = (bsp_spi_priv_t *)bus->priv;
    for (size_t i = 0U; i < priv->cs_count; i++)
    {
        gpio_bit_set(priv->cs_pins[i].port, priv->cs_pins[i].pin);
    }

    _spi4_hw_config();
    return 0;
}

static const ek_vfs_bus_ops_t s_spi4_bus_ops = {
    .xfer = _spi_bus_xfer,
    .probe = NULL,
    .reset = _spi_bus_reset,
};

EK_DEFINE_VFS_BUS(s_spi4_bus, BSP_SPI4_BUS_NAME, &s_spi4_bus_ops, &s_spi4_priv);

ek_vfs_bus_t *bsp_spi4_get_bus(void)
{
    return &s_spi4_bus;
}

#endif /* EKCFG_VFS == 1 */
