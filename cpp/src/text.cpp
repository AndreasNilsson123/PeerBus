#include "text.hpp"

#include <cstddef>

namespace peerbus::detail {
namespace {

// The length of the UTF-8 character that starts at `at`, or 0 if there is none.
std::size_t utf8_length(const std::string& text, std::size_t at) {
    const auto byte = [&text, at](std::size_t offset) {
        return static_cast<unsigned char>(text[at + offset]);
    };
    const unsigned char first = byte(0);
    if (first < 0x80) {
        return 1;
    }

    // The range of the second byte. It is narrower after some first bytes, to
    // rule out overlong forms, surrogates and values above U+10FFFF.
    unsigned char low = 0x80;
    unsigned char high = 0xBF;
    std::size_t length = 0;
    if (first >= 0xC2 && first <= 0xDF) {
        length = 2;
    } else if (first >= 0xE0 && first <= 0xEF) {
        length = 3;
        low = first == 0xE0 ? 0xA0 : low;
        high = first == 0xED ? 0x9F : high;
    } else if (first >= 0xF0 && first <= 0xF4) {
        length = 4;
        low = first == 0xF0 ? 0x90 : low;
        high = first == 0xF4 ? 0x8F : high;
    } else {
        return 0;
    }

    if (text.size() - at < length || byte(1) < low || byte(1) > high) {
        return 0;
    }
    for (std::size_t offset = 2; offset < length; ++offset) {
        if (byte(offset) < 0x80 || byte(offset) > 0xBF) {
            return 0;
        }
    }
    return length;
}

}  // namespace

bool is_valid_name(const std::string& name) {
    bool segment_empty = true;
    for (const char c : name) {
        if (c == '.') {
            if (segment_empty) {
                return false;
            }
            segment_empty = true;
        } else if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-') {
            segment_empty = false;
        } else {
            return false;
        }
    }
    return !segment_empty;
}

bool is_valid_utf8(const std::string& text) {
    for (std::size_t at = 0; at < text.size();) {
        const std::size_t length = utf8_length(text, at);
        if (length == 0) {
            return false;
        }
        at += length;
    }
    return true;
}

std::string to_valid_utf8(const std::string& text) {
    std::string result;
    result.reserve(text.size());
    for (std::size_t at = 0; at < text.size();) {
        const std::size_t length = utf8_length(text, at);
        if (length == 0) {
            result += '?';
            ++at;
        } else {
            result.append(text, at, length);
            at += length;
        }
    }
    return result;
}

}  // namespace peerbus::detail
