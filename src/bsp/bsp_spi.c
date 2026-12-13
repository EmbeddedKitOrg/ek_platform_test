#include "bsp_spi.h"
#include "ek/core/export.h"

#if EKCFG_DEV == 1
#    include "ek/dev/spi_bus.h"
#endif

#define SPI_WAIT_TIMEOUT      (100000U)
#define SPI4_APB2_FALLBACK_HZ EK_FREQ_M(120)

typedef struct
{
    uint32_t port;
    uint32_t pin;
    bool cs_high;
} bsp_spi_cs_pin_t;

typedef struct
{
    uint32_t periph;
    const bsp_spi_cs_pin_t *cs_pins;
    size_t cs_count;
    bool cs_high;
} bsp_spi_priv_t;

static const bsp_spi_cs_pin_t s_spi4_cs_pins[] = {
    [BSP_SPI4_CS_FLASH] = { .port = BSP_SPI4_CS0_PORT, .pin = BSP_SPI4_CS0_PIN },
};

static bsp_spi_priv_t s_spi4_priv = {
    .periph = BSP_SPI4,
    .cs_pins = s_spi4_cs_pins,
    .cs_count = EK_ARRAY_LEN(s_spi4_cs_pins),
    .cs_high = false,
};

static uint32_t _spi4_calc_prescale(uint32_t max_hz)
{
    if (max_hz == 0U) return SPI_PSC_8;

    uint32_t apb2_hz = rcu_clock_freq_get(CK_APB2);
    if (apb2_hz == 0U) apb2_hz = SPI4_APB2_FALLBACK_HZ;

    static const struct
    {
        uint32_t div;
        uint32_t psc;
    } s_psc_table[] = {
        { 2U,   SPI_PSC_2   },
        { 4U,   SPI_PSC_4   },
        { 8U,   SPI_PSC_8   },
        { 16U,  SPI_PSC_16  },
        { 32U,  SPI_PSC_32  },
        { 64U,  SPI_PSC_64  },
        { 128U, SPI_PSC_128 },
        { 256U, SPI_PSC_256 },
    };

    for (size_t i = 0U; i < EK_ARRAY_LEN(s_psc_table); i++)
    {
        if ((apb2_hz / s_psc_table[i].div) <= max_hz)
        {
            return s_psc_table[i].psc;
        }
    }

    return SPI_PSC_256;
}

static void _spi4_hw_config_default(void)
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
    gpio_output_options_set(
        BSP_SPI4_GPIO_PORT, GPIO_OTYPE_PP, GPIO_OSPEED_50MHZ, BSP_SPI4_SCK_PIN | BSP_SPI4_MISO_PIN | BSP_SPI4_MOSI_PIN);

    // 软件片选默认拉高释放从机
    gpio_bit_set(BSP_SPI4_CS0_PORT, BSP_SPI4_CS0_PIN);
    gpio_mode_set(BSP_SPI4_CS0_PORT, GPIO_MODE_OUTPUT, GPIO_PUPD_PULLUP, BSP_SPI4_CS0_PIN);
    gpio_output_options_set(BSP_SPI4_CS0_PORT, GPIO_OTYPE_PP, GPIO_OSPEED_50MHZ, BSP_SPI4_CS0_PIN);

    _spi4_hw_config_default();
}

EK_EXPORT_BOARD(bsp_spi4_init, EXPORT_ORDER_BOARD_SPI);

#if EKCFG_DEV == 1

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

