#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

// Match the Home Assistant USB discovery IDs and product substring. This
// identifies a candidate only and says nothing about the installed firmware.
static inline bool zbt2_candidate(uint16_t vid, uint16_t pid, const uint8_t *str, size_t len)
{
    if (vid != 0x303a || (pid != 0x4001 && pid != 0x831a) || !str ||
        len < 12 || len != str[0] || (len & 1) || str[1] != 3) return false;
    for (size_t i = 2; i + 10 <= len; i += 2) {
        size_t j = 0;
        for (; j < 5; j++) {
            unsigned c = str[i + 2*j];
            if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
            if (str[i + 2*j + 1] || c != (unsigned)"zbt-2"[j]) break;
        }
        if (j == 5) return true;
    }
    return false;
}
