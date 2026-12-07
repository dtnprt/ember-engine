#ifndef GEN3TEXT_H
#define GEN3TEXT_H
#include <stddef.h>
#include <stdint.h>

/* Decode a Gen-3 string (terminated by 0xFF or at most max_len bytes) to UTF-8.
 * Control codes become tags: {NAME}, \n, \p (paragraph), \l (scroll).
 * Returns the number of source bytes consumed including the terminator. */
size_t gen3_decode(const uint8_t *src, size_t max_len, char *out, size_t out_size);
/* Game strings <-> UTF-8 through a character map (code -> UTF-8, NULL = none). Control codes have pret's
   names: \n line break, \f new box (pret \p), \v scroll (pret \l), {PLAYER}, {STR_VAR_1}, {COLOR RED},
   {PAUSE 30}, {PLAY_SE 5}, {A_BUTTON}, {UP_ARROW_2}; battle strings (text_to_utf8_battle) {B_BUFF1} ...
   Anything else is written as {XX}. text_to_utf8 output always encodes back to the same bytes (else it falls
   back to {XX} for everything).
   text_from_utf8 writes a 0xFF-terminated string and returns its length. */
const char *const *gen3_charmap(void);
size_t text_to_utf8(const char *const map[256], const uint8_t *src, size_t n, char *out, size_t sz);
size_t text_to_utf8_battle(const char *const map[256], const uint8_t *src, size_t n, char *out, size_t sz);
int    text_from_utf8(const char *const map[256], const char *s, uint8_t *out, int max);
#endif
