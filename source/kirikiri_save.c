/* KiriKiri save folders for save sync: see kirikiri_save.h. */
#include "kirikiri_save.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <dirent.h>
#include <sys/stat.h>

#include "stb_image.h"   /* stbi_zlib_decode_buffer (the implementation is in main.c) */
#include "xp3.h"

/* ---------- the tree ---------- */

TjsValue *tjs_new(TjsType type)
{
	TjsValue *value = calloc(1, sizeof(*value));
	if (value != NULL) {
		value->type = type;
		value->is_const = type == TJS_ARRAY || type == TJS_DICT;
	}
	return value;
}

static char *copy_text(const char *text, size_t length)
{
	char *out = malloc(length + 1);
	if (out != NULL) {
		memcpy(out, text, length);
		out[length] = '\0';
	}
	return out;
}

TjsValue *tjs_new_number(double number)
{
	TjsValue *value = tjs_new(TJS_NUMBER);
	if (value == NULL) return NULL;
	char text[64];
	if (number == (double)(long long)number && number > -9e18 && number < 9e18) {
		snprintf(text, sizeof(text), "%lld", (long long)number);
	} else {
		snprintf(text, sizeof(text), "%a", number);
	}
	value->number = number;
	value->text = copy_text(text, strlen(text));
	return value;
}

TjsValue *tjs_new_string(const char *text)
{
	TjsValue *value = tjs_new(TJS_STRING);
	if (value != NULL) value->text = copy_text(text, strlen(text));
	return value;
}

void tjs_free(TjsValue *value)
{
	if (value == NULL) return;
	for (int i = 0; i < value->count; ++i) {
		if (value->keys != NULL) free(value->keys[i]);
		tjs_free(value->items[i]);
	}
	free(value->keys);
	free(value->items);
	free(value->text);
	free(value);
}

void tjs_append(TjsValue *container, const char *key, TjsValue *value)
{
	if (container == NULL || value == NULL) {
		tjs_free(value);
		return;
	}
	if (container->count == container->cap) {
		int cap = container->cap ? container->cap * 2 : 8;
		TjsValue **items = realloc(container->items, (size_t)cap * sizeof(*items));
		if (items == NULL) {
			tjs_free(value);
			return;
		}
		container->items = items;
		if (container->type == TJS_DICT) {
			char **keys = realloc(container->keys, (size_t)cap * sizeof(*keys));
			if (keys == NULL) {
				tjs_free(value);
				return;
			}
			container->keys = keys;
		}
		container->cap = cap;
	}
	if (container->type == TJS_DICT) container->keys[container->count] = copy_text(key, strlen(key));
	container->items[container->count++] = value;
}

TjsValue *tjs_copy(const TjsValue *value)
{
	if (value == NULL) return NULL;
	TjsValue *out = tjs_new(value->type);
	if (out == NULL) return NULL;
	out->is_const = value->is_const;
	out->number = value->number;
	if (value->text != NULL) out->text = copy_text(value->text, strlen(value->text));
	for (int i = 0; i < value->count; ++i) {
		tjs_append(out, value->keys != NULL ? value->keys[i] : "", tjs_copy(value->items[i]));
	}
	return out;
}

static int key_index(const TjsValue *dict, const char *key)
{
	if (dict == NULL || dict->type != TJS_DICT) return -1;
	for (int i = 0; i < dict->count; ++i) {
		if (!strcmp(dict->keys[i], key)) return i;
	}
	return -1;
}

TjsValue *tjs_get(const TjsValue *dict, const char *key)
{
	int at = key_index(dict, key);
	return at >= 0 ? dict->items[at] : NULL;
}

void tjs_set(TjsValue *dict, const char *key, TjsValue *value)
{
	int at = key_index(dict, key);
	if (at >= 0) {
		tjs_free(dict->items[at]);
		dict->items[at] = value;
	} else {
		tjs_append(dict, key, value);
	}
}

TjsValue *tjs_path(const TjsValue *value, const char *path)
{
	char part[256];
	while (value != NULL && *path) {
		size_t length = strcspn(path, ".");
		if (length >= sizeof(part)) return NULL;
		memcpy(part, path, length);
		part[length] = '\0';
		path += length + (path[length] == '.');
		if (value->type == TJS_ARRAY) {
			char *end;
			long index = strtol(part, &end, 10);
			value = *end == '\0' && index >= 0 && index < value->count ? value->items[index] : NULL;
		} else {
			value = tjs_get(value, part);
		}
	}
	return (TjsValue *)value;
}

const char *tjs_string_at(const TjsValue *value, const char *path)
{
	const TjsValue *found = tjs_path(value, path);
	return found != NULL && found->type == TJS_STRING ? found->text : NULL;
}

int tjs_number_at(const TjsValue *value, const char *path, double *out)
{
	const TjsValue *found = tjs_path(value, path);
	if (found == NULL || found->type != TJS_NUMBER) return 0;
	*out = found->number;
	return 1;
}

/* ---------- reading ---------- */

static const char *skip_space(const char *p)
{
	for (;;) {
		while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') ++p;
		if (p[0] == '/' && p[1] == '*') {
			const char *end = strstr(p + 2, "*/");
			p = end != NULL ? end + 2 : p + strlen(p);
		} else if (p[0] == '/' && p[1] == '/') {
			while (*p && *p != '\n') ++p;
		} else {
			return p;
		}
	}
}

