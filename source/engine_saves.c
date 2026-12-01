/* Saves of games played in their own engine: engine-independent file helpers and the
   NScripter save files (engine_saves.h). */
#include "engine_saves.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#if defined(__linux__) || defined(__APPLE__) || defined(__FreeBSD__) || defined(__OpenBSD__) || defined(__NetBSD__)
#include <utime.h>
#define ENGINE_SAVES_UTIME 1
#endif

long long engine_file_time(const char *path)
{
	struct stat info;
	return stat(path, &info) == 0 ? (long long)info.st_mtime : 0;
}

int engine_set_file_time(const char *path, long long when)
{
#ifdef ENGINE_SAVES_UTIME
	struct utimbuf times;
	times.actime = (time_t)when;
	times.modtime = (time_t)when;
	return utime(path, &times);
#else
	(void)path;
	(void)when;
	return -1;
#endif
}

/* ---------- times.txt ---------- */

/* The next line "<seconds> <name>": its time and name (in name[size]); 0 at the end. */
static int times_line(const char **p, long long *when, char *name, size_t size)
{
	while (**p) {
		const char *line = *p;
		size_t length = strcspn(line, "\r\n");
		*p = line + length;
		while (**p == '\r' || **p == '\n') ++*p;
		char *end;
		long long value = strtoll(line, &end, 10);
		if (end == line || *end != ' ') continue;
		++end;
		size_t name_length = length - (size_t)(end - line);
		if (name_length == 0 || name_length >= size) continue;
		memcpy(name, end, name_length);
		name[name_length] = '\0';
		*when = value;
		return 1;
	}
	return 0;
}

long long engine_times_get(const char *text, const char *name)
{
	char found[256];
	long long when;
	for (const char *p = text != NULL ? text : ""; times_line(&p, &when, found, sizeof(found));) {
		if (!strcmp(found, name)) return when;
	}
	return 0;
}

typedef struct {
	char name[256];
	long long when;
} TimesEntry;

static int times_order(const void *a, const void *b)
{
	return strcmp(((const TimesEntry *)a)->name, ((const TimesEntry *)b)->name);
}

char *engine_times_set(const char *text, const char *name, long long when)
{
	int count = 0, capacity = 16, found = 0;
	TimesEntry *entries = malloc(sizeof(TimesEntry) * (size_t)capacity);
	if (entries == NULL) return NULL;
	const char *p = text != NULL ? text : "";
	for (;;) {
		if (count + 1 >= capacity) {
			capacity *= 2;
			TimesEntry *more = realloc(entries, sizeof(TimesEntry) * (size_t)capacity);
			if (more == NULL) {
				free(entries);
				return NULL;
			}
			entries = more;
		}
		if (!times_line(&p, &entries[count].when, entries[count].name, sizeof(entries[count].name))) break;
		if (!strcmp(entries[count].name, name)) {
			if (found) continue;   /* listed twice: once */
			entries[count].when = when;
			found = 1;
		}
		++count;
	}
	if (!found && strlen(name) < sizeof(entries[0].name)) {
		snprintf(entries[count].name, sizeof(entries[count].name), "%s", name);
		entries[count++].when = when;
	}
	qsort(entries, (size_t)count, sizeof(TimesEntry), times_order);
	size_t total = 1;
	for (int i = 0; i < count; ++i) total += strlen(entries[i].name) + 24;
	char *out = malloc(total);
	if (out != NULL) {
		size_t used = 0;
		out[0] = '\0';
		for (int i = 0; i < count; ++i) {
			used += (size_t)snprintf(out + used, total - used, "%lld %s\n", entries[i].when, entries[i].name);
		}
	}
	free(entries);
	return out;
}

/* ---------- NScripter save folders ---------- */

