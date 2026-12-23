#pragma once
#include <mutex>

// Select one BasicLockable implementation for the entire target. Only the
// platform owns the kernel headers, storage and initialization rules.
#ifdef RAVEN_PLATFORM_MUTEX
#include "raven_platform/mutex.hpp"
namespace raven {
using Mutex = platform::Mutex;
}
#else
namespace raven {
using Mutex = std::mutex;
}
#endif
