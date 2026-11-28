#pragma once

#include <bit>
#include <cctype>
#include <charconv>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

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

inline constexpr bool is_space(char ch) {
    return ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r' || ch == '\v' || ch == '\f';
}

inline constexpr bool is_digit(char ch) {
    return ch >= '0' && ch <= '9';
}

inline constexpr std::optional<int64_t> str_to_int(std::string_view str) {
    size_t i = 0;
    while (i < str.size() && is_space(str[i])) ++i;
    if (i == str.size()) return std::nullopt;
    bool negative = false;
    if (str[i] == '-') {
        negative = true;
        ++i;
    } else if (str[i] == '+') {
        ++i;
    }
    if (i == str.size()) return std::nullopt;
    int base = 10;
    if (str[i] == '0' && i + 1 < str.size()) {
        if      (str[i + 1] == 'b' || str[i + 1] == 'B') { base = 2; i += 2; }
        else if (str[i + 1] == 'o' || str[i + 1] == 'O') { base = 8; i += 2; }
        else if (str[i + 1] == 'x' || str[i + 1] == 'X') { base = 16; i += 2; }
    }
    uint64_t result = 0;
    bool has_digit = false;
    size_t digit_begin = i;
    for (; i < str.size(); ++i) {
        char ch = str[i];
        uint32_t digit;
        if (ch == '_') {
            if (i == digit_begin || i == str.size() - 1 || str[i + 1] == '_' || is_space(str[i + 1])) return std::nullopt;
            continue;
        } else if (ch >= '0' && ch <= '9') {
            digit = ch - '0';
        } else if (ch >= 'a' && ch <= 'f') {
            digit = ch - 'a' + 10;
        } else if (ch >= 'A' && ch <= 'F') {
            digit = ch - 'A' + 10;
        } else if (is_space(ch)) {
            while (i < str.size() && is_space(str[i])) ++i;
            if (i != str.size()) return std::nullopt;
            break;
        } else {
            return std::nullopt;
        }
        if (digit >= base) return std::nullopt;
#if defined(__GNUC__) || defined(__clang__)
        if (__builtin_mul_overflow(result, base, &result)) return std::nullopt;
        if (__builtin_add_overflow(result, digit, &result)) return std::nullopt;
#else
        if (result > (UINT64_MAX - digit) / base) return std::nullopt;
        result = result * base + digit;
#endif
        has_digit = true;
    }
    if (!has_digit) return std::nullopt;
    if (negative) {
        if (result == static_cast<uint64_t>(INT64_MAX) + 1) return INT64_MIN;
        if (result > static_cast<uint64_t>(INT64_MAX) + 1) return std::nullopt;
        return -static_cast<int64_t>(result);
    } else {
        if (result > static_cast<uint64_t>(INT64_MAX)) return std::nullopt;
        return static_cast<int64_t>(result);
    }
}

inline std::optional<double> str_to_float(std::string_view str) {
    size_t begin = 0, end = str.size();
    while (begin < end && is_space(str[begin])) ++begin;
    while (end > begin && is_space(str[end - 1])) --end;
    if (begin == end) return std::nullopt;

    std::string_view text = str.substr(begin, end - begin);
    double sign = 1.0;
    if (text.front() == '+' || text.front() == '-') {
        if (text.front() == '-') sign = -1.0;
        text.remove_prefix(1);
    }
    if (text.empty()) return std::nullopt;

    std::string plain;
    if (text.find('_') != std::string_view::npos) {
        plain.reserve(text.size());
        for (size_t i = 0; i < text.size(); ++i) {
            if (text[i] != '_') {
                plain.push_back(text[i]);
            } else if (i == 0 || i + 1 == text.size() || !is_digit(text[i - 1]) || !is_digit(text[i + 1])) {
                return std::nullopt;
            }
        }
        text = plain;
    }

    double value = 0.0;
    const char* first = text.data();
    const char* last = first + text.size();
    auto [ptr, ec] = std::from_chars(first, last, value);
    if (ec != std::errc() || ptr != last) return std::nullopt;
    return sign * value;
}

} // namespace Utils

} // namespace Zeta