static void put_utf8(char **o, unsigned c)
{
	char *out = *o;
	if (c < 0x80) {
		*out++ = (char)c;
	} else if (c < 0x800) {
		*out++ = (char)(0xC0 | c >> 6);
		*out++ = (char)(0x80 | (c & 0x3F));
	} else if (c < 0x10000) {
		*out++ = (char)(0xE0 | c >> 12);
		*out++ = (char)(0x80 | ((c >> 6) & 0x3F));
		*out++ = (char)(0x80 | (c & 0x3F));
	} else {
		*out++ = (char)(0xF0 | c >> 18);
		*out++ = (char)(0x80 | ((c >> 12) & 0x3F));
		*out++ = (char)(0x80 | ((c >> 6) & 0x3F));
		*out++ = (char)(0x80 | (c & 0x3F));
	}
	*o = out;
}

/* A quoted string at p: its text unescaped into *out (malloc'd); returns the end, or NULL. */
static const char *parse_string(const char *p, char **out)
{
	char quote = *p++;
	const char *start = p;
	while (*p && *p != quote) p += p[0] == '\\' && p[1] ? 2 : 1;
	if (*p != quote) return NULL;
	char *text = malloc((size_t)(p - start) * 2 + 1), *o = text;
	if (text == NULL) return NULL;
	for (const char *s = start; s < p; ++s) {
		if (*s != '\\') {
			*o++ = *s;
			continue;
		}
		char c = *++s;
		switch (c) {
		case 'n': *o++ = '\n'; break;
		case 't': *o++ = '\t'; break;
		case 'r': *o++ = '\r'; break;
		case 'a': *o++ = '\a'; break;
		case 'b': *o++ = '\b'; break;
		case 'f': *o++ = '\f'; break;
		case 'v': *o++ = '\v'; break;
		case '0': *o++ = '\0'; break;
		case 'x': case 'X': {
			unsigned code = 0;
			int digits = 0;
			while (s + 1 < p && isxdigit((unsigned char)s[1]) && digits < 6) {
				++s;
				code = code * 16 + (unsigned)(isdigit((unsigned char)*s) ? *s - '0' : (tolower((unsigned char)*s) - 'a' + 10));
				++digits;
			}
			put_utf8(&o, code);
			break;
		}
		default: *o++ = c; break;
		}
	}
	*o = '\0';
	*out = text;
	return p + 1;
}

static const char *parse_value(const char *p, TjsValue **out, int depth);

static const char *parse_container(const char *p, TjsValue *container, int depth)
{
	int is_dict = container->type == TJS_DICT;
	for (;;) {
		p = skip_space(p);
		if (*p == ',') {
			++p;
			continue;
		}
		if (*p == ']') return p + 1;
		if (*p == '\0') return NULL;
		char *key = NULL;
		if (is_dict) {
			if (*p != '"' && *p != '\'') return NULL;
			p = parse_string(p, &key);
			if (p == NULL) return NULL;
			p = skip_space(p);
			if (p[0] != '=' || p[1] != '>') {
				free(key);
				return NULL;
			}
			p += 2;
		}
		TjsValue *item = NULL;
		p = parse_value(p, &item, depth + 1);
		if (p == NULL) {
			free(key);
			return NULL;
		}
		tjs_append(container, key != NULL ? key : "", item);
		free(key);
	}
}

static const char *parse_value(const char *p, TjsValue **out, int depth)
{
	*out = NULL;
	if (depth > 100) return NULL;
	p = skip_space(p);
	int is_const = 0;
	if (!strncmp(p, "(const)", 7)) {
		is_const = 1;
		p = skip_space(p + 7);
	}
	TjsValue *value;
	if ((p[0] == '%' && p[1] == '[') || p[0] == '[') {
		value = tjs_new(p[0] == '%' ? TJS_DICT : TJS_ARRAY);
		if (value == NULL) return NULL;
		value->is_const = is_const;
		p = parse_container(p + (p[0] == '%' ? 2 : 1), value, depth);
	} else if (*p == '"' || *p == '\'') {
		value = tjs_new(TJS_STRING);
		if (value == NULL) return NULL;
		p = parse_string(p, &value->text);
	} else if (p[0] == '<' && p[1] == '%') {
		const char *end = strstr(p, "%>");
		value = tjs_new(TJS_OCTET);
		if (value == NULL || end == NULL) {
			tjs_free(value);
			return NULL;
		}
		value->text = copy_text(p, (size_t)(end + 2 - p));
		p = end + 2;
	} else {
		const char *start = p;
		while (*p && *p != ',' && *p != ']' && *p != '\n' && *p != '\r' && !(p[0] == '/' && p[1] == '*')) ++p;
		size_t length = (size_t)(p - start);
		while (length > 0 && (start[length - 1] == ' ' || start[length - 1] == '\t')) --length;
		if (length == 0) return NULL;
		value = tjs_new(TJS_OTHER);
		if (value == NULL) return NULL;
		value->text = copy_text(start, length);
		char *end = NULL;
		if (!strcmp(value->text, "void")) {
			value->type = TJS_VOID;
		} else if (!strcmp(value->text, "true") || !strcmp(value->text, "false")) {
			value->type = TJS_NUMBER;
			value->number = value->text[0] == 't';
		} else {
			double number = strtod(value->text, &end);   /* hex floats too (C99) */
			if (end != value->text && *end == '\0') {
				value->type = TJS_NUMBER;
				value->number = number;
			}
		}
	}
	if (p == NULL) {
		tjs_free(value);
		return NULL;
	}
	*out = value;
	return p;
}

