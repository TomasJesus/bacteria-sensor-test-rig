/*
 * bl_parse.c - command input parser (see bl_parse.h).
 */
#include "bl_parse.h"

#include <string.h>

/* Every single-letter command in docs/PROTOCOL.md section 3. */
static const char LETTER_COMMANDS[] = "baoc+-rmgGstTxzZk?v";

bool bl_is_letter_command(char c)
{
    return c != '\0' && strchr(LETTER_COMMANDS, c) != NULL;
}

void bl_parser_init(bl_parser_t *p)
{
    p->len = 0;
    p->buf[0] = '\0';
    p->overflow = false;
}

static void set_error(bl_cmd_t *out, bl_parse_err_t err, const char *text)
{
    out->kind  = BL_CMD_ERROR;
    out->error = err;
    strncpy(out->text, text, BL_CMD_MAX);
    out->text[BL_CMD_MAX] = '\0';
}

/* Parse a complete multi-character line. Only "pb<n>" and "pa<n>" exist so far. */
static void parse_line(const char *line, bl_cmd_t *out)
{
    const char *digits;
    int value = 0;
    int count = 0;

    if (line[0] != 'p' || (line[1] != 'b' && line[1] != 'a')) {
        set_error(out, BL_PERR_UNKNOWN, line);
        return;
    }

    digits = line + 2;
    while (digits[count] >= '0' && digits[count] <= '9' && count < 4) {
        value = value * 10 + (digits[count] - '0');
        count++;
    }
    if (count == 0 || digits[count] != '\0' || value > 100) {
        set_error(out, BL_PERR_BAD_ARGUMENT, line);
        return;
    }

    out->kind  = BL_CMD_SET_DUTY;
    out->bank  = line[1];
    out->value = value;
    out->error = BL_PERR_NONE;
    strncpy(out->text, line, BL_CMD_MAX);
    out->text[BL_CMD_MAX] = '\0';
}

bool bl_parser_feed(bl_parser_t *p, char c, bl_cmd_t *out)
{
    if (c == '\n' || c == '\r') {
        bool have = false;
        if (p->overflow) {
            set_error(out, BL_PERR_TOO_LONG, p->buf);
            have = true;
        } else if (p->len > 0) {
            parse_line(p->buf, out);
            have = true;
        }
        bl_parser_init(p);
        return have;
    }

    if (p->overflow) {
        return false; /* drop the rest of an over-long line */
    }

    if (p->len == 0) {
        if (c == ' ') {
            return false;
        }
        if (bl_is_letter_command(c)) {
            out->kind    = BL_CMD_LETTER;
            out->letter  = c;
            out->error   = BL_PERR_NONE;
            out->text[0] = c;
            out->text[1] = '\0';
            return true;
        }
    }

    if (p->len >= BL_CMD_MAX) {
        p->overflow = true;
        return false;
    }
    p->buf[p->len++] = c;
    p->buf[p->len] = '\0';
    return false;
}