static int _spi4_configure(ek_spi_bus_t *bus, const ek_spi_cfg_t *cfg)
{
    bsp_spi_priv_t *priv = (bsp_spi_priv_t *)bus->priv;
    uint8_t bits = (cfg->bits_per_word == 0U) ? 8U : cfg->bits_per_word;
    if (bits != 8U) return -ENOTSUP;

    int err = _spi_wait_idle(priv->periph);
    if (err < 0) return err;

    uint32_t cpol_cpha = SPI_CK_PL_LOW_PH_1EDGE;
    switch (cfg->mode & (EK_SPI_CPOL | EK_SPI_CPHA))
    {
        case EK_SPI_MODE_0:
            cpol_cpha = SPI_CK_PL_LOW_PH_1EDGE;
            break;
        case EK_SPI_MODE_1:
            cpol_cpha = SPI_CK_PL_LOW_PH_2EDGE;
            break;
        case EK_SPI_MODE_2:
            cpol_cpha = SPI_CK_PL_HIGH_PH_1EDGE;
            break;
        case EK_SPI_MODE_3:
            cpol_cpha = SPI_CK_PL_HIGH_PH_2EDGE;
            break;
        default:
            return -EINVAL;
    }

    spi_parameter_struct spi_init_struct;
    spi_disable(priv->periph);
    spi_i2s_deinit(priv->periph);
    spi_struct_para_init(&spi_init_struct);

    spi_init_struct.trans_mode = SPI_TRANSMODE_FULLDUPLEX;
    spi_init_struct.device_mode = SPI_MASTER;
    spi_init_struct.frame_size = SPI_FRAMESIZE_8BIT;
    spi_init_struct.clock_polarity_phase = cpol_cpha;
    spi_init_struct.nss = SPI_NSS_SOFT;
    spi_init_struct.prescale = _spi4_calc_prescale(cfg->max_hz);
    spi_init_struct.endian = (cfg->mode & EK_SPI_LSB_FIRST) ? SPI_ENDIAN_LSB : SPI_ENDIAN_MSB;

    spi_init(priv->periph, &spi_init_struct);
    spi_enable(priv->periph);

    priv->cs_high = (cfg->mode & EK_SPI_CS_HIGH) != 0U;
    return 0;
}

static void _spi4_cs_set(ek_spi_bus_t *bus, uint16_t cs_id, bool active)
{
    bsp_spi_priv_t *priv = (bsp_spi_priv_t *)bus->priv;
    if (cs_id >= priv->cs_count) return;

    const bsp_spi_cs_pin_t *cs = &priv->cs_pins[cs_id];
    bool level = priv->cs_high ? active : !active;

    if (level)
    {
        gpio_bit_set(cs->port, cs->pin);
    }
    else
    {
        gpio_bit_reset(cs->port, cs->pin);
    }
}

static int _spi4_xfer(ek_spi_bus_t *bus, const ek_spi_msg_t *msgs, size_t num)
{
    bsp_spi_priv_t *priv = (bsp_spi_priv_t *)bus->priv;

    // 清除残留 RX 数据，避免上次异常留下脏字节
    if (SET == spi_i2s_flag_get(priv->periph, SPI_FLAG_RBNE))
    {
        spi_i2s_data_receive(priv->periph);
    }

    for (size_t m = 0U; m < num; m++)
    {
        const uint8_t *tx = (const uint8_t *)msgs[m].tx_buf;
        uint8_t *rx = (uint8_t *)msgs[m].rx_buf;

        for (size_t i = 0U; i < msgs[m].len; i++)
        {
            uint8_t out = tx ? tx[i] : 0xFFU;
            int err = _spi_txrx_byte(priv->periph, out, rx ? &rx[i] : NULL);
            if (err < 0) return err;
        }
    }

    return _spi_wait_idle(priv->periph);
}

static int _spi4_reset(ek_spi_bus_t *bus)
{
    bsp_spi_priv_t *priv = (bsp_spi_priv_t *)bus->priv;

    for (size_t i = 0U; i < priv->cs_count; i++)
    {
        if (priv->cs_pins[i].cs_high) gpio_bit_reset(priv->cs_pins[i].port, priv->cs_pins[i].pin);
        else gpio_bit_set(priv->cs_pins[i].port, priv->cs_pins[i].pin);
    }

    priv->cs_high = false;
    _spi4_hw_config_default();
    return 0;
}

static const ek_spi_bus_ops_t s_spi4_bus_ops = {
    .configure = _spi4_configure,
    .cs_set = _spi4_cs_set,
    .xfer = _spi4_xfer,
    .reset = _spi4_reset,
};

EK_DEFINE_DEV_SPI_BUS(s_spi4_bus, BSP_SPI4_BUS_NAME, &s_spi4_bus_ops, &s_spi4_priv);

#endif /* EKCFG_DEV == 1 */
