#ifndef SPARKLIFE_TLS_H
#define SPARKLIFE_TLS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define PET_TLS_HOST "api.deepseek.com"

bool pet_tls_random(void *out, size_t length);
bool pet_tls_connect(bool (*interrupted)(void));
bool pet_tls_alive(void);
bool pet_tls_write(const void *data, size_t length);
bool pet_tls_flush(void);
int pet_tls_read(void *data, size_t length);
void pet_tls_close(void);
int pet_tls_error(void);
uint64_t pet_tls_utc_seconds(void);
bool pet_tls_probe(void);

#endif
