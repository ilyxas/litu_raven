#include "Bootstrap/node.hpp"
#include "FreeRTOS.h"
#include "Platform/usart3.hpp"
#include "stm32f4xx.h"
#include "task.h"
#include <new>

namespace {
using namespace raven::pulsar;

void wait_bits(volatile uint32_t &reg, uint32_t mask, uint32_t expected) {
    for (uint32_t n = 0; n < 2000000U; ++n)
        if ((reg & mask) == expected)
            return;
    raven_panic();
}

void configure_clocks() {
    // 8 MHz external crystal. PLL VCO 336 MHz, P=4, Q=7 (RNG).
    static_assert(HSE_VALUE == 8000000UL && BOARD_SYSCLK_HZ == 84000000UL);
    RCC->CR |= RCC_CR_HSEON;
    wait_bits(RCC->CR, RCC_CR_HSERDY, RCC_CR_HSERDY);
    FLASH->ACR = FLASH_ACR_LATENCY_2WS | FLASH_ACR_ICEN | FLASH_ACR_DCEN;
    wait_bits(FLASH->ACR, FLASH_ACR_LATENCY, FLASH_ACR_LATENCY_2WS);
    RCC->CFGR = RCC_CFGR_PPRE1_DIV2;
    RCC->PLLCFGR = RCC_PLLCFGR_PLLSRC_HSE | 8U | (336U << RCC_PLLCFGR_PLLN_Pos) | RCC_PLLCFGR_PLLP_0 |
                   (7U << RCC_PLLCFGR_PLLQ_Pos);
    RCC->CR |= RCC_CR_PLLON;
    wait_bits(RCC->CR, RCC_CR_PLLRDY, RCC_CR_PLLRDY);
    RCC->CFGR |= RCC_CFGR_SW_PLL;
    wait_bits(RCC->CFGR, RCC_CFGR_SWS, RCC_CFGR_SWS_PLL);
    SystemCoreClockUpdate();
    configASSERT(SystemCoreClock == BOARD_SYSCLK_HZ);
}

uint64_t board_id() {
    // Compress the 96-bit die ID for the ICD's 64-bit device field.
    const auto *uid = reinterpret_cast<volatile const uint32_t *>(UID_BASE);
    return (uint64_t(uid[0] ^ uid[2]) << 32) | (uid[1] ^ (uid[2] >> 16));
}

uint32_t random_word() {
    wait_bits(RNG->SR, RNG_SR_DRDY, RNG_SR_DRDY);
    configASSERT(!(RNG->SR & (RNG_SR_CECS | RNG_SR_SECS | RNG_SR_CEIS | RNG_SR_SEIS)));
    return RNG->DR;
}

uint64_t boot_id() {
    RCC->AHB2ENR |= RCC_AHB2ENR_RNGEN;
    (void)RCC->AHB2ENR;
    RNG->CR = RNG_CR_RNGEN;
    (void)random_word();
    const auto high = random_word();
    const auto low = random_word();
    RNG->CR = 0;
    RCC->AHB2ENR &= ~RCC_AHB2ENR_RNGEN;
    configASSERT(high != low);
    return (uint64_t(high) << 32) | low;
}

void start_watchdog() {
    // Nominal 2 seconds at 32 kHz LSI. Only a completed task turn feeds it.
    IWDG->KR = 0xcccc;
    IWDG->KR = 0x5555;
    IWDG->PR = 4; // /64
    IWDG->RLR = 999;
    wait_bits(IWDG->SR, IWDG_SR_PVU | IWDG_SR_RVU, 0);
    IWDG->KR = 0xaaaa;
}

struct Monotonic {
    static_assert(configTICK_RATE_HZ == 1000 && sizeof(TickType_t) == 4);
    uint32_t last{};
    uint64_t elapsed{};
    static uint64_t read(void *context) {
        auto &clock = *static_cast<Monotonic *>(context);
        // The owner and a task posting a local point can both sample the clock.
        taskENTER_CRITICAL();
        const uint32_t sample = xTaskGetTickCount();
        clock.elapsed += uint32_t(sample - clock.last);
        clock.last = sample;
        const auto elapsed = clock.elapsed;
        taskEXIT_CRITICAL();
        return elapsed;
    }
};

StaticTask_t owner;
StackType_t stack[2048];
alignas(Node) uint8_t storage[sizeof(Node)];

void run(void *) {
    Monotonic time;
    Usart3 uart;
    const auto boot = boot_id();
    // The arena lives for the firmware lifetime. No global mutex constructors.
    auto &node = *new (storage) Node(uart, {Monotonic::read, &time}, board_id(), boot);
    configASSERT(node.valid());
    uart.start();
    for (;;) {
        node.step();
        IWDG->KR = 0xaaaa;
        vTaskDelay(1);
    }
}
} // namespace

// Virtual destructors require deleting-destructor symbols even though the
// board owns every object statically. A real delete is a lifetime violation.
void operator delete(void *p) noexcept {
    if (p)
        raven_panic();
}
void operator delete(void *p, size_t) noexcept {
    ::operator delete(p);
}
extern "C" void __cxa_pure_virtual() {
    raven_panic();
}
extern "C" void __assert_func(const char *, int, const char *, const char *) {
    raven_panic();
}
extern "C" void _init() {}
extern "C" void raven_panic() {
    __disable_irq();
    for (;;)
        __WFI();
}
extern "C" void vApplicationStackOverflowHook(TaskHandle_t, char *) {
    raven_panic();
}
extern "C" void vApplicationIdleHook() {
    __WFI();
}

int main() {
    SCB->VTOR = FLASH_BASE;
    start_watchdog();
    configure_clocks();
    const auto task =
        xTaskCreateStatic(run, "raven", sizeof(stack) / sizeof(stack[0]), nullptr, 1, stack, &owner);
    configASSERT(task);
    vTaskStartScheduler();
    raven_panic();
}
