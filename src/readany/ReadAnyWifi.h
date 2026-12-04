#pragma once

#include <cstdint>

namespace readanywifi {
// Call with no active connection. Returns false below 20% measured battery,
// when no saved network is in range, or when discovery or connection fails or times out.
// A failed join shuts down any radio it started.
bool joinSaved(uint32_t timeoutMs = 12000);
// Tears the radio down after a successful joinSaved().
void release();
}  // namespace readanywifi