TjsValue *tjs_parse(const char *text)
{
	if (text == NULL) return NULL;
	TjsValue *value = NULL;
	const char *end = parse_value(text, &value, 0);
	if (end == NULL || *skip_space(end) != '\0') {
		tjs_free(value);
		return NULL;
	}
	return value;
}

/* ---------- writing ---------- */

typedef struct {
	char *data;
	size_t used, cap;
	int failed;
} Out;

static void out_put(Out *out, const char *text, size_t length)
{
	if (out->failed) return;
	if (out->used + length + 1 > out->cap) {
		size_t cap = out->cap ? out->cap : 4096;
		while (out->used + length + 1 > cap) cap *= 2;
		char *data = realloc(out->data, cap);
		if (data == NULL) {
			out->failed = 1;
			return;
		}
		out->data = data;
		out->cap = cap;
	}
	memcpy(out->data + out->used, text, length);
	out->used += length;
	out->data[out->used] = '\0';
}

static void out_text(Out *out, const char *text)
{
	out_put(out, text, strlen(text));
}

static void out_string(Out *out, const char *text)
{
	out_put(out, "\"", 1);
	for (const unsigned char *p = (const unsigned char *)text; *p; ++p) {
		char escaped[8];
		if (*p == '"' || *p == '\\') {
			escaped[0] = '\\';
			escaped[1] = (char)*p;
			out_put(out, escaped, 2);
		} else if (*p == '\n') {
			out_put(out, "\\n", 2);
		} else if (*p == '\t') {
			out_put(out, "\\t", 2);
		} else if (*p == '\r') {
			out_put(out, "\\r", 2);
		} else if (*p < 0x20) {
			snprintf(escaped, sizeof(escaped), "\\x%02X", *p);
			out_text(out, escaped);
		} else {
			out_put(out, (const char *)p, 1);
		}
	}
	out_put(out, "\"", 1);
}

static void out_indent(Out *out, int depth)
{
	for (int i = 0; i < depth; ++i) out_put(out, " ", 1);
}

static void write_value(Out *out, const TjsValue *value, int depth)
{
	switch (value->type) {
	case TJS_VOID:
		out_text(out, "void");
		return;
	case TJS_STRING:
		out_string(out, value->text);
		return;
	case TJS_NUMBER:
	case TJS_OCTET:
	case TJS_OTHER:
		out_text(out, value->text != NULL ? value->text : "void");
		return;
	case TJS_ARRAY:
	case TJS_DICT:
		break;
	}
	if (value->is_const) out_text(out, "(const) ");
	out_text(out, value->type == TJS_DICT ? "%[\n" : "[\n");
	for (int i = 0; i < value->count; ++i) {
		out_indent(out, depth + 1);
		if (value->type == TJS_DICT) {
			out_string(out, value->keys[i]);
			out_text(out, " => ");
		}
		write_value(out, value->items[i], depth + 1);
		out_text(out, i + 1 < value->count ? ",\n" : "\n");
	}
	out_indent(out, depth);
	out_text(out, "]");
}

char *tjs_write(const TjsValue *value)
{
	Out out = {0};
	if (value != NULL) write_value(&out, value, 0);
	out_text(&out, "\n");
	if (out.failed) {
		free(out.data);
		return NULL;
	}
	return out.data;
}

/* ---------- files ---------- */

static char *utf16_to_utf8(const unsigned char *bytes, size_t size, int mode)
{
	size_t count = size / 2;
	char *out = malloc(count * 3 + 1), *o = out;
	if (out == NULL) return NULL;
	for (size_t i = 0; i < count; ++i) {
		unsigned c = (unsigned)bytes[2 * i] | (unsigned)bytes[2 * i + 1] << 8;
		if (mode == 0 && c >= 0x20) c ^= ((c & 0xFE) << 8) ^ 1;                 /* "simple crypt" */
		else if (mode == 1) c = ((c & 0xAAAA) >> 1) | ((c & 0x5555) << 1);      /* bit swap */
		if (c >= 0xD800 && c < 0xDC00 && i + 1 < count) {
			unsigned d = (unsigned)bytes[2 * i + 2] | (unsigned)bytes[2 * i + 3] << 8;
			if (mode == 0 && d >= 0x20) d ^= ((d & 0xFE) << 8) ^ 1;
			else if (mode == 1) d = ((d & 0xAAAA) >> 1) | ((d & 0x5555) << 1);
			if (d >= 0xDC00 && d < 0xE000) {
				c = 0x10000 + ((c - 0xD800) << 10) + (d - 0xDC00);
				++i;
			}
		}
		put_utf8(&o, c);
	}
	*o = '\0';
	return out;
}

static unsigned long long little64(const unsigned char *p)
{
	unsigned long long value = 0;
	for (int i = 7; i >= 0; --i) value = value << 8 | p[i];
	return value;
}

