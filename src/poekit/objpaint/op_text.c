/* op_text.c - objpaint.poe: line and token scanning.  See op_text.h. */
#include "op_text.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

void op_lines_init(OpLines* it, const char* data, size_t size)
{
	it->data = data;
	it->size = data != NULL ? size : 0;
	it->pos = 0;
	it->line_no = 0;
}

bool op_lines_next(OpLines* it, const char** start, const char** end)
{
	size_t i = it->pos;

	if (i >= it->size) {
		return false;
	}
	while (i < it->size && it->data[i] != '\n' && it->data[i] != '\r') {
		i++;
	}
	*start = it->data + it->pos;
	*end = it->data + i;
	if (i < it->size && it->data[i] == '\r') {
		i++;
		if (i < it->size && it->data[i] == '\n') {
			i++;
		}
	} else if (i < it->size) {
		i++;
	}
	it->pos = i;
	it->line_no++;
	return true;
}

const char* op_skip_space(const char* p, const char* end)
{
	while (p < end && op_is_space(*p)) {
		p++;
	}
	return p;
}

const char* op_token_end(const char* p, const char* end)
{
	while (p < end && !op_is_space(*p)) {
		p++;
	}
	return p;
}

void op_trim(const char** p, const char** end)
{
	const char* a = *p;
	const char* b = *end;

	while (a < b && op_is_space(*a)) {
		a++;
	}
	while (b > a && op_is_space(b[-1])) {
		b--;
	}
	*p = a;
	*end = b;
}

bool op_word_eq(const char* p, const char* end, const char* kw)
{
	size_t n = strlen(kw);

	return (size_t)(end - p) == n && memcmp(p, kw, n) == 0;
}

static int lower_ascii(int c)
{
	return (c >= 'A' && c <= 'Z') ? c - 'A' + 'a' : c;
}

bool op_word_ieq(const char* p, const char* end, const char* kw)
{
	size_t n = strlen(kw);
	size_t i;

	if ((size_t)(end - p) != n) {
		return false;
	}
	for (i = 0; i < n; i++) {
		if (lower_ascii((unsigned char)p[i]) != lower_ascii((unsigned char)kw[i])) {
			return false;
		}
	}
	return true;
}

static bool is_digit(char c)
{
	return c >= '0' && c <= '9';
}

bool op_parse_float(const char** pp, const char* end, float* out)
{
	const char* p = *pp;
	bool neg = false;
	double mant = 0.0;
	int digits = 0;   /* significant digits taken into mant */
	int exp10 = 0;    /* decimal exponent applied to mant */
	bool any = false; /* at least one digit seen */
	double v;

	if (p < end && (*p == '+' || *p == '-')) {
		neg = *p == '-';
		p++;
	}
	while (p < end && is_digit(*p)) {
		if (digits < 18) {
			mant = mant * 10.0 + (*p - '0');
			if (mant != 0.0) {
				digits++;
			}
		} else {
			exp10++;
		}
		any = true;
		p++;
	}
	if (p < end && *p == '.') {
		p++;
		while (p < end && is_digit(*p)) {
			if (digits < 18) {
				mant = mant * 10.0 + (*p - '0');
				if (mant != 0.0) {
					digits++;
				}
				exp10--;
			}
			any = true;
			p++;
		}
	}
	if (!any) {
		return false;
	}
	if (p < end && (*p == 'e' || *p == 'E')) {
		const char* q = p + 1;
		bool eneg = false;
		int e = 0;
		bool edig = false;

		if (q < end && (*q == '+' || *q == '-')) {
			eneg = *q == '-';
			q++;
		}
		while (q < end && is_digit(*q)) {
			if (e < 10000) {
				e = e * 10 + (*q - '0');
			}
			edig = true;
			q++;
		}
		if (!edig) {
			return false;
		}
		exp10 += eneg ? -e : e;
		p = q;
	}
	if (mant == 0.0) {
		v = 0.0;
	} else if (exp10 < -400) {
		v = 0.0;
	} else if (exp10 > 400) {
		return false;
	} else {
		v = mant * pow(10.0, (double)exp10);
	}
	if (!isfinite(v) || fabs(v) > 3.4e38) {
		return false;
	}
	*out = (float)(neg ? -v : v);
	*pp = p;
	return true;
}

bool op_parse_float_token(const char** pp, const char* end, float* out)
{
	const char* p = op_skip_space(*pp, end);
	float v;

	if (!op_parse_float(&p, end, &v) || (p < end && !op_is_space(*p))) {
		return false;
	}
	*out = v;
	*pp = p;
	return true;
}

bool op_parse_int(const char** pp, const char* end, long long* out)
{
	const char* p = *pp;
	bool neg = false;
	long long v = 0;
	bool any = false;

	if (p < end && (*p == '+' || *p == '-')) {
		neg = *p == '-';
		p++;
	}
	while (p < end && is_digit(*p)) {
		v = v * 10 + (*p - '0');
		if (v > 2147483648LL) {
			return false;
		}
		any = true;
		p++;
	}
	if (!any) {
		return false;
	}
	*out = neg ? -v : v;
	*pp = p;
	return true;
}

char* op_strndup(const char* p, const char* end)
{
	size_t n = (size_t)(end - p);
	char* s = (char*)malloc(n + 1);

	if (s != NULL) {
		memcpy(s, p, n);
		s[n] = '\0';
	}
	return s;
}
