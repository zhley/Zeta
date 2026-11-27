#pragma once

#include <bit>
#include <cstdint>

namespace Zeta {

namespace Utils {

constexpr uint32_t kFnvPrime = 16777619u;
constexpr uint32_t kFnvOffsetBasis = 2166136261u;

inline constexpr uint32_t hash_string(const char* str, uint32_t length) {
    uint32_t hash = kFnvOffsetBasis;
    for (uint32_t i = 0; i < length; ++i) {
        hash ^= static_cast<uint8_t>(str[i]);
        hash *= kFnvPrime;
    }
    return hash;
}

// Discards the always-zero low bits of an aligned pointer.
template<typename T>
inline constexpr uint32_t hash_pointer(const T* ptr) {
    return static_cast<uint32_t>(reinterpret_cast<uintptr_t>(ptr) >> std::countr_zero(alignof(T)));
}

} // namespace Utils

} // namespace Zeta
