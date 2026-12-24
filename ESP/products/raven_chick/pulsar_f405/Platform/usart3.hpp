#pragma once
#include "Platform/uart_link.hpp"

namespace raven::pulsar {
class Usart3 final : public Uart {
  public:
    void start();
    bool read(uint8_t *data, size_t capacity, size_t &count) override;
    Write write(const uint8_t *data, size_t count) override;
    void discard() override;
};
} // namespace raven::pulsar
