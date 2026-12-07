#ifndef GEN3TEXT_H
#define GEN3TEXT_H
#include <stddef.h>
#include <stdint.h>

/* Decode a Gen-3 string (terminated by 0xFF or at most max_len bytes) to UTF-8.
 * Control codes become tags: {NAME}, \n, \p (paragraph), \l (scroll).
 * Returns the number of source bytes consumed including the terminator. */
size_t gen3_decode(const uint8_t *src, size_t max_len, char *out, size_t out_size);
/* Plain strings (names, labels) <-> UTF-8 through a character map (code -> UTF-8, NULL = none). Codes
   without a unique mapping are written as {XX}, a line break (0xFE) as \n; text_to_utf8 output always encodes back to the same bytes.
   text_from_utf8 writes a 0xFF-terminated string and returns its length. */
const char *const *gen3_charmap(void);
size_t text_to_utf8(const char *const map[256], const uint8_t *src, size_t n, char *out, size_t sz);
int    text_from_utf8(const char *const map[256], const char *s, uint8_t *out, int max);
#endif
