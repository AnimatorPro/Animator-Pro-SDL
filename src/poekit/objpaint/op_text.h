/* op_text.h - objpaint.poe: line and token scanning for the OBJ and MTL
 * parsers.  Everything works on [p, end) ranges of a buffer that is never
 * read past end; numbers are parsed here rather than with strtod, which
 * follows the C locale. */
#ifndef OP_TEXT_H
#define OP_TEXT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Lines of a buffer.  A line ends at "\n", "\r\n" or a lone "\r". */
typedef struct {
	const char* data;
	size_t size;
	size_t pos;
	uint32_t line_no; /* 1-based number of the line last returned */
} OpLines;

void op_lines_init(OpLines* it, const char* data, size_t size);

/* The next line, without its terminator.  false at the end of the buffer. */
bool op_lines_next(OpLines* it, const char** start, const char** end);

static inline bool op_is_space(char c)
{
	return c == ' ' || c == '\t' || c == '\v' || c == '\f';
}

const char* op_skip_space(const char* p, const char* end);
const char* op_token_end(const char* p, const char* end);

/* Trim spaces off both ends of [*p, *end). */
void op_trim(const char** p, const char** end);

/* [p, end) equals kw; op_word_ieq ignores ASCII case. */
bool op_word_eq(const char* p, const char* end, const char* kw);
bool op_word_ieq(const char* p, const char* end, const char* kw);

/* A decimal number ("-1", "0.5", ".5e-3", "1e10") starting at *pp.  On
 * success *pp is just past it; false (and *pp unchanged) for anything that is
 * not one, or whose value does not fit a finite float. */
bool op_parse_float(const char** pp, const char* end, float* out);

/* A whole token [p, token end) that is one number. */
bool op_parse_float_token(const char** pp, const char* end, float* out);

/* An optionally signed decimal integer starting at *pp, which must lie within
 * +-2^31; *pp is left just past it. */
bool op_parse_int(const char** pp, const char* end, long long* out);

/* malloc'd NUL-terminated copy of [p, end). */
char* op_strndup(const char* p, const char* end);

#endif /* OP_TEXT_H */
