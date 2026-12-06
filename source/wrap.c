#include "wrap.h"

#include "../third_party/libunibreak/linebreak.h"

#include <stdlib.h>
#include <string.h>

/* Where a line may end comes from libunibreak (Unicode line breaking, UAX #14): after spaces,
   hyphens and dashes in English; between the characters of Japanese and Chinese, but never
   before 。、」） and the like or after 「（ (kinsoku). Each line takes the last of those
   places at which it still fits; a run without one that is wider than the line is split
   between characters. Nothing is allocated for texts up to the size of an NVL page. */

#define FIXED_BREAKS 8448   /* > NVL_PAGE_MAX_BYTES: one entry per byte of the text */
#define MAX_CANDIDATES 256  /* places where one line may end; more never fit on a line */

static char fixed_breaks[FIXED_BREAKS];
static struct {
	size_t end;   /* the line's end (exclusive), without the spaces before the break */
	size_t next;  /* where the following line starts */
} candidates[MAX_CANDIDATES];

static size_t next_char(const char *text, size_t index)
{
	++index;
	while (((unsigned char)text[index] & 0xC0) == 0x80) {
		++index;
	}
	return index;
}

/* "zh-strict" when the text has Chinese, Japanese or Korean characters: curly quotes open and
   close as in CJK text, characters of ambiguous width break like ideographs, and ("strict") no
   line starts with a small kana or the long vowel mark. Plain Unicode rules otherwise. */
static const char *break_language(const char *text, size_t length)
{
	for (size_t i = 0; i < length; ++i) {
		unsigned char c = (unsigned char)text[i];
		if (c == 0xF0 && i + 1 < length && (unsigned char)text[i + 1] >= 0xA0) {
			return "zh-strict";   /* U+20000 and beyond: the CJK extensions */
		}
		if (c >= 0xE0 && i + 2 < length) {
			unsigned cp = ((c & 0x0Fu) << 12) | (((unsigned char)text[i + 1] & 0x3Fu) << 6)
				| ((unsigned char)text[i + 2] & 0x3Fu);
			if ((cp >= 0x2E80 && cp < 0xA000) || (cp >= 0xAC00 && cp < 0xD7B0)
				|| (cp >= 0xF900 && cp < 0xFB00) || (cp >= 0xFE30 && cp < 0xFE50)
				|| (cp >= 0xFF00 && cp < 0xFFF0)) {
				return "zh-strict";
			}
		}
	}
	return NULL;
}

/* Whether the character text[index..after) is a line break (LF, CR, VT, FF, NEL, LS, PS). */
static int is_line_break(const char *text, size_t index, size_t after)
{
	const unsigned char *c = (const unsigned char *)text + index;
	switch (after - index) {
	case 1: return *c == '\n' || *c == '\r' || *c == '\v' || *c == '\f';
	case 2: return c[0] == 0xC2 && c[1] == 0x85;
	case 3: return c[0] == 0xE2 && c[1] == 0x80 && (c[2] == 0xA8 || c[2] == 0xA9);
	default: return 0;
	}
}

/* The places from `start` where its line may end, up to and including the first mandatory
   one (a line break or the end of the text). Returns how many. */
static int find_candidates(const char *text, size_t length, const char *breaks, size_t start)
{
	int n = 0;
	for (size_t index = start; index < length && n < MAX_CANDIDATES;) {
		size_t after = next_char(text, index);
		if (after > length) after = length;
		if (is_line_break(text, index, after)) {
			size_t end = index;
			if (text[index] == '\r' && text[after] == '\n') ++after;   /* CR LF: one break */
			while (end > start && text[end - 1] == ' ') --end;
			candidates[n].end = end;
			candidates[n].next = after;
			return n + 1;
		}
		if (after >= length) {
			/* the end of the text: with its trailing spaces if they fit, else without */
			size_t end = length;
			while (end > start && text[end - 1] == ' ') --end;
			if (end < length && n + 1 < MAX_CANDIDATES) {
				candidates[n].end = end;
				candidates[n].next = length;
				++n;
			}
			candidates[n].end = length;
			candidates[n].next = length;
			return n + 1;
		}
		if (breaks[after - 1] == LINEBREAK_ALLOWBREAK || breaks[after - 1] == LINEBREAK_MUSTBREAK) {
			size_t end = after;
			while (end > start && text[end - 1] == ' ') --end;
			candidates[n].end = end;
			candidates[n].next = after;
			++n;
		}
		index = after;
	}
	return n;
}

