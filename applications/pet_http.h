#ifndef SPARKLIFE_HTTP_H
#define SPARKLIFE_HTTP_H

#include <stdbool.h>
#include <stddef.h>

bool pet_http_request(const char *method, const char *path, const char *key,
                      const char *content_type, size_t length);
bool pet_http_response(void);
unsigned pet_http_status(void);
bool pet_http_keepalive(void);
bool pet_http_audio(void);
int pet_http_read(void *output, size_t length);

#endif
