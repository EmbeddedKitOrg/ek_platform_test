#ifndef BSP_UART_H
#define BSP_UART_H

#include "main.h"

#define BSP_UART             USART0
#define BSP_UART_BAUDRATE    (500000U)
#define BSP_UART_RCU         RCU_USART0
#define BSP_UART_TX_PORT     GPIOA
#define BSP_UART_RX_PORT     GPIOA
#define BSP_UART_TX_PIN      GPIO_PIN_9
#define BSP_UART_RX_PIN      GPIO_PIN_10

#define BSP_UART_DMA         DMA1
#define BSP_UART_RX_DMA_CH   DMA_CH2
#define BSP_UART_RX_DMA_SUB  DMA_SUBPERI4
#define BSP_UART_RX_DMA_IRQn DMA1_Channel2_IRQn
#define BSP_UART_TX_DMA_CH   DMA_CH7
#define BSP_UART_TX_DMA_SUB  DMA_SUBPERI4
#define BSP_UART_TX_DMA_IRQn DMA1_Channel7_IRQn

#define BSP_UART_DEV_NAME    "uart0"
#define BSP_UART_VFS_PATH    "/dev/uart0"

void bsp_uart_init(void);
int bsp_uart_send_data(uint8_t ch);

#endif /* BSP_UART_H */
