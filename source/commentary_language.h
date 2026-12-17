#ifndef PESNX_COMMENTARY_LANGUAGE_H
#define PESNX_COMMENTARY_LANGUAGE_H

#include <stdint.h>

/* Once at startup, before the first CRI binder. Returns whether the pair
 * can be selected. The active language remains fixed until process exit. */
int commentary_init(const char *roster, int request_arabic);
int commentary_arabic_active(void);
const char *commentary_read_path(const char *path);
const char *commentary_bank_language(const char *name, const void *data, uint32_t size);
int commentary_plain_header(const void *first, int64_t n, const void *second, int64_t m);

#endif
