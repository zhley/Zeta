#pragma once

#include <cstdint>

namespace Zeta {

namespace Utils {

constexpr uint32_t kFnvPrime = 16777619u;
constexpr uint32_t kFnvOffsetBasis = 2166136261u;

inline uint32_t hash_string(const char* str, uint32_t length) {
    uint32_t hash = kFnvOffsetBasis;
    for (uint32_t i = 0; i < length; ++i) {
        hash ^= static_cast<uint8_t>(str[i]);
        hash *= kFnvPrime;
    }
    return hash;
}

} // namespace Utils

} // namespace Zeta
