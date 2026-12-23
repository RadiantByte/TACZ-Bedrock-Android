#pragma once

#if defined(__ANDROID__)
#include <version>
#endif

#if defined(__ANDROID__) && defined(_LIBCPP_VERSION)
#include <charconv>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <locale.h>
#include <string>
#include <system_error>

namespace std {
inline namespace __ndk1 {

inline from_chars_result from_chars(
    const char* first,
    const char* last,
    double& value,
    chars_format fmt = chars_format::general
) noexcept {
    (void)fmt;
    if (!first || first >= last) return {first, errc::invalid_argument};

    const unsigned char c0 = static_cast<unsigned char>(*first);
    if (c0 <= ' ' || c0 == '+') return {first, errc::invalid_argument};

    static locale_t cLoc = newlocale(LC_ALL_MASK, "C", static_cast<locale_t>(0));
    char stackBuf[128];
    const size_t len = static_cast<size_t>(last - first);
    std::string heapBuf;
    const char* src = stackBuf;
    if (len < sizeof(stackBuf)) {
        std::memcpy(stackBuf, first, len);
        stackBuf[len] = '\0';
    } else {
        heapBuf.assign(first, len);
        src = heapBuf.c_str();
    }

    errno = 0;
    char* endPtr = nullptr;
    const double parsed = cLoc ? strtod_l(src, &endPtr, cLoc) : strtod(src, &endPtr);
    if (endPtr == src) return {first, errc::invalid_argument};
    const char* outPtr = first + (endPtr - src);
    if (errno == ERANGE) return {outPtr, errc::result_out_of_range};
    value = parsed;
    return {outPtr, errc{}};
}

inline from_chars_result from_chars(
    const char* first,
    const char* last,
    float& value,
    chars_format fmt = chars_format::general
) noexcept {
    double tmp = 0.0;
    auto res = from_chars(first, last, tmp, fmt);
    if (res.ec == errc{}) value = static_cast<float>(tmp);
    return res;
}

}
}
#endif
