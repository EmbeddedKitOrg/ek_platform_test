#include "bsp_uart.h"
#include "ek/core/export.h"
#include "ek/core/arch.h"

#if (EKCFG_DEV == 1) && (EKCFG_STREAMBUF == 1)
#    include "ek/dev/serial.h"
#endif

void bsp_uart_init(void)
{
    // Clock On
    rcu_periph_clock_enable(RCU_GPIOA);
    rcu_periph_clock_enable(RCU_USART0);
    rcu_periph_clock_enable(RCU_DMA1);

    // 显式保持睡眠模式（__WFI）下的串口、DMA 与 SRAM 时钟，避免 DMA 收发在空闲睡眠期暂停
    rcu_periph_clock_sleep_enable(RCU_GPIOA_SLP);
    rcu_periph_clock_sleep_enable(RCU_USART0_SLP);
    rcu_periph_clock_sleep_enable(RCU_DMA1_SLP);
    rcu_periph_clock_sleep_enable(RCU_SRAM0_SLP);
    rcu_periph_clock_sleep_enable(RCU_SRAM1_SLP);
    rcu_periph_clock_sleep_enable(RCU_SRAM2_SLP);

    // GPIO AF Init
    gpio_af_set(BSP_UART_TX_PORT, GPIO_AF_7, BSP_UART_TX_PIN);
    gpio_af_set(BSP_UART_RX_PORT, GPIO_AF_7, BSP_UART_RX_PIN);

    gpio_mode_set(BSP_UART_TX_PORT, GPIO_MODE_AF, GPIO_PUPD_PULLUP, BSP_UART_TX_PIN);
    gpio_mode_set(BSP_UART_RX_PORT, GPIO_MODE_AF, GPIO_PUPD_PULLUP, BSP_UART_RX_PIN);

    gpio_output_options_set(BSP_UART_TX_PORT, GPIO_OTYPE_PP, GPIO_OSPEED_50MHZ, BSP_UART_TX_PIN);
    gpio_output_options_set(BSP_UART_RX_PORT, GPIO_OTYPE_PP, GPIO_OSPEED_50MHZ, BSP_UART_RX_PIN);

    // USART Init
    usart_deinit(BSP_UART);
    usart_baudrate_set(BSP_UART, BSP_UART_BAUDRATE);
    usart_parity_config(BSP_UART, USART_PM_NONE);
    usart_word_length_set(BSP_UART, USART_WL_8BIT);
    usart_stop_bit_set(BSP_UART, USART_STB_1BIT);
    usart_hardware_flow_rts_config(BSP_UART, USART_RTS_DISABLE);
    usart_hardware_flow_cts_config(BSP_UART, USART_CTS_DISABLE);

    // Enable UART
    usart_transmit_config(BSP_UART, USART_TRANSMIT_ENABLE);
    usart_receive_config(BSP_UART, USART_RECEIVE_ENABLE);

    usart_enable(BSP_UART); // 使能串口
}

EK_EXPORT_BOARD(bsp_uart_init, EXPORT_ORDER_BOARD_UART);

int bsp_uart_send_data(uint8_t ch)
{
    while (RESET == usart_flag_get(BSP_UART, USART_FLAG_TBE)); // 先等发送缓冲区空闲,否则会覆盖未发出的字节
    usart_data_transmit(BSP_UART, ch);
    return ch;
}

#if (EKCFG_DEV == 1) && (EKCFG_STREAMBUF == 1)

#    define BSP_UART_RX_BUF_SIZE     (2048U) /* 必须为 2 的幂，2048 字节全量可用 */
#    define BSP_UART_TX_BUF_SIZE     (1024U) /* 必须为 2 的幂，1024 字节全量可用 */
#    define BSP_UART_DMA_RX_BUF_SIZE (256U) /* DMA 循环接收缓冲（位于普通 SRAM，不可放 TCMRAM） */

EK_DEFINE_STREAMBUF(s_uart0_rx_sb, BSP_UART_RX_BUF_SIZE);
EK_DEFINE_STREAMBUF(s_uart0_tx_sb, BSP_UART_TX_BUF_SIZE);