static int wrap_lines(const char *text, float width, WrapMeasure measure, void *user,
	unsigned short *starts, unsigned short *ends, int capacity, int combine_last)
{
	size_t length = strlen(text);
	size_t pos = 0;
	int count = 0;
	if (length == 0) {
		return 0;
	}
	char *breaks = fixed_breaks;
	if (length > sizeof(fixed_breaks)) {
		breaks = malloc(length);
		if (breaks == NULL) {
			return 0;
		}
	}
	set_linebreaks_utf8((const utf8_t *)text, length, break_language(text, length), breaks);

	while (pos < length && count < capacity) {
		size_t start = pos;
		while (text[start] == ' ') {
			++start;
		}
		if (start >= length) {
			break;
		}
		size_t end, next;

		if (combine_last && count == capacity - 1) {
			end = next = length;
		} else {
			int n = find_candidates(text, length, breaks, start);
			if (n == 0) {   /* cannot happen: the end of the text is always one */
				end = next = length;
			} else if (measure(text + start, candidates[0].end - start, user) > width) {
				/* a run too wide for the line: as many of its characters as fit (at least one) */
				size_t run_end = candidates[0].end, last = start;
				for (size_t index = start; index < run_end;) {
					size_t following = next_char(text, index);
					if (last > start && measure(text + start, following - start, user) > width) {
						break;
					}
					last = following;
					index = following;
				}
				end = next = last;
			} else {
				/* the last candidate that fits (widths grow with the line): look ahead
				   1, 2, 4... candidates, then bisect, so a line of CJK text, where every
				   character is a candidate, takes a few measurements instead of one each */
				int fits = 0, beyond = n, step = 1;
				while (fits + step < n) {
					if (measure(text + start, candidates[fits + step].end - start, user) <= width) {
						fits += step;
						step *= 2;
					} else {
						beyond = fits + step;
						break;
					}
				}
				while (beyond - fits > 1) {
					int middle = fits + (beyond - fits) / 2;
					if (measure(text + start, candidates[middle].end - start, user) <= width) {
						fits = middle;
					} else {
						beyond = middle;
					}
				}
				end = candidates[fits].end;
				next = candidates[fits].next;
			}
		}

		starts[count] = (unsigned short)start;
		ends[count] = (unsigned short)end;
		++count;
		pos = next;
	}
	if (breaks != fixed_breaks) {
		free(breaks);
	}
	return count;
}

void wrap_text(const char *text, float width, WrapMeasure measure, void *user, WrapLayout *out)
{
	out->count = wrap_lines(text, width, measure, user, out->start, out->end, WRAP_MAX_LINES, 1);
}

int wrap_text_lines(const char *text, float width, WrapMeasure measure, void *user,
	unsigned short *starts, unsigned short *ends, int capacity)
{
	return wrap_lines(text, width, measure, user, starts, ends, capacity, 0);
}

void wrap_indicator_position(const char *text, float width, float indicator_width, float gap,
	WrapMeasure measure, void *user, const unsigned short *starts, const unsigned short *ends,
	int count, float *x, int *line)
{
	*x = 0.0f;
	*line = count > 0 ? count - 1 : 0;
	if (count <= 0) {
		return;
	}
	*x = measure(text + starts[count - 1], ends[count - 1] - starts[count - 1], user) + gap;
	if (*x + indicator_width > width) {
		*x = 0.0f;
		++*line;
	}
}
