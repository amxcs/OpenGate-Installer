#ifndef MCMAN_SIGNATURE_H
#define MCMAN_SIGNATURE_H
#include <stddef.h>
#include <stdint.h>

/* The signature is 12 words after the verified ROM function prologue. */
static int mcman_patch_entry(const uint32_t *words, size_t count)
{
    static const uint32_t sig[6] = {
        0x00a33826, 0x00822026, 0x92030000,
        0x93a20010, 0x00873026, 0x00622826
    };
    for (size_t j = 12; j + 6 <= count; ++j) {
        size_t k;
        if (words[j - 12] != 0x27bdffd8 || words[j - 11] != 0xafb1001c)
            continue;
        for (k = 0; k < 6 && words[j + k] == sig[k]; ++k) { }
        if (k == 6) return (int)(j - 12);
    }
    return -1;
}
#endif
