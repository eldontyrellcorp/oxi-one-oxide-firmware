/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "ble.h"

#include "board.h"
#include "system.h"

#define RING_SIZE       256     /* a power of two */
#define IRQ_PRIORITY    5

/* head and tail count bytes written and read and wrap around on their own. */
typedef struct {
    uint8_t data[RING_SIZE];
    volatile uint32_t head;
    volatile uint32_t tail;
} ring_t;

static ring_t tx, rx;
static uint32_t baud_now;
static volatile uint32_t rx_n, tx_n;
static volatile uint8_t last_rx;
static bool pins_ready;

static void port_open(uint32_t baud)
{
    __HAL_RCC_USART3_CLK_ENABLE();
    if (!pins_ready) {
        GPIO_InitTypeDef gpio = {0};
        gpio.Mode = GPIO_MODE_AF_PP;
        gpio.Pull = GPIO_PULLUP;
        gpio.Speed = GPIO_SPEED_FREQ_LOW;
        gpio.Alternate = GPIO_AF7_USART3;
        gpio.Pin = BLE_TX_PIN;
        HAL_GPIO_Init(BLE_TX_PORT, &gpio);
        gpio.Pin = BLE_RX_PIN;
        HAL_GPIO_Init(BLE_RX_PORT, &gpio);
        pins_ready = true;
    }
    UART_HandleTypeDef uart = {0};
    uart.Instance = BLE_UART;
    uart.Init.BaudRate = baud;
    uart.Init.WordLength = UART_WORDLENGTH_8B;
    uart.Init.StopBits = UART_STOPBITS_1;
    uart.Init.Parity = UART_PARITY_NONE;
    uart.Init.Mode = UART_MODE_TX_RX;
    uart.Init.HwFlowCtl = UART_HWCONTROL_NONE;
    uart.Init.OverSampling = UART_OVERSAMPLING_16;
    HAL_UART_Init(&uart);
    BLE_UART->CR1 |= USART_CR1_RXNEIE;
    HAL_NVIC_SetPriority(USART3_IRQn, IRQ_PRIORITY, 0);
    HAL_NVIC_EnableIRQ(USART3_IRQn);
}

void ble_set(uint32_t baud)
{
    if (baud == baud_now) {
        return;
    }
    if (baud == 0) {                                    /* off: the chip held in reset again */
        BLE_UART->CR1 &= ~(USART_CR1_RXNEIE | USART_CR1_TXEIE);
        HAL_NVIC_DisableIRQ(USART3_IRQn);
        HAL_GPIO_WritePin(BLE_RESET_PORT, BLE_RESET_PIN, GPIO_PIN_RESET);
        baud_now = 0;
        return;
    }
    bool was_off = baud_now == 0;
    tx.head = tx.tail = rx.head = rx.tail = 0;
    rx_n = tx_n = 0;
    last_rx = 0;
    port_open(baud);
    baud_now = baud;
    if (was_off) {                                      /* start the chip's application: boot pin low, then release reset */
        HAL_GPIO_WritePin(BLE_BOOT_PORT, BLE_BOOT_PIN, GPIO_PIN_RESET);
        HAL_GPIO_WritePin(BLE_RESET_PORT, BLE_RESET_PIN, GPIO_PIN_RESET);
        system_delay_ms(1);
        HAL_GPIO_WritePin(BLE_RESET_PORT, BLE_RESET_PIN, GPIO_PIN_SET);
    }
}

uint32_t ble_baud(void) { return baud_now; }
uint32_t ble_rx_count(void) { return rx_n; }
uint32_t ble_tx_count(void) { return tx_n; }
uint8_t ble_last_rx(void) { return last_rx; }

bool ble_write(const uint8_t *bytes, size_t len)
{
    if (!baud_now) {
        return false;
    }
    uint32_t head = tx.head;
    if (len > RING_SIZE - (head - tx.tail)) {
        return false;
    }
    for (size_t i = 0; i < len; i++) {
        tx.data[head++ & (RING_SIZE - 1)] = bytes[i];
    }
    tx.head = head;
    BLE_UART->CR1 |= USART_CR1_TXEIE;
    return true;
}

bool ble_read_byte(uint8_t *byte)
{
    uint32_t tail = rx.tail;
    if (tail == rx.head) {
        return false;
    }
    *byte = rx.data[tail & (RING_SIZE - 1)];
    rx.tail = tail + 1;
    return true;
}

void USART3_IRQHandler(void)
{
    /* Reading SR then DR also clears overrun and framing errors. */
    uint32_t sr = BLE_UART->SR;
    if (sr & (USART_SR_RXNE | USART_SR_ORE)) {
        uint8_t b = (uint8_t)BLE_UART->DR;
        uint32_t head = rx.head;
        if (!(sr & USART_SR_FE) && head - rx.tail < RING_SIZE) {
            rx.data[head & (RING_SIZE - 1)] = b;
            rx.head = head + 1;
            rx_n++;
            last_rx = b;
        }
    }
    if ((BLE_UART->CR1 & USART_CR1_TXEIE) && (sr & USART_SR_TXE)) {
        if (tx.tail == tx.head) {
            BLE_UART->CR1 &= ~USART_CR1_TXEIE;
        } else {
            BLE_UART->DR = tx.data[tx.tail & (RING_SIZE - 1)];
            tx.tail++;
            tx_n++;
        }
    }
}
