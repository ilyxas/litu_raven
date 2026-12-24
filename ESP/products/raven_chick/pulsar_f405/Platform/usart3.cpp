#include "Platform/usart3.hpp"
#include "FreeRTOS.h"
#include "stm32f4xx.h"
#include "task.h"

namespace {
// IRQ priority 6 is masked by the task critical sections below. No framing,
// dispatcher calls, allocation, logging or RTOS calls occur in the ISR.
constexpr uint32_t irq_priority = 6;
static_assert((irq_priority << (8 - __NVIC_PRIO_BITS)) >= configMAX_SYSCALL_INTERRUPT_PRIORITY);

struct Ring {
    static constexpr size_t size = 512, mask = size - 1;
    static_assert((size & mask) == 0 && size > 2 * raven::comms::uart::Bytes{}.size());
    volatile uint8_t bytes[size]{};
    volatile size_t head{}, tail{};

    size_t free() const { return (tail - head - 1) & mask; }
    bool empty() const { return head == tail; }
    void put(uint8_t byte) {
        bytes[head] = byte;
        head = (head + 1) & mask;
    }
    uint8_t get() {
        const uint8_t byte = bytes[tail];
        tail = (tail + 1) & mask;
        return byte;
    }
};

Ring rx, tx;
volatile bool line_error;
constexpr uint32_t errors = USART_SR_FE | USART_SR_NE | USART_SR_ORE | USART_SR_PE;
} // namespace

extern "C" void USART3_IRQHandler() {
    const auto status = USART3->SR;
    if (status & (USART_SR_RXNE | errors)) {
        // Reading SR then DR also acknowledges the STM32F4 error flags.
        const auto byte = uint8_t(USART3->DR);
        if ((status & errors) || !rx.free())
            line_error = true;
        else
            rx.put(byte);
    }
    if ((status & USART_SR_TXE) && (USART3->CR1 & USART_CR1_TXEIE)) {
        if (!tx.empty())
            USART3->DR = tx.get();
        if (tx.empty())
            USART3->CR1 &= ~USART_CR1_TXEIE;
    }
}

namespace raven::pulsar {
void Usart3::start() {
    RCC->AHB1ENR |= RCC_AHB1ENR_GPIODEN;
    RCC->APB1ENR |= RCC_APB1ENR_USART3EN;
    (void)RCC->APB1ENR;
    for (const unsigned pin : {BOARD_TX_PIN, BOARD_RX_PIN}) {
        const unsigned shift = pin * 2, af = (pin % 8) * 4;
        GPIOD->AFR[pin / 8] = (GPIOD->AFR[pin / 8] & ~(15U << af)) | (BOARD_USART_AF << af);
        GPIOD->PUPDR = (GPIOD->PUPDR & ~(3U << shift)) | (1U << shift);
        GPIOD->MODER = (GPIOD->MODER & ~(3U << shift)) | (2U << shift);
    }
    USART3->BRR = (BOARD_APB1_HZ + BOARD_UART_BAUD / 2) / BOARD_UART_BAUD;
    USART3->CR3 = USART_CR3_EIE;
    USART3->CR1 = USART_CR1_RE | USART_CR1_TE | USART_CR1_RXNEIE | USART_CR1_UE;
    NVIC_SetPriority(USART3_IRQn, irq_priority);
    NVIC_EnableIRQ(USART3_IRQn);
}

bool Usart3::read(uint8_t *data, size_t capacity, size_t &count) {
    taskENTER_CRITICAL();
    const bool ok = !line_error;
    count = 0;
    while (ok && count < capacity && !rx.empty())
        data[count++] = rx.get();
    taskEXIT_CRITICAL();
    return ok;
}

Uart::Write Usart3::write(const uint8_t *data, size_t count) {
    taskENTER_CRITICAL();
    const auto result = line_error || !count ? Write::Fault
                        : count > tx.free()  ? Write::Full
                                             : Write::Accepted;
    if (result == Write::Accepted) {
        for (size_t i = 0; i < count; ++i)
            tx.put(data[i]);
        USART3->CR1 |= USART_CR1_TXEIE;
    }
    taskEXIT_CRITICAL();
    return result;
}

void Usart3::discard() {
    taskENTER_CRITICAL();
    USART3->CR1 &= ~USART_CR1_TXEIE;
    tx.tail = tx.head;
    rx.tail = rx.head;
    (void)USART3->SR;
    (void)USART3->DR;
    line_error = false;
    taskEXIT_CRITICAL();
}
} // namespace raven::pulsar
