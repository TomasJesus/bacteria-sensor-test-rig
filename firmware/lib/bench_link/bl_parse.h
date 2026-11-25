/*
 * bl_parse.h - command input parser for the bench protocol (docs/PROTOCOL.md section 3.1).
 *
 * BENCH ONLY. Plain C, no hardware. Feed it one character at a time.
 *   - With an empty buffer, a single-letter command is returned at once (not stored).
 *   - Anything else is collected until '\n' or '\r', then parsed as a multi-character command.
 */
#ifndef BL_PARSE_H
#define BL_PARSE_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define BL_CMD_MAX 32 /* longest accepted command line, in characters */

typedef enum {
    BL_CMD_LETTER,   /* single-letter command in .letter */
    BL_CMD_SET_DUTY, /* pb<n> / pa<n>: .bank is 'b' or 'a', .value 0..100 */
    BL_CMD_ERROR     /* .error says why */
} bl_cmd_kind_t;

typedef enum {
    BL_PERR_NONE = 0,
    BL_PERR_UNKNOWN,      /* unknown_command */
    BL_PERR_BAD_ARGUMENT, /* bad_argument */
    BL_PERR_TOO_LONG      /* line_too_long */
} bl_parse_err_t;

typedef struct {
    bl_cmd_kind_t  kind;
    char           letter;
    char           bank;
    int            value;
    bl_parse_err_t error;
    char           text[BL_CMD_MAX + 1]; /* the command as received (for error messages) */
} bl_cmd_t;

typedef struct {
    char    buf[BL_CMD_MAX + 1];
    uint8_t len;
    bool    overflow;
} bl_parser_t;

void bl_parser_init(bl_parser_t *p);

/* Returns true when *out holds a command (or a parse error) to handle. */
bool bl_parser_feed(bl_parser_t *p, char c, bl_cmd_t *out);

/* True for characters that are complete commands on their own. */
bool bl_is_letter_command(char c);

#ifdef __cplusplus
}
#endif

#endif /* BL_PARSE_H */
