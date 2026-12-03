#pragma once

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

bool mini_json_get_int(const char *json, const char *key, int *out);
bool mini_json_get_bool(const char *json, const char *key, bool *out);
bool mini_json_get_string(const char *json, const char *key, char *out, size_t out_cap);
void mini_url_decode(const char *src, char *dst, size_t dst_cap);

#ifdef __cplusplus
}
#endif
