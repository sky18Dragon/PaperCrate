#include "mini_json.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

static const char *find_json_value(const char *json, const char *key)
{
    if (!json || !key) return NULL;
    size_t klen = strlen(key);
    const char *p = json;

    while (*p) {
        if (*p == '"') {
            p++;
            const char *start = p;
            while (*p && *p != '"') {
                if (*p == '\\' && *(p + 1)) p += 2;
                else p++;
            }
            size_t len = (size_t)(p - start);
            if (*p == '"') p++;
            while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
            if (*p == ':') {
                p++;
                if (len == klen && strncmp(start, key, klen) == 0) {
                    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
                    return p;
                }
            }
        } else {
            p++;
        }
    }
    return NULL;
}

bool mini_json_get_int(const char *json, const char *key, int *out)
{
    const char *v = find_json_value(json, key);
    if (!v || !out) return false;
    if (*v != '-' && !isdigit((unsigned char)*v)) return false;
    char *end = NULL;
    long val = strtol(v, &end, 10);
    if (end == v) return false;
    *out = (int)val;
    return true;
}

bool mini_json_get_bool(const char *json, const char *key, bool *out)
{
    const char *v = find_json_value(json, key);
    if (!v || !out) return false;
    if (strncmp(v, "true", 4) == 0) {
        *out = true;
        return true;
    }
    if (strncmp(v, "false", 5) == 0) {
        *out = false;
        return true;
    }
    return false;
}

bool mini_json_get_string(const char *json, const char *key, char *out, size_t out_cap)
{
    const char *v = find_json_value(json, key);
    if (!v || !out || out_cap == 0 || *v != '"') return false;
    v++;
    size_t i = 0;
    while (*v && *v != '"') {
        char ch = *v++;
        if (ch == '\\' && *v) {
            char esc = *v++;
            if (esc == 'n') ch = '\n';
            else if (esc == 'r') ch = '\r';
            else if (esc == 't') ch = '\t';
            else ch = esc;
        }
        if (i + 1 < out_cap) {
            out[i++] = ch;
        }
    }
    out[i] = '\0';
    return (*v == '"');
}

bool mini_json_array_contains_string(const char *json, const char *key, const char *needle)
{
    if (!json || !key || !needle) return false;
    const char *v = find_json_value(json, key);
    if (!v || *v != '[') return false;
    size_t nlen = strlen(needle);
    const char *p = v + 1;
    while (*p && *p != ']') {
        if (*p == '"') {
            p++;
            const char *start = p;
            while (*p && *p != '"') {
                if (*p == '\\' && *(p + 1)) p += 2;
                else p++;
            }
            size_t len = (size_t)(p - start);
            if (*p == '"') {
                if (len == nlen && strncmp(start, needle, nlen) == 0) {
                    return true;
                }
                p++;
            }
        } else {
            p++;
        }
    }
    return false;
}

static int hex_val(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

void mini_url_decode(const char *src, char *dst, size_t dst_cap)
{
    if (!dst || dst_cap == 0) return;
    if (!src) {
        dst[0] = '\0';
        return;
    }
    size_t i = 0;
    while (*src && i + 1 < dst_cap) {
        if (*src == '+') {
            dst[i++] = ' ';
            src++;
        } else if (*src == '%' && src[1] && src[2]) {
            int hi = hex_val(src[1]);
            int lo = hex_val(src[2]);
            if (hi >= 0 && lo >= 0) {
                dst[i++] = (char)((hi << 4) | lo);
                src += 3;
            } else {
                dst[i++] = *src++;
            }
        } else {
            dst[i++] = *src++;
        }
    }
    dst[i] = '\0';
}