static uint8_t s_uart0_dma_rx_buf[BSP_UART_DMA_RX_BUF_SIZE];
static size_t s_uart0_dma_rx_pos;
static volatile bool s_uart0_tx_busy;
static size_t s_uart0_tx_dma_len;

static ek_serial_t s_uart0;

static void _uart_dma_rx_flush_isr(void)
{
    uint32_t irq_flags = ek_arch_irq_lock();
    size_t pos = sizeof(s_uart0_dma_rx_buf) - (size_t)dma_transfer_number_get(BSP_UART_DMA, BSP_UART_RX_DMA_CH);
    if (pos == sizeof(s_uart0_dma_rx_buf)) pos = 0U;

    if (pos != s_uart0_dma_rx_pos)
    {
        if (pos > s_uart0_dma_rx_pos)
        {
            ek_serial_rx_push_isr(&s_uart0, s_uart0_dma_rx_buf + s_uart0_dma_rx_pos, pos - s_uart0_dma_rx_pos);
        }
        else
        {
            ek_serial_rx_push_isr(
                &s_uart0, s_uart0_dma_rx_buf + s_uart0_dma_rx_pos, sizeof(s_uart0_dma_rx_buf) - s_uart0_dma_rx_pos);
            if (pos > 0U)
            {
                ek_serial_rx_push_isr(&s_uart0, s_uart0_dma_rx_buf, pos);
            }
        }
        s_uart0_dma_rx_pos = pos;
    }

    ek_arch_irq_unlock(irq_flags);
}

static void _uart_dma_tx_kick(const uint8_t *ptr, size_t len)
{
    dma_channel_disable(BSP_UART_DMA, BSP_UART_TX_DMA_CH);
    while (DMA_CHCTL(BSP_UART_DMA, BSP_UART_TX_DMA_CH) & DMA_CHXCTL_CHEN);

    dma_flag_clear(
        BSP_UART_DMA, BSP_UART_TX_DMA_CH, DMA_FLAG_FTF | DMA_FLAG_HTF | DMA_FLAG_TAE | DMA_FLAG_SDE | DMA_FLAG_FEE);
    dma_memory_address_config(BSP_UART_DMA, BSP_UART_TX_DMA_CH, DMA_MEMORY_0, (uint32_t)(uintptr_t)ptr);
    dma_transfer_number_config(BSP_UART_DMA, BSP_UART_TX_DMA_CH, (uint32_t)len);
    dma_channel_enable(BSP_UART_DMA, BSP_UART_TX_DMA_CH);
}

static int _uart_configure(ek_serial_t *serial, const ek_serial_cfg_t *cfg)
{
    uint32_t periph = (uint32_t)(uintptr_t)serial->dev.priv;
    uint8_t data_bits = (cfg->data_bits == 0U) ? 8U : cfg->data_bits;
    uint32_t wl = USART_WL_8BIT;
    uint32_t pm = USART_PM_NONE;
    uint32_t stb = USART_STB_1BIT;

    switch (cfg->parity)
    {
        case EK_SERIAL_PARITY_NONE:
            pm = USART_PM_NONE;
            if (data_bits == 8U) wl = USART_WL_8BIT;
            else if (data_bits == 9U) wl = USART_WL_9BIT;
            else return -EINVAL;
            break;
        case EK_SERIAL_PARITY_ODD:
            pm = USART_PM_ODD;
            if (data_bits == 7U) wl = USART_WL_8BIT;
            else if (data_bits == 8U) wl = USART_WL_9BIT;
            else return -EINVAL;
            break;
        case EK_SERIAL_PARITY_EVEN:
            pm = USART_PM_EVEN;
            if (data_bits == 7U) wl = USART_WL_8BIT;
            else if (data_bits == 8U) wl = USART_WL_9BIT;
            else return -EINVAL;
            break;
        default:
            return -EINVAL;
    }

    switch (cfg->stop_bits)
    {
        case EK_SERIAL_STOP_1:
            stb = USART_STB_1BIT;
            break;
        case EK_SERIAL_STOP_1_5:
            stb = USART_STB_1_5BIT;
            break;
        case EK_SERIAL_STOP_2:
            stb = USART_STB_2BIT;
            break;
        default:
            return -EINVAL;
    }

    uint32_t rts = (cfg->flow == EK_SERIAL_FLOW_RTS_CTS) ? USART_RTS_ENABLE : USART_RTS_DISABLE;
    uint32_t cts = (cfg->flow == EK_SERIAL_FLOW_RTS_CTS) ? USART_CTS_ENABLE : USART_CTS_DISABLE;

    while (s_uart0_tx_busy || RESET == usart_flag_get(periph, USART_FLAG_TC));
    usart_disable(periph);

    usart_baudrate_set(periph, cfg->baudrate);
    usart_parity_config(periph, pm);
    usart_word_length_set(periph, wl);
    usart_stop_bit_set(periph, stb);
    usart_hardware_flow_rts_config(periph, rts);
    usart_hardware_flow_cts_config(periph, cts);

    usart_enable(periph);
    return 0;
}