char *kirikiri_decode_save(const unsigned char *at, size_t size)
{
	if (at == NULL) return NULL;
	/* a save slot with a thumbnail: a .bmp, the data after it */
	if (size > 6 && at[0] == 'B' && at[1] == 'M') {
		size_t image = (size_t)at[2] | (size_t)at[3] << 8 | (size_t)at[4] << 16 | (size_t)at[5] << 24;
		if (image < size) {
			at += image;
			size -= image;
		}
	}
	if (size >= 5 && at[0] == 0xFE && at[1] == 0xFE && at[3] == 0xFF && at[4] == 0xFE) {
		int mode = at[2];
		if (mode == 2 && size >= 21) {   /* zlib: compressed and original sizes, then the data */
			unsigned long long packed = little64(at + 5), original = little64(at + 13);
			char *text = NULL;
			if (packed <= size - 21 && original > 0 && original < 256ULL * 1024 * 1024) {
				unsigned char *plain = malloc((size_t)original);
				if (plain != NULL) {
					int got = stbi_zlib_decode_buffer((char *)plain, (int)original, (const char *)at + 21, (int)packed);
					if (got > 0) text = utf16_to_utf8(plain, (size_t)got, -1);
					free(plain);
				}
			}
			return text;
		}
		if (mode == 0 || mode == 1) return utf16_to_utf8(at + 5, size - 5, mode);
		return NULL;
	}
	if (size >= 2 && at[0] == 0xFF && at[1] == 0xFE) return utf16_to_utf8(at + 2, size - 2, -1);
	size_t skip = size >= 3 && at[0] == 0xEF && at[1] == 0xBB && at[2] == 0xBF ? 3 : 0;
	return copy_text((const char *)at + skip, size - skip);
}

unsigned char *kirikiri_encode_text(const char *text, size_t *size)
{
	size_t length = strlen(text);
	unsigned char *out = malloc(2 + length * 4), *o = out;
	if (out == NULL) return NULL;
	*o++ = 0xFF;
	*o++ = 0xFE;
	const unsigned char *p = (const unsigned char *)text;
	while (*p) {
		unsigned c = *p++;
		int extra = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
		if (extra) c &= 0x3F >> extra;
		for (int i = 0; i < extra && (*p & 0xC0) == 0x80; ++i) c = c << 6 | (*p++ & 0x3F);
		if (c >= 0x10000) {
			unsigned high = 0xD800 + ((c - 0x10000) >> 10), low = 0xDC00 + ((c - 0x10000) & 0x3FF);
			*o++ = (unsigned char)high;
			*o++ = (unsigned char)(high >> 8);
			c = low;
		}
		*o++ = (unsigned char)c;
		*o++ = (unsigned char)(c >> 8);
	}
	*size = (size_t)(o - out);
	return out;
}

int kirikiri_file_prefix(const char *name, char *prefix, size_t size)
{
	size_t length = strlen(name);
	if (length < 7) return 0;
	const char *tail = name + length - 6;
	if (strcasecmp(tail, "su.ksd") && strcasecmp(tail, "sc.ksd")) return 0;
	snprintf(prefix, size, "%.*s", (int)(length - 6), name);
	return 1;
}

int kirikiri_file_kind(const char *name, const char *prefix, int *number)
{
	size_t skip = prefix != NULL ? strlen(prefix) : 0;
	if (skip > 0 && strncmp(name, prefix, skip) != 0) return KIRIKIRI_FILE_OTHER;
	const char *rest = name + skip;
	if (skip > 0) {
		if (!strcasecmp(rest, "su.ksd")) return KIRIKIRI_FILE_SYSTEM;
		if (!strcasecmp(rest, "sc.ksd")) return KIRIKIRI_FILE_SETTINGS;
	} else {
		char found[128];
		if (kirikiri_file_prefix(name, found, sizeof(found))) {
			return tolower((unsigned char)name[strlen(name) - 5]) == 'u' ? KIRIKIRI_FILE_SYSTEM : KIRIKIRI_FILE_SETTINGS;
		}
		while (isalpha((unsigned char)*rest) || *rest == '_') ++rest;
		if (rest == name) return KIRIKIRI_FILE_OTHER;
	}
	if (!isdigit((unsigned char)*rest)) return KIRIKIRI_FILE_OTHER;
	char *end;
	long n = strtol(rest, &end, 10);
	if (n < 0 || n > 100000) return KIRIKIRI_FILE_OTHER;
	if (strcasecmp(end, ".bmp") && strcasecmp(end, ".kdt") && strcasecmp(end, ".ksd")) return KIRIKIRI_FILE_OTHER;
	if (number != NULL) *number = (int)n;
	return KIRIKIRI_FILE_SLOT;
}

long long kirikiri_slot_time(const TjsValue *slot, const TjsValue *settings, int number)
{
	double ms;
	if (tjs_number_at(slot, "core.storeTime", &ms) || tjs_number_at(slot, "user.storeTime", &ms)) {
		if (ms > 0) return (long long)(ms / 1000.0);
	}
	const TjsValue *dates = tjs_get(settings, "bookMarkDates");
	if (dates != NULL && dates->type == TJS_ARRAY && number >= 0 && number < dates->count
		&& dates->items[number]->type == TJS_STRING) {
		struct tm parts;
		memset(&parts, 0, sizeof(parts));
		if (sscanf(dates->items[number]->text, "%d/%d/%d %d:%d", &parts.tm_year, &parts.tm_mon, &parts.tm_mday,
			&parts.tm_hour, &parts.tm_min) == 5) {
			parts.tm_year -= 1900;
			parts.tm_mon -= 1;
			parts.tm_isdst = -1;
			time_t when = mktime(&parts);
			if (when > 0) return (long long)when;
		}
	}
	return 0;
}

