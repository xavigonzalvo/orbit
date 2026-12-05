#ifndef ORBIT_KEYMAP_H
#define ORBIT_KEYMAP_H

#include <stdbool.h>
#include <stddef.h>
#include <string.h>

/* Translate the printable keys of a US keyboard from Linux evdev codes. */
static inline char orbit_printable_key(unsigned code, bool shift)
{
    static const struct {
        unsigned first;
        const char *plain;
        const char *shifted;
    } rows[] = {
        {2, "1234567890-=", "!@#$%^&*()_+"},
        {16, "qwertyuiop[]", "QWERTYUIOP{}"},
        {30, "asdfghjkl;'\x60", "ASDFGHJKL:\"~"},
        {43, "\\zxcvbnm,./", "|ZXCVBNM<>?"}
    };
    if (code == 57) return ' ';
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        if (code >= rows[i].first && code - rows[i].first < strlen(rows[i].plain))
            return (shift ? rows[i].shifted : rows[i].plain)[code - rows[i].first];
    }
    return '\0';
}

#endif
