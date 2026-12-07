#ifndef ZIP_H
#define ZIP_H
/* ZIP archives (stored or deflated entries, no ZIP64): game packs are .ember files in this format. */
#include <stddef.h>
#include <stdint.h>

typedef struct Zip Zip;
Zip     *zip_open(const char *path);                  /* NULL if missing or not a ZIP */
void     zip_close(Zip *z);
uint8_t *zip_read(Zip *z, const char *name, size_t *len);   /* malloc'd contents, NULL if missing/broken */
int      zip_count(const Zip *z);
const char *zip_name(const Zip *z, int i);

typedef struct ZipWriter ZipWriter;
ZipWriter *zip_create(const char *path);
int        zip_add(ZipWriter *w, const char *name, const uint8_t *data, size_t len);   /* deflated if smaller */
int        zip_copy(ZipWriter *w, Zip *z, const char *name);   /* an entry of z as it is (not recompressed) */
int        zip_finish(ZipWriter *w);                  /* writes the directory and closes; 0 on success */
#endif