/* ---------- merging ---------- */

static int is_unset(const TjsValue *value)
{
	return value == NULL || value->type == TJS_VOID || (value->type == TJS_NUMBER && value->number == 0.0);
}

static TjsValue *merge_value(const TjsValue *local, const TjsValue *remote, int depth)
{
	if (local == NULL) return tjs_copy(remote);
	if (remote == NULL) return tjs_copy(local);
	if (local->type == TJS_DICT && remote->type == TJS_DICT) {
		TjsValue *out = tjs_new(TJS_DICT);
		if (out == NULL) return NULL;
		out->is_const = local->is_const;
		for (int i = 0; i < local->count; ++i) {
			tjs_append(out, local->keys[i], merge_value(local->items[i], tjs_get(remote, local->keys[i]), depth + 1));
		}
		for (int i = 0; i < remote->count; ++i) {
			if (key_index(local, remote->keys[i]) < 0) tjs_append(out, remote->keys[i], tjs_copy(remote->items[i]));
		}
		return out;
	}
	if (local->type == TJS_NUMBER && remote->type == TJS_NUMBER) {
		if (depth >= 2) return tjs_copy(remote->number > local->number ? remote : local);   /* counts */
		return tjs_copy(is_unset(local) && !is_unset(remote) ? remote : local);
	}
	if (is_unset(local) && !is_unset(remote) && (local->type == TJS_VOID || remote->type == TJS_NUMBER)) {
		return tjs_copy(remote);
	}
	return tjs_copy(local);
}

TjsValue *kirikiri_merge_system(const TjsValue *local, const TjsValue *remote)
{
	return merge_value(local, remote, 0);   /* its keys at depth 1, a nested dictionary's at 2 */
}

void kirikiri_take_bookmark(TjsValue *to, const TjsValue *from, int number)
{
	if (to == NULL || to->type != TJS_DICT || number < 0 || number > 100000) return;
	/* every bookmark array on either side */
	const TjsValue *sides[2] = {from, to};
	for (int side = 0; side < 2; ++side) {
		const TjsValue *dict = sides[side];
		if (dict == NULL || dict->type != TJS_DICT) continue;
		for (int i = 0; i < dict->count; ++i) {
			const char *key = dict->keys[i];
			if (strncmp(key, "bookMark", 8) != 0 || dict->items[i]->type != TJS_ARRAY) continue;
			if (side == 1 && tjs_get(from, key) != NULL) continue;   /* done in the first pass */
			TjsValue *array = tjs_get(to, key);
			if (array == NULL || array->type != TJS_ARRAY) {
				array = tjs_new(TJS_ARRAY);
				tjs_set(to, key, array);
			}
			if (array == NULL) continue;
			const TjsValue *source = tjs_get(from, key);
			const TjsValue *entry = source != NULL && source->type == TJS_ARRAY && number < source->count
				? source->items[number] : NULL;
			if (entry == NULL && number >= array->count) continue;   /* nothing to set, nothing to clear */
			while (array->count <= number) tjs_append(array, "", tjs_new(TJS_VOID));
			tjs_free(array->items[number]);
			array->items[number] = entry != NULL ? tjs_copy(entry) : tjs_new(TJS_VOID);
		}
	}
}

void kirikiri_set_newest(TjsValue *system, int number)
{
	if (system == NULL || number < 0 || tjs_get(system, "newest_save") == NULL) return;
	tjs_set(system, "newest_save", tjs_new_number(number));
}

static TjsValue *parse_file(const unsigned char *data, size_t size)
{
	if (data == NULL || size == 0) return NULL;
	char *text = kirikiri_decode_save(data, size);
	TjsValue *tree = tjs_parse(text);
	free(text);
	return tree;
}

static unsigned char *write_file_text(const TjsValue *tree, size_t *size)
{
	char *text = tree != NULL ? tjs_write(tree) : NULL;
	unsigned char *out = text != NULL ? kirikiri_encode_text(text, size) : NULL;
	free(text);
	return out;
}

unsigned char *kirikiri_merge_system_file(const unsigned char *local, size_t local_size,
	const unsigned char *remote, size_t remote_size, int newest, size_t *size)
{
	TjsValue *a = parse_file(local, local_size), *b = parse_file(remote, remote_size);
	if ((local_size > 0 && a == NULL) || (remote_size > 0 && b == NULL) || (a == NULL && b == NULL)) {
		tjs_free(a);   /* a file that does not read: never overwrite anything with a guess */
		tjs_free(b);
		return NULL;
	}
	TjsValue *merged = kirikiri_merge_system(a, b);
	kirikiri_set_newest(merged, newest);
	unsigned char *out = write_file_text(merged, size);
	tjs_free(merged);
	tjs_free(a);
	tjs_free(b);
	return out;
}

unsigned char *kirikiri_settings_file(const unsigned char *base, size_t base_size,
	const unsigned char *other, size_t other_size, const int *slots, int count, size_t *size)
{
	TjsValue *a = parse_file(base, base_size), *b = parse_file(other, other_size);
	if ((base_size > 0 && a == NULL) || (other_size > 0 && b == NULL) || (a == NULL && b == NULL)) {
		tjs_free(a);
		tjs_free(b);
		return NULL;
	}
	if (a == NULL) {   /* no settings here yet: the other side's, as they are */
		a = b;
		b = NULL;
	} else {
		for (int i = 0; i < count; ++i) kirikiri_take_bookmark(a, b, slots[i]);
	}
	unsigned char *out = write_file_text(a, size);
	tjs_free(a);
	tjs_free(b);
	return out;
}