int nscripter_slot_number(const char *name)
{
	size_t length = strlen(name);
	if (length < 9 || length > 14 || strncasecmp(name, "save", 4) != 0 || strcasecmp(name + length - 4, ".dat") != 0) return -1;
	int number = 0;
	for (size_t i = 4; i < length - 4; ++i) {
		if (name[i] < '0' || name[i] > '9') return -1;
		number = number * 10 + (name[i] - '0');
	}
	return number;
}

int nscripter_is_save_file(const char *name)
{
	return !strcasecmp(name, "gloval.sav") || !strcasecmp(name, "envdata") || !strcasecmp(name, "kidoku.dat")
		|| !strcasecmp(name, "NScrflog.dat") || nscripter_slot_number(name) >= 0;
}

/* gloval.sav, variable by variable: where variable k's number and string are. */
typedef struct {
	const unsigned char *data;
	size_t size, pos;
} GlobalsReader;

/* The next variable: 1 and its number, string (start, length); 0 at the end, -1 if broken. */
static int globals_next(GlobalsReader *r, int *value, const unsigned char **text, size_t *length)
{
	if (r->pos >= r->size) return 0;
	if (r->pos + 5 > r->size) return -1;
	const unsigned char *p = r->data + r->pos;
	*value = (int)((unsigned)p[0] | (unsigned)p[1] << 8 | (unsigned)p[2] << 16 | (unsigned)p[3] << 24);
	const unsigned char *s = p + 4, *end = memchr(s, '\0', r->size - r->pos - 4);
	if (end == NULL) return -1;
	*text = s;
	*length = (size_t)(end - s);
	r->pos += 4 + *length + 1;
	return 1;
}

static void put_variable(unsigned char *out, size_t *used, int value, const unsigned char *text, size_t length)
{
	unsigned v = (unsigned)value;
	out[(*used)++] = (unsigned char)v;
	out[(*used)++] = (unsigned char)(v >> 8);
	out[(*used)++] = (unsigned char)(v >> 16);
	out[(*used)++] = (unsigned char)(v >> 24);
	if (length > 0) memcpy(out + *used, text, length);
	*used += length;
	out[(*used)++] = '\0';
}

unsigned char *nscripter_merge_globals(const unsigned char *local, size_t local_size,
	const unsigned char *remote, size_t remote_size, size_t *size)
{
	GlobalsReader a = {local, local != NULL ? local_size : 0, 0}, b = {remote, remote != NULL ? remote_size : 0, 0};
	unsigned char *out = malloc(a.size + b.size + 16);
	if (out == NULL) return NULL;
	size_t used = 0;
	for (;;) {
		int va = 0, vb = 0;
		const unsigned char *ta = NULL, *tb = NULL;
		size_t la = 0, lb = 0;
		int ha = globals_next(&a, &va, &ta, &la), hb = globals_next(&b, &vb, &tb, &lb);
		if (ha < 0 || hb < 0) {   /* a broken file: the other one as it is */
			free(out);
			const unsigned char *keep = ha < 0 ? remote : local;
			size_t keep_size = ha < 0 ? b.size : a.size;
			if (ha < 0 && hb < 0) return NULL;
			out = malloc(keep_size ? keep_size : 1);
			if (out != NULL && keep_size) memcpy(out, keep, keep_size);
			*size = keep_size;
			return out;
		}
		if (!ha && !hb) break;
		if (ha && hb) {
			int local_wins = va > vb || (va == vb && la > 0) || (va == vb && lb == 0);
			if (local_wins) put_variable(out, &used, va, ta, la);
			else put_variable(out, &used, vb, tb, lb);
		} else if (ha) {
			put_variable(out, &used, va, ta, la);
		} else {
			put_variable(out, &used, vb, tb, lb);
		}
	}
	*size = used;
	return out;
}

unsigned char *nscripter_merge_kidoku(const unsigned char *local, size_t local_size,
	const unsigned char *remote, size_t remote_size, size_t *size)
{
	if (local == NULL) local_size = 0;
	if (remote == NULL) remote_size = 0;
	size_t length = local_size > remote_size ? local_size : remote_size;
	unsigned char *out = malloc(length ? length : 1);
	if (out == NULL) return NULL;
	for (size_t i = 0; i < length; ++i) {
		out[i] = (unsigned char)((i < local_size ? local[i] : 0) | (i < remote_size ? remote[i] : 0));
	}
	*size = length;
	return out;
}