static int _uart_startup(ek_serial_t *serial)
{
    uint32_t periph = (uint32_t)(uintptr_t)serial->dev.priv;
    dma_single_data_parameter_struct dma_init;

    s_uart0_dma_rx_pos = 0U;
    s_uart0_tx_busy = false;
    s_uart0_tx_dma_len = 0U;

    /* 读 STAT+DATA 清除启动前可能遗留的 IDLE/ORE/FE/PE 标志 */
    (void)usart_flag_get(periph, USART_FLAG_IDLE);
    (void)usart_data_receive(periph);

    /* 配置 RX DMA（循环模式 + HT/FT 全半满中断） */
    dma_deinit(BSP_UART_DMA, BSP_UART_RX_DMA_CH);
    dma_single_data_para_struct_init(&dma_init);
    dma_init.periph_addr = (uint32_t)(uintptr_t)&USART_DATA(periph);
    dma_init.periph_inc = DMA_PERIPH_INCREASE_DISABLE;
    dma_init.memory0_addr = (uint32_t)(uintptr_t)s_uart0_dma_rx_buf;
    dma_init.memory_inc = DMA_MEMORY_INCREASE_ENABLE;
    dma_init.periph_memory_width = DMA_PERIPH_WIDTH_8BIT;
    dma_init.circular_mode = DMA_CIRCULAR_MODE_ENABLE;
    dma_init.direction = DMA_PERIPH_TO_MEMORY;
    dma_init.number = sizeof(s_uart0_dma_rx_buf);
    dma_init.priority = DMA_PRIORITY_HIGH;
    dma_single_data_mode_init(BSP_UART_DMA, BSP_UART_RX_DMA_CH, &dma_init);
    dma_channel_subperipheral_select(BSP_UART_DMA, BSP_UART_RX_DMA_CH, BSP_UART_RX_DMA_SUB);
    dma_flag_clear(
        BSP_UART_DMA, BSP_UART_RX_DMA_CH, DMA_FLAG_FTF | DMA_FLAG_HTF | DMA_FLAG_TAE | DMA_FLAG_SDE | DMA_FLAG_FEE);
    dma_interrupt_enable(BSP_UART_DMA, BSP_UART_RX_DMA_CH, DMA_INT_HTF | DMA_INT_FTF);
    dma_channel_enable(BSP_UART_DMA, BSP_UART_RX_DMA_CH);

    /* 配置 TX DMA（单次模式 + FTF 完成中断，暂不启动通道） */
    dma_deinit(BSP_UART_DMA, BSP_UART_TX_DMA_CH);
    dma_single_data_para_struct_init(&dma_init);
    dma_init.periph_addr = (uint32_t)(uintptr_t)&USART_DATA(periph);
    dma_init.periph_inc = DMA_PERIPH_INCREASE_DISABLE;
    dma_init.memory0_addr = 0U;
    dma_init.memory_inc = DMA_MEMORY_INCREASE_ENABLE;
    dma_init.periph_memory_width = DMA_PERIPH_WIDTH_8BIT;
    dma_init.circular_mode = DMA_CIRCULAR_MODE_DISABLE;
    dma_init.direction = DMA_MEMORY_TO_PERIPH;
    dma_init.number = 0U;
    dma_init.priority = DMA_PRIORITY_MEDIUM;
    dma_single_data_mode_init(BSP_UART_DMA, BSP_UART_TX_DMA_CH, &dma_init);
    dma_channel_subperipheral_select(BSP_UART_DMA, BSP_UART_TX_DMA_CH, BSP_UART_TX_DMA_SUB);
    dma_flag_clear(
        BSP_UART_DMA, BSP_UART_TX_DMA_CH, DMA_FLAG_FTF | DMA_FLAG_HTF | DMA_FLAG_TAE | DMA_FLAG_SDE | DMA_FLAG_FEE);
    dma_interrupt_enable(BSP_UART_DMA, BSP_UART_TX_DMA_CH, DMA_INT_FTF);

    usart_dma_receive_config(periph, USART_RECEIVE_DMA_ENABLE);
    usart_dma_transmit_config(periph, USART_TRANSMIT_DMA_ENABLE);
    usart_interrupt_enable(periph, USART_INT_IDLE);

    nvic_irq_enable(USART0_IRQn, 0U, 5U);
    nvic_irq_enable(BSP_UART_RX_DMA_IRQn, 0U, 5U);
    nvic_irq_enable(BSP_UART_TX_DMA_IRQn, 0U, 5U);
    return 0;
}