/* ---------- save folders on disk ---------- */

unsigned char *kirikiri_read_file(const char *path, size_t *size)
{
	FILE *file = fopen(path, "rb");
	if (file == NULL) return NULL;
	fseek(file, 0, SEEK_END);
	long length = ftell(file);
	fseek(file, 0, SEEK_SET);
	unsigned char *data = length >= 0 && length < 64L * 1024 * 1024 ? malloc((size_t)length + 1) : NULL;
	if (data != NULL && fread(data, 1, (size_t)length, file) != (size_t)length) {
		free(data);
		data = NULL;
	}
	fclose(file);
	if (data != NULL) {
		data[length] = '\0';
		*size = (size_t)length;
	}
	return data;
}

int kirikiri_write_file(const char *path, const unsigned char *data, size_t size)
{
	char temporary[700], backup[700];
	snprintf(temporary, sizeof(temporary), "%s.new", path);
	snprintf(backup, sizeof(backup), "%s.bak", path);
	FILE *file = fopen(temporary, "wb");
	if (file == NULL) return -1;
	int ok = fwrite(data, 1, size, file) == size;
	ok = fclose(file) == 0 && ok;
	if (!ok) {
		remove(temporary);
		return -1;
	}
	remove(backup);
	rename(path, backup);
	return rename(temporary, path) == 0 ? 0 : -1;
}

static TjsValue *read_tree(const char *dir, const char *name)
{
	char path[700];
	size_t size = 0;
	snprintf(path, sizeof(path), "%s/%s", dir, name);
	unsigned char *data = kirikiri_read_file(path, &size);
	TjsValue *tree = parse_file(data, size);
	free(data);
	return tree;
}

int kirikiri_folder_prefixes(const char *dir, char prefixes[][64], int max)
{
	DIR *folder = opendir(dir);
	if (folder == NULL) return 0;
	int count = 0;
	struct dirent *entry;
	while ((entry = readdir(folder)) != NULL) {
		char prefix[64];
		if (!kirikiri_file_prefix(entry->d_name, prefix, sizeof(prefix))) continue;
		int known = 0;
		for (int i = 0; i < count; ++i) known |= !strcmp(prefixes[i], prefix);
		if (!known && count < max) snprintf(prefixes[count++], 64, "%s", prefix);
	}
	closedir(folder);
	return count;
}

static int compare_files(const void *a, const void *b)
{
	const KirikiriFile *x = a, *y = b;
	if (x->kind != y->kind) return x->kind == KIRIKIRI_FILE_SLOT ? -1 : y->kind == KIRIKIRI_FILE_SLOT ? 1 : x->kind - y->kind;
	if (x->number != y->number) return x->number - y->number;
	return strcmp(x->name, y->name);
}

int kirikiri_folder_scan(const char *dir, const char *prefix, KirikiriFolder *folder)
{
	memset(folder, 0, sizeof(*folder));
	DIR *listing = opendir(dir);
	if (listing == NULL) return -1;
	if (prefix != NULL && prefix[0]) {
		snprintf(folder->prefix, sizeof(folder->prefix), "%s", prefix);
	} else {
		char found[1][64];
		if (kirikiri_folder_prefixes(dir, found, 1) == 1) snprintf(folder->prefix, sizeof(folder->prefix), "%s", found[0]);
	}
	struct dirent *entry;
	while ((entry = readdir(listing)) != NULL && folder->count < KIRIKIRI_MAX_FILES) {
		KirikiriFile file;
		memset(&file, 0, sizeof(file));
		if (strlen(entry->d_name) >= sizeof(file.name)) continue;
		file.kind = kirikiri_file_kind(entry->d_name, folder->prefix, &file.number);
		if (file.kind == KIRIKIRI_FILE_OTHER) continue;
		snprintf(file.name, sizeof(file.name), "%s", entry->d_name);
		folder->files[folder->count++] = file;
	}
	closedir(listing);
	qsort(folder->files, (size_t)folder->count, sizeof(folder->files[0]), compare_files);
	TjsValue *settings = NULL;
	for (int i = 0; i < folder->count; ++i) {
		if (folder->files[i].kind == KIRIKIRI_FILE_SETTINGS && settings == NULL) settings = read_tree(dir, folder->files[i].name);
	}
	for (int i = 0; i < folder->count; ++i) {
		KirikiriFile *file = &folder->files[i];
		if (file->kind != KIRIKIRI_FILE_SLOT) continue;
		TjsValue *slot = read_tree(dir, file->name);
		file->time = kirikiri_slot_time(slot, settings, file->number);
		tjs_free(slot);
	}
	tjs_free(settings);
	return folder->count;
}

const KirikiriFile *kirikiri_folder_slot(const KirikiriFolder *folder, int number)
{
	for (int i = 0; i < folder->count; ++i) {
		if (folder->files[i].kind == KIRIKIRI_FILE_SLOT && folder->files[i].number == number) return &folder->files[i];
	}
	return NULL;
}