/* A log file's names (still XOR-ed, between the quotes): how many, up to max. */
static int log_names(const unsigned char *data, size_t size, const unsigned char **names, size_t *lengths, int max)
{
	size_t pos = 0;
	while (pos < size && data[pos] != '\n') ++pos;   /* the count: the names say it again */
	int count = 0;
	while (++pos < size && count < max) {
		if (data[pos] != '"') break;
		size_t start = pos + 1, end = start;
		while (end < size && data[end] != '"') ++end;
		if (end >= size) break;
		names[count] = data + start;
		lengths[count++] = end - start;
		pos = end;
	}
	return count;
}

unsigned char *nscripter_merge_log(const unsigned char *local, size_t local_size,
	const unsigned char *remote, size_t remote_size, size_t *size)
{
	enum { MAX_NAMES = 16384 };
	const unsigned char **names = malloc(sizeof(*names) * MAX_NAMES * 2);
	size_t *lengths = malloc(sizeof(*lengths) * MAX_NAMES * 2);
	unsigned char *out = NULL;
	if (names == NULL || lengths == NULL) goto done;
	int a = local != NULL ? log_names(local, local_size, names, lengths, MAX_NAMES) : 0;
	int b = remote != NULL ? log_names(remote, remote_size, names + a, lengths + a, MAX_NAMES) : 0;
	int count = a;
	for (int i = a; i < a + b; ++i) {   /* remote's names that local lacks */
		int known = 0;
		for (int j = 0; j < a && !known; ++j) known = lengths[j] == lengths[i] && !memcmp(names[j], names[i], lengths[i]);
		if (!known) {
			names[count] = names[i];
			lengths[count++] = lengths[i];
		}
	}
	size_t total = 16;
	for (int i = 0; i < count; ++i) total += lengths[i] + 2;
	out = malloc(total);
	if (out == NULL) goto done;
	size_t used = (size_t)snprintf((char *)out, total, "%d\n", count);
	for (int i = 0; i < count; ++i) {
		out[used++] = '"';
		memcpy(out + used, names[i], lengths[i]);
		used += lengths[i];
		out[used++] = '"';
	}
	*size = used;
done:
	free(names);
	free(lengths);
	return out;
}

int nscripter_globals_read(const unsigned char *data, size_t size, int border, int *values, int count)
{
	(void)border;
	GlobalsReader r = {data, data != NULL ? size : 0, 0};
	int read = 0, value;
	const unsigned char *text;
	size_t length;
	for (int i = 0; i < count; ++i) values[i] = 0;
	for (;;) {
		int got = globals_next(&r, &value, &text, &length);
		if (got < 0) return read > 0 ? read : -1;
		if (got == 0) break;
		if (read < count) values[read] = value;
		++read;
	}
	return read;
}

unsigned char *nscripter_globals_set(const unsigned char *data, size_t size, int border, int number, int value,
	size_t *out_size)
{
	GlobalsReader r = {data, data != NULL ? size : 0, 0};
	int current, index = 0;
	const unsigned char *text;
	size_t length;
	for (;;) {
		size_t at = r.pos;
		if (globals_next(&r, &current, &text, &length) != 1) return NULL;
		if (index++ == number - border) {
			unsigned char *out = malloc(size);
			if (out == NULL) return NULL;
			memcpy(out, data, size);
			unsigned v = (unsigned)value;
			out[at] = (unsigned char)v;
			out[at + 1] = (unsigned char)(v >> 8);
			out[at + 2] = (unsigned char)(v >> 16);
			out[at + 3] = (unsigned char)(v >> 24);
			*out_size = size;
			return out;
		}
	}
}
