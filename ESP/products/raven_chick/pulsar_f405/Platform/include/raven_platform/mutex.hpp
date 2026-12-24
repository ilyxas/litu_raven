#pragma once
#include "FreeRTOS.h"
#include "semphr.h"

namespace raven::platform {
// Constructed by the composition task after the scheduler starts. Interrupts
// never call Raven or take these locks.
class Mutex {
  public:
    Mutex() : handle_(xSemaphoreCreateMutexStatic(&storage_)) { configASSERT(handle_); }
    Mutex(const Mutex &) = delete;
    Mutex &operator=(const Mutex &) = delete;
    ~Mutex() { vSemaphoreDelete(handle_); }
    void lock() {
        if (xSemaphoreTake(handle_, portMAX_DELAY) != pdTRUE)
            raven_panic();
    }
    void unlock() {
        if (xSemaphoreGive(handle_) != pdTRUE)
            raven_panic();
    }

  private:
    StaticSemaphore_t storage_{};
    SemaphoreHandle_t handle_;
};
} // namespace raven::platform