/* dataName assignments in one script's text */
static void find_data_names(const char *text, char names[][64], int *count, int max)
{
	for (const char *p = text; (p = strstr(p, "dataName")) != NULL; p += 8) {
		const char *line = p;
		while (line > text && line[-1] != '\n') --line;
		while (*line == ' ' || *line == '\t' || *line == ';') ++line;
		if (line[0] == '/' && line[1] == '/') continue;   /* a comment */
		if (p > text && (isalnum((unsigned char)p[-1]) || p[-1] == '_' || p[-1] == '.')) continue;
		const char *q = p + 8;
		while (*q == ' ' || *q == '\t') ++q;
		if (*q++ != '=' || *q == '=') continue;
		while (*q == ' ' || *q == '\t') ++q;
		if (*q != '"' && *q != '\'') continue;
		char quote = *q++;
		const char *end = strchr(q, quote);
		if (end == NULL || end == q || end - q >= 64) continue;
		char name[64];
		snprintf(name, sizeof(name), "%.*s", (int)(end - q), q);
		int known = !strcmp(name, "data");   /* KAG's own default (MainWindow.tjs) */
		for (int i = 0; i < *count; ++i) known |= !strcmp(names[i], name);
		if (!known && *count < max) snprintf(names[(*count)++], 64, "%s", name);
	}
}

/* KAG games' folders of pictures, sounds and archives: no scripts there, and listing them is
   slow (G-Senjou's voice/ has 14,617 files: 12 s on a USB drive on Android) */
static int asset_folder(const char *name)
{
	static const char *const assets[] = {
		"savedata", "arc", "voice", "bgm", "sound", "se", "bgimage", "fgimage", "evimage", "face",
		"image", "video", "movie", "rule", "font", "cg", "thum", "plugin",
	};
	for (size_t i = 0; i < sizeof(assets) / sizeof(assets[0]); ++i) {
		if (!strcasecmp(name, assets[i])) return 1;
	}
	return 0;
}

/* dataName in the .tjs files of dir (and its folders, depth deep): own[] from the game's
   settings, config[] from KAG's Config.tjs */
static void scan_scripts(const char *dir, int depth, char own[][64], int *own_count, char config[][64],
	int *config_count, int max)
{
	DIR *folder = opendir(dir);
	if (folder == NULL) return;
	struct dirent *entry;
	while ((entry = readdir(folder)) != NULL) {
		if (entry->d_name[0] == '.') continue;
		char path[700];
		snprintf(path, sizeof(path), "%s/%s", dir, entry->d_name);
		size_t length = strlen(entry->d_name);
		if (length > 4 && !strcasecmp(entry->d_name + length - 4, ".tjs")) {
			size_t size = 0;
			unsigned char *data = kirikiri_read_file(path, &size);
			char *text = data != NULL ? kirikiri_decode_save(data, size) : NULL;
			if (text == NULL) {
			} else if (strcasecmp(entry->d_name, "Config.tjs") == 0) {
				find_data_names(text, config, config_count, max);
			} else {
				find_data_names(text, own, own_count, max);
			}
			free(text);
			free(data);
		} else if (depth > 0 && !asset_folder(entry->d_name) && !strchr(entry->d_name, '.')) {
			struct stat info;
			if (stat(path, &info) == 0 && S_ISDIR(info.st_mode))
				scan_scripts(path, depth - 1, own, own_count, config, config_count, max);
		}
	}
	closedir(folder);
}

/* dataName in the .tjs files of a game installed with its archives (data.xp3 and patches, the
   scripts in its top folders: G-Senjou's Steam folder), as scan_scripts in a folder */
static void scan_archives(const char *dir, char own[][64], int *own_count, char config[][64],
	int *config_count, int max)
{
	Xp3Archive *archives[16];
	int count = xp3_game_archives(dir, archives, 16);
	for (int a = 0; a < count; ++a) {
		for (int i = 0; i < xp3_count(archives[a]); ++i) {
			const char *name = xp3_name(archives[a], i), *slash = strchr(name, '/');
			size_t length = strlen(name);
			if (length < 5 || strcasecmp(name + length - 4, ".tjs") != 0) continue;
			if (slash != NULL && strchr(slash + 1, '/') != NULL) continue;   /* one folder deep, as above */
			size_t size = 0;
			unsigned char *data = xp3_read(archives[a], i, &size);
			char *text = data != NULL ? kirikiri_decode_save(data, size) : NULL;
			const char *base = strrchr(name, '/') != NULL ? strrchr(name, '/') + 1 : name;
			if (text == NULL) {
			} else if (strcasecmp(base, "Config.tjs") == 0) {
				find_data_names(text, config, config_count, max);
			} else {
				find_data_names(text, own, own_count, max);
			}
			free(text);
			free(data);
		}
	}
}

int kirikiri_game_data_names(const char *game_dir, char names[][64], int max)
{
	/* the last game's, kept: its scripts do not change while 3DVN runs */
	static char kept_dir[700], kept[8][64];
	static int kept_count = -1;
	if (kept_count < 0 || strcmp(kept_dir, game_dir) != 0) {
		char config[8][64];
		int config_count = 0;
		kept_count = 0;
		scan_scripts(game_dir, 1, kept, &kept_count, config, &config_count, 8);
		if (kept_count == 0 && config_count == 0) scan_archives(game_dir, kept, &kept_count, config, &config_count, 8);
		for (int i = 0; i < config_count; ++i) {   /* the game's own settings, then KAG's Config.tjs */
			int known = 0;
			for (int j = 0; j < kept_count; ++j) known |= !strcmp(kept[j], config[i]);
			if (!known && kept_count < 8) snprintf(kept[kept_count++], 64, "%s", config[i]);
		}
		snprintf(kept_dir, sizeof(kept_dir), "%s", game_dir);
	}
	int count = kept_count < max ? kept_count : max;
	for (int i = 0; i < count; ++i) snprintf(names[i], 64, "%s", kept[i]);
	return count;
}

