#ifndef GEN3TEXT_H
#define GEN3TEXT_H
#include <stddef.h>
#include <stdint.h>

/* Decode a Gen-3 string (terminated by 0xFF or at most max_len bytes) to UTF-8.
 * Control codes become tags: {NAME}, \n, \p (paragraph), \l (scroll).
 * Returns the number of source bytes consumed including the terminator. */
size_t gen3_decode(const uint8_t *src, size_t max_len, char *out, size_t out_size);
#endif
