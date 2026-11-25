/*
 * bl_json.c - tiny JSON line writer (see bl_json.h).
 */
#include "bl_json.h"

#include <stdio.h>
#include <string.h>

/* Room kept free for the closing "}\n". */
#define RESERVE 2

static void put(bl_json_t *j, const char *s, size_t n)
{
    if (j->overflow) return;
    if (j->len + n > BL_LINE_MAX - RESERVE) {
        j->overflow = true;
        return;
    }
    memcpy(j->buf + j->len, s, n);
    j->len += n;
    j->buf[j->len] = '\0';
}

static void puts_(bl_json_t *j, const char *s)
{
    put(j, s, strlen(s));
}

static void put_long(bl_json_t *j, long v)
{
    char tmp[16];
    int n = snprintf(tmp, sizeof(tmp), "%ld", v);
    if (n > 0) put(j, tmp, (size_t)n);
}

/* Writes ,"key": (the comma only when needed). */
static void put_key(bl_json_t *j, const char *key)
{
    if (j->need_comma) puts_(j, ",");
    puts_(j, "\"");
    puts_(j, key);
    puts_(j, "\":");
    j->need_comma = true;
}

void bl_json_begin(bl_json_t *j, const char *type)
{
    j->len = 0;
    j->buf[0] = '\0';
    j->overflow = false;
    j->need_comma = false;
    puts_(j, "{");
    bl_json_str(j, "t", type);
}

void bl_json_end(bl_json_t *j)
{
    /* RESERVE guarantees this fits. */
    memcpy(j->buf + j->len, "}\n", 3);
    j->len += 2;
}

void bl_json_int(bl_json_t *j, const char *key, long value)
{
    put_key(j, key);
    put_long(j, value);
}

void bl_json_bool(bl_json_t *j, const char *key, bool value)
{
    put_key(j, key);
    puts_(j, value ? "true" : "false");
}

/* "value", escaped, plain printable ASCII only. */
static void put_quoted(bl_json_t *j, const char *value)
{
    const char *p;
    puts_(j, "\"");
    for (p = value; *p != '\0'; p++) {
        char c = *p;
        if (c == '"' || c == '\\') {
            char esc[2];
            esc[0] = '\\';
            esc[1] = c;
            put(j, esc, 2);
        } else if ((unsigned char)c < 0x20 || (unsigned char)c > 0x7e) {
            put(j, "?", 1); /* keep the line plain printable ASCII */
        } else {
            put(j, &c, 1);
        }
    }
    puts_(j, "\"");
}

void bl_json_str(bl_json_t *j, const char *key, const char *value)
{
    put_key(j, key);
    put_quoted(j, value);
}

void bl_json_u16_array(bl_json_t *j, const char *key, const uint16_t *v, int n)
{
    int i;
    put_key(j, key);
    puts_(j, "[");
    for (i = 0; i < n; i++) {
        if (i > 0) puts_(j, ",");
        put_long(j, (long)v[i]);
    }
    puts_(j, "]");
}

void bl_json_u8_array(bl_json_t *j, const char *key, const uint8_t *v, int n)
{
    int i;
    put_key(j, key);
    puts_(j, "[");
    for (i = 0; i < n; i++) {
        if (i > 0) puts_(j, ",");
        put_long(j, (long)v[i]);
    }
    puts_(j, "]");
}

void bl_json_i32_array(bl_json_t *j, const char *key, const int32_t *v, int n)
{
    int i;
    put_key(j, key);
    puts_(j, "[");
    for (i = 0; i < n; i++) {
        if (i > 0) puts_(j, ",");
        put_long(j, (long)v[i]);
    }
    puts_(j, "]");
}

void bl_json_i16_array(bl_json_t *j, const char *key, const int16_t *v, int n)
{
    int i;
    put_key(j, key);
    puts_(j, "[");
    for (i = 0; i < n; i++) {
        if (i > 0) puts_(j, ",");
        put_long(j, (long)v[i]);
    }
    puts_(j, "]");
}

void bl_json_arr_begin(bl_json_t *j, const char *key)
{
    put_key(j, key);
    puts_(j, "[");
    j->need_comma = false;
}

void bl_json_arr_str(bl_json_t *j, const char *value)
{
    if (j->need_comma) puts_(j, ",");
    put_quoted(j, value);
    j->need_comma = true;
}

void bl_json_arr_int(bl_json_t *j, long value)
{
    if (j->need_comma) puts_(j, ",");
    put_long(j, value);
    j->need_comma = true;
}

void bl_json_arr_end(bl_json_t *j)
{
    puts_(j, "]");
    j->need_comma = true;
}

void bl_json_obj_begin(bl_json_t *j, const char *key)
{
    put_key(j, key);
    puts_(j, "{");
    j->need_comma = false;
}

void bl_json_obj_end(bl_json_t *j)
{
    puts_(j, "}");
    j->need_comma = true;
}
