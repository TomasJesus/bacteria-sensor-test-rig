/*
 * bl_json.h - tiny JSON line writer for the bench protocol.
 *
 * BENCH ONLY. Plain C. Builds one complete line in a buffer, so a JSON line is always written
 * in one go and nothing can end up in the middle of it.
 *
 *   bl_json_t j;
 *   bl_json_begin(&j, "state");          // {"t":"state"
 *   bl_json_int(&j, "fs", 18000);        // ,"fs":18000
 *   bl_json_end(&j);                     // }\n
 *   write(j.buf, j.len);
 */
#ifndef BL_JSON_H
#define BL_JSON_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define BL_LINE_MAX 1536 /* protocol limit, including the final '\n' */

typedef struct {
    char   buf[BL_LINE_MAX + 1];
    size_t len;
    bool   need_comma;
    bool   overflow; /* line did not fit; it is cut short and must not be sent */
} bl_json_t;

void bl_json_begin(bl_json_t *j, const char *type);
void bl_json_end(bl_json_t *j);

void bl_json_int(bl_json_t *j, const char *key, long value);
void bl_json_bool(bl_json_t *j, const char *key, bool value);
void bl_json_str(bl_json_t *j, const char *key, const char *value); /* escaped */
void bl_json_u16_array(bl_json_t *j, const char *key, const uint16_t *v, int n);
void bl_json_u8_array(bl_json_t *j, const char *key, const uint8_t *v, int n);
void bl_json_i32_array(bl_json_t *j, const char *key, const int32_t *v, int n);
void bl_json_i16_array(bl_json_t *j, const char *key, const int16_t *v, int n);

/* Array built item by item: bl_json_arr_begin(&j, "gains"); bl_json_arr_str(&j, "1x"); ...
   bl_json_arr_end(&j); */
void bl_json_arr_begin(bl_json_t *j, const char *key);
void bl_json_arr_str(bl_json_t *j, const char *value);
void bl_json_arr_int(bl_json_t *j, long value);
void bl_json_arr_end(bl_json_t *j);

/* Nested object: bl_json_obj_begin(&j, "duty"); ...; bl_json_obj_end(&j); */
void bl_json_obj_begin(bl_json_t *j, const char *key);
void bl_json_obj_end(bl_json_t *j);

#ifdef __cplusplus
}
#endif

#endif /* BL_JSON_H */