int kirikiri_pick_prefix(const char *dir, const char *game_dir, char *prefix, size_t size)
{
	char found[16][64], names[8][64];
	int count = kirikiri_folder_prefixes(dir, found, 16);
	int known = game_dir != NULL ? kirikiri_game_data_names(game_dir, names, 8) : 0;
	for (int n = 0; n < known; ++n) {
		for (int i = 0; i < count; ++i) {
			if (!strcmp(found[i], names[n])) {
				snprintf(prefix, size, "%s", names[n]);
				return 1;
			}
		}
	}
	if (count == 1 && known == 0) {
		snprintf(prefix, size, "%s", found[0]);
		return 1;
	}
	return 0;
}

/* 0 copied, 1 the same file is there already, -1 failed */
static int copy_file(const char *from, const char *to)
{
	size_t size = 0, old_size = 0;
	unsigned char *data = kirikiri_read_file(from, &size), *old = kirikiri_read_file(to, &old_size);
	int result = data == NULL ? -1 : old != NULL && old_size == size && !memcmp(old, data, size) ? 1
		: kirikiri_write_file(to, data, size);
	free(data);
	free(old);
	return result;
}

int kirikiri_import(const char *from, const char *to, const char *prefix, char *message, size_t message_size)
{
	static KirikiriFolder source, target;
	if (kirikiri_folder_scan(from, prefix, &source) < 0) {
		snprintf(message, message_size, "Can't read %s", from);
		return -1;
	}
	kirikiri_folder_scan(to, prefix, &target);
	int slots[KIRIKIRI_MAX_FILES], copied = 0, failed = 0, newest = -1;
	long long newest_time = -1;
	char a[700], b[700];
	const char *system_name = NULL, *settings_name = NULL;
	for (int i = 0; i < source.count; ++i) {
		const KirikiriFile *file = &source.files[i];
		if (file->kind == KIRIKIRI_FILE_SYSTEM) system_name = file->name;
		if (file->kind == KIRIKIRI_FILE_SETTINGS) settings_name = file->name;
		if (file->kind != KIRIKIRI_FILE_SLOT) continue;
		snprintf(a, sizeof(a), "%s/%s", from, file->name);
		snprintf(b, sizeof(b), "%s/%s", to, file->name);
		int copied_file = copy_file(a, b);
		if (copied_file < 0) ++failed;
		if (copied_file != 0) continue;   /* failed, or already here */
		/* the same slot under another name (.kdt where the import has .bmp): out of the way */
		for (int j = 0; j < target.count; ++j) {
			const KirikiriFile *old = &target.files[j];
			if (old->kind == KIRIKIRI_FILE_SLOT && old->number == file->number && strcmp(old->name, file->name)) {
				char stale[700], kept[720];
				snprintf(stale, sizeof(stale), "%s/%s", to, old->name);
				snprintf(kept, sizeof(kept), "%s.bak", stale);
				remove(kept);
				rename(stale, kept);
			}
		}
		slots[copied++] = file->number;
	}
	/* the newest slot after the import, for "Continue" */
	for (int pass = 0; pass < 2; ++pass) {
		const KirikiriFolder *side = pass == 0 ? &source : &target;
		for (int i = 0; i < side->count; ++i) {
			const KirikiriFile *file = &side->files[i];
			if (file->kind != KIRIKIRI_FILE_SLOT) continue;
			int imported = pass == 0 || kirikiri_folder_slot(&source, file->number) == NULL;
			if (imported && file->time > newest_time) {
				newest_time = file->time;
				newest = file->number;
			}
		}
	}
	const char *names[2] = {settings_name, system_name};
	for (int k = 0; k < 2; ++k) {
		if (names[k] == NULL) continue;
		size_t here_size = 0, there_size = 0, size = 0;
		snprintf(a, sizeof(a), "%s/%s", from, names[k]);
		snprintf(b, sizeof(b), "%s/%s%s", to, prefix != NULL && prefix[0] ? prefix : source.prefix, k == 0 ? "sc.ksd" : "su.ksd");
		unsigned char *there = kirikiri_read_file(a, &there_size), *here = kirikiri_read_file(b, &here_size);
		unsigned char *out = NULL;
		if (here == NULL && there != NULL) {
			out = there;   /* nothing here yet: the file as it is */
			there = NULL;
			size = there_size;
		} else if (k == 0) {
			out = kirikiri_settings_file(here, here_size, there, there_size, slots, copied, &size);
		} else {
			out = kirikiri_merge_system_file(here, here_size, there, there_size, newest, &size);
		}
		if (out == NULL || kirikiri_write_file(b, out, size) != 0) ++failed;
		free(out);
		free(here);
		free(there);
	}
	if (failed) {
		snprintf(message, message_size, "%d slot(s) imported, %d file(s) failed", copied, failed);
		return -1;
	}
	snprintf(message, message_size, "%d slot(s) imported", copied);
	return copied;
}