static void _uart_shutdown(ek_serial_t *serial)
{
    uint32_t periph = (uint32_t)(uintptr_t)serial->dev.priv;

    nvic_irq_disable(BSP_UART_TX_DMA_IRQn);
    nvic_irq_disable(BSP_UART_RX_DMA_IRQn);
    nvic_irq_disable(USART0_IRQn);

    usart_interrupt_disable(periph, USART_INT_IDLE);
    usart_dma_transmit_config(periph, USART_TRANSMIT_DMA_DISABLE);
    usart_dma_receive_config(periph, USART_RECEIVE_DMA_DISABLE);

    dma_interrupt_disable(BSP_UART_DMA, BSP_UART_TX_DMA_CH, DMA_INT_FTF);
    dma_channel_disable(BSP_UART_DMA, BSP_UART_TX_DMA_CH);
    dma_interrupt_disable(BSP_UART_DMA, BSP_UART_RX_DMA_CH, DMA_INT_HTF | DMA_INT_FTF);
    dma_channel_disable(BSP_UART_DMA, BSP_UART_RX_DMA_CH);

    s_uart0_tx_busy = false;
    s_uart0_tx_dma_len = 0U;
    s_uart0_dma_rx_pos = 0U;
}

static void _uart_start_tx(ek_serial_t *serial)
{
    uint32_t irq_flags = ek_arch_irq_lock();
    if (!s_uart0_tx_busy)
    {
        const uint8_t *ptr = NULL;
        size_t len = ek_serial_tx_dma_get_isr(serial, &ptr);
        if (len > 0U)
        {
            s_uart0_tx_busy = true;
            s_uart0_tx_dma_len = len;
            _uart_dma_tx_kick(ptr, len);
        }
    }
    ek_arch_irq_unlock(irq_flags);
}

static bool _uart_tx_empty(ek_serial_t *serial)
{
    uint32_t periph = (uint32_t)(uintptr_t)serial->dev.priv;
    return !s_uart0_tx_busy && (RESET != usart_flag_get(periph, USART_FLAG_TC));
}

static int _uart_putc(ek_serial_t *serial, uint8_t ch, bool nonblock)
{
    uint32_t periph = (uint32_t)(uintptr_t)serial->dev.priv;

    if (nonblock && RESET == usart_flag_get(periph, USART_FLAG_TBE))
    {
        return -EAGAIN;
    }

    while (RESET == usart_flag_get(periph, USART_FLAG_TBE));
    usart_data_transmit(periph, ch);
    return 0;
}

