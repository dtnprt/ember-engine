#ifndef SHA1_H
#define SHA1_H
#include <stddef.h>
#include <stdint.h>
/* out: 40 hex chars + NUL */
void sha1_hex(const uint8_t *data, size_t len, char out[41]);
#endif
