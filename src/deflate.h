#ifndef DEFLATE_H
#define DEFLATE_H
/* Deflate (RFC 1951) and CRC-32, for PNG and ZIP: no zlib needed. */
#include <stddef.h>
#include <stdint.h>
void     crc32_init(void);
uint32_t crc32_update(uint32_t crc, const uint8_t *p, size_t n);   /* start with 0xFFFFFFFF, end with ^ 0xFFFFFFFF */
uint32_t crc32_of(const uint8_t *p, size_t n);
/* raw deflate streams; 0 on success, *out is malloc'd */
int inflate_raw(const uint8_t *p, size_t n, uint8_t **out, size_t *olen);
int deflate_raw(const uint8_t *p, size_t n, uint8_t **out, size_t *olen);
/* zlib wrapper (PNG): 2-byte header, deflate stream, Adler-32 */
int inflate_zlib(const uint8_t *p, size_t n, uint8_t **out, size_t *olen);
int deflate_zlib(const uint8_t *p, size_t n, uint8_t **out, size_t *olen);
#endif