static void _uart_isr(void)
{
    bool ferr = (RESET != usart_flag_get(BSP_UART, USART_FLAG_FERR));
    bool perr = (RESET != usart_flag_get(BSP_UART, USART_FLAG_PERR));
    bool orerr = (RESET != usart_flag_get(BSP_UART, USART_FLAG_ORERR));

    if (RESET != usart_interrupt_flag_get(BSP_UART, USART_INT_FLAG_IDLE))
    {
        // 先读 STAT 再读 DATA 清除 IDLE 标志，再从 DMA 接收缓冲冲刷到 rx_sb
        (void)usart_data_receive(BSP_UART);
        _uart_dma_rx_flush_isr();
    }
    else if (ferr || perr || orerr)
    {
        // 读取 DATA 清除 FERR/PERR/ORERR 硬件错误标志，防止持续触发中断
        (void)usart_data_receive(BSP_UART);
    }
}

static void _uart_dma_rx_isr(void)
{
    bool htf = (RESET != dma_interrupt_flag_get(BSP_UART_DMA, BSP_UART_RX_DMA_CH, DMA_INT_FLAG_HTF));
    bool ftf = (RESET != dma_interrupt_flag_get(BSP_UART_DMA, BSP_UART_RX_DMA_CH, DMA_INT_FLAG_FTF));

    if (htf) dma_interrupt_flag_clear(BSP_UART_DMA, BSP_UART_RX_DMA_CH, DMA_INT_FLAG_HTF);
    if (ftf) dma_interrupt_flag_clear(BSP_UART_DMA, BSP_UART_RX_DMA_CH, DMA_INT_FLAG_FTF);

    if (htf || ftf)
    {
        _uart_dma_rx_flush_isr();
    }
}

static void _uart_dma_tx_isr(void)
{
    if (RESET != dma_interrupt_flag_get(BSP_UART_DMA, BSP_UART_TX_DMA_CH, DMA_INT_FLAG_FTF))
    {
        dma_interrupt_flag_clear(BSP_UART_DMA, BSP_UART_TX_DMA_CH, DMA_INT_FLAG_FTF);
        dma_channel_disable(BSP_UART_DMA, BSP_UART_TX_DMA_CH);

        ek_serial_tx_dma_done_isr(&s_uart0, s_uart0_tx_dma_len);

        const uint8_t *ptr = NULL;
        size_t next_len = ek_serial_tx_dma_get_isr(&s_uart0, &ptr);
        if (next_len > 0U)
        {
            s_uart0_tx_dma_len = next_len;
            _uart_dma_tx_kick(ptr, next_len);
        }
        else
        {
            s_uart0_tx_busy = false;
            s_uart0_tx_dma_len = 0U;
        }
    }
}

EK_DEFINE_ARCH_IRQ(USART0_IRQn, _uart_isr);
EK_DEFINE_ARCH_IRQ(BSP_UART_RX_DMA_IRQn, _uart_dma_rx_isr);
EK_DEFINE_ARCH_IRQ(BSP_UART_TX_DMA_IRQn, _uart_dma_tx_isr);

static const ek_serial_ops_t s_uart0_ops = {
    .configure = _uart_configure,
    .startup = _uart_startup,
    .shutdown = _uart_shutdown,
    .start_tx = _uart_start_tx,
    .tx_empty = _uart_tx_empty,
    .putc = _uart_putc,
};

static ek_serial_t s_uart0 = {
    .cfg =
        {
            .baudrate = BSP_UART_BAUDRATE,
            .data_bits = 8U,
            .stop_bits = EK_SERIAL_STOP_1,
            .parity = EK_SERIAL_PARITY_NONE,
            .flow = EK_SERIAL_FLOW_NONE,
        },
};

EK_DEFINE_DEV_SERIAL(&s_uart0,
                     BSP_UART_DEV_NAME,
                     &s_uart0_ops,
                     (void *)(uintptr_t)BSP_UART,
                     EK_DEV_FLAG_NONE,
                     s_uart0_rx_sb,
                     s_uart0_tx_sb);

#endif /* (EKCFG_DEV == 1) && (EKCFG_STREAMBUF == 1) */
