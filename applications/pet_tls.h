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

/* A second authenticated link, backed by the unused full-record area. */
typedef struct PetTlsLink PetTlsLink;
PetTlsLink *pet_tls_speech_connect(bool (*interrupted)(void));
bool pet_tls_link_write(PetTlsLink *link, const void *data, size_t length);
bool pet_tls_link_flush(PetTlsLink *link);
int pet_tls_link_read(PetTlsLink *link, void *data, size_t length);
int pet_tls_link_read_now(PetTlsLink *link, void *data, size_t length);
void pet_tls_link_opened(PetTlsLink *link);
void pet_tls_link_set_cancel(PetTlsLink *link, bool (*interrupted)(void));
int pet_tls_link_error(const PetTlsLink *link);
void pet_tls_link_close(PetTlsLink *link);
bool pet_tls_record_limit_error(void);
void pet_tls_use_full_records(void);

#endif
