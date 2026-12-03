/* KiriKiri XP3 archives, read in place: see xp3.h. */
#define _FILE_OFFSET_BITS 64
#include "xp3.h"

#include <ctype.h>
#include <dirent.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/types.h>

#include "stb_image.h"   /* stbi_zlib_decode_buffer (the implementation is in main.c / the tests) */

#define XP3_MAX_FILE (256u * 1024 * 1024)

typedef struct {
	uint32_t flags;
	uint64_t start, size, packed;
} Xp3Segment;

typedef struct {
	char *name;
	uint64_t size;
	uint32_t adler;
	int has_adler;
	int segment_count;
	Xp3Segment *segments;
} Xp3Entry;

struct Xp3Archive {
	FILE *file;
	int count;
	Xp3Entry *entries;
};

static const unsigned char xp3_signature[11] = {'X', 'P', '3', 0x0d, 0x0a, 0x20, 0x0a, 0x1a, 0x8b, 0x67, 0x01};

static uint64_t le64(const unsigned char *p)
{
	uint64_t v = 0;
	for (int i = 7; i >= 0; --i) v = (v << 8) | p[i];
	return v;
}

static uint32_t le32(const unsigned char *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint32_t adler32(const unsigned char *data, size_t size)
{
	uint32_t a = 1, b = 0;
	while (size > 0) {
		size_t block = size < 5552 ? size : 5552;
		size -= block;
		while (block--) {
			a += *data++;
			b += a;
		}
		a %= 65521;
		b %= 65521;
	}
	return (b << 16) | a;
}

static int read_at(FILE *file, uint64_t offset, void *buffer, size_t size)
{
#if defined(__ANDROID__) && !defined(__LP64__) && __ANDROID_API__ < 24
	/* 32-bit Android before API 24 has no 64-bit fseeko: archives up to 2 GB */
	if (offset > 0x7fffffffu) return 0;
	return fseek(file, (long)offset, SEEK_SET) == 0 && fread(buffer, 1, size, file) == size;
#else
	return fseeko(file, (off_t)offset, SEEK_SET) == 0 && fread(buffer, 1, size, file) == size;
#endif
}

/* zlib data of a known original size; NULL on error */
static unsigned char *inflate_known(const unsigned char *in, uint64_t in_size, uint64_t out_size)
{
	if (in_size > 0x7fffffff || out_size > XP3_MAX_FILE) return NULL;
	unsigned char *out = malloc((size_t)out_size + 1);
	if (out == NULL) return NULL;
	int got = stbi_zlib_decode_buffer((char *)out, (int)out_size, (const char *)in, (int)in_size);
	if (got < 0 || (uint64_t)got != out_size) {
		free(out);
		return NULL;
	}
	return out;
}

/* UTF-16LE (count units) to UTF-8, "\\" as "/" */
static char *utf16_name(const unsigned char *p, size_t count)
{
	char *out = malloc(count * 3 + 1), *o = out;
	if (out == NULL) return NULL;
	for (size_t i = 0; i < count; ++i) {
		uint32_t c = p[i * 2] | (p[i * 2 + 1] << 8);
		if (c >= 0xd800 && c < 0xdc00 && i + 1 < count) {
			uint32_t low = p[i * 2 + 2] | (p[i * 2 + 3] << 8);
			if (low >= 0xdc00 && low < 0xe000) {
				c = 0x10000 + ((c - 0xd800) << 10) + (low - 0xdc00);
				++i;
			}
		}
		if (c == '\\') c = '/';
		if (c < 0x80) {
			*o++ = (char)c;
		} else if (c < 0x800) {
			*o++ = (char)(0xc0 | (c >> 6));
			*o++ = (char)(0x80 | (c & 0x3f));
		} else if (c < 0x10000) {
			*o++ = (char)(0xe0 | (c >> 12));
			*o++ = (char)(0x80 | ((c >> 6) & 0x3f));
			*o++ = (char)(0x80 | (c & 0x3f));
		} else {
			/* 4 bytes; the buffer has room: a surrogate pair took 2 units (6 bytes) */
			*o++ = (char)(0xf0 | (c >> 18));
			*o++ = (char)(0x80 | ((c >> 12) & 0x3f));
			*o++ = (char)(0x80 | ((c >> 6) & 0x3f));
			*o++ = (char)(0x80 | (c & 0x3f));
		}
	}
	*o = '\0';
	return out;
}

static int parse_index(Xp3Archive *archive, const unsigned char *index, uint64_t size)
{
	int capacity = 0;
	uint64_t pos = 0;
	while (pos + 12 <= size) {
		uint64_t chunk = le64(index + pos + 4);
		const unsigned char *body = index + pos + 12;
		if (chunk > size - pos - 12) return 0;
		pos += 12 + chunk;
		if (memcmp(body - 12, "File", 4) != 0) continue;
		Xp3Entry entry;
		memset(&entry, 0, sizeof(entry));
		uint64_t inner = 0;
		while (inner + 12 <= chunk) {
			uint64_t length = le64(body + inner + 4);
			const unsigned char *data = body + inner + 12;
			/* a chunk said to be longer than what is left: what is left (G-Senjou's patch
			   archives' "info", the last chunk, claims 88 bytes for 50) */
			if (length > chunk - inner - 12) length = chunk - inner - 12;
			if (!memcmp(body + inner, "info", 4) && length >= 22) {
				size_t units = data[20] | (data[21] << 8);
				if (22 + units * 2 <= length) {
					free(entry.name);
					entry.name = utf16_name(data + 22, units);
					entry.size = le64(data + 4);
				}
			} else if (!memcmp(body + inner, "segm", 4)) {
				int count = (int)(length / 28);
				free(entry.segments);
				entry.segments = count > 0 ? calloc((size_t)count, sizeof(Xp3Segment)) : NULL;
				entry.segment_count = entry.segments != NULL ? count : 0;
				for (int i = 0; i < entry.segment_count; ++i) {
					const unsigned char *s = data + i * 28;
					entry.segments[i].flags = le32(s);
					entry.segments[i].start = le64(s + 4);
					entry.segments[i].size = le64(s + 12);
					entry.segments[i].packed = le64(s + 20);
				}
			} else if (!memcmp(body + inner, "adlr", 4) && length >= 4) {
				entry.adler = le32(data);
				entry.has_adler = 1;
			}
			inner += 12 + length;
		}
		if (entry.name == NULL) {
			free(entry.segments);
			continue;
		}
		if (archive->count == capacity) {
			capacity = capacity ? capacity * 2 : 64;
			Xp3Entry *grown = realloc(archive->entries, (size_t)capacity * sizeof(Xp3Entry));
			if (grown == NULL) {
				free(entry.name);
				free(entry.segments);
				return 0;
			}
			archive->entries = grown;
		}
		archive->entries[archive->count++] = entry;
	}
	return 1;
}

Xp3Archive *xp3_open(const char *path)
{
	FILE *file = fopen(path, "rb");
	if (file == NULL) return NULL;
	unsigned char head[19], flag = 0, sizes[16];
	unsigned char *index = NULL, *packed = NULL;
	uint64_t offset, index_size = 0;
	Xp3Archive *archive = NULL;
	if (!read_at(file, 0, head, sizeof(head)) || memcmp(head, xp3_signature, 11) != 0) goto fail;
	offset = le64(head + 11);
	if (offset == 0x17) {   /* version 2 header: the index offset is at 0x20 */
		unsigned char at[8];
		if (!read_at(file, 0x20, at, 8)) goto fail;
		offset = le64(at);
	}
	for (int hops = 0;; ++hops) {
		if (hops > 16 || !read_at(file, offset, &flag, 1)) goto fail;
		if (!(flag & 0x80)) break;
		unsigned char at[8];   /* continued at another offset */
		if (fread(at, 1, 8, file) != 8) goto fail;
		offset = le64(at);
	}
	if ((flag & 7) == 1) {
		if (fread(sizes, 1, 16, file) != 16) goto fail;
		uint64_t packed_size = le64(sizes);
		index_size = le64(sizes + 8);
		if (packed_size > XP3_MAX_FILE) goto fail;
		packed = malloc((size_t)packed_size + 1);
		if (packed == NULL || fread(packed, 1, (size_t)packed_size, file) != packed_size) goto fail;
		index = inflate_known(packed, packed_size, index_size);
	} else {
		if (fread(sizes, 1, 8, file) != 8) goto fail;
		index_size = le64(sizes);
		if (index_size > XP3_MAX_FILE) goto fail;
		index = malloc((size_t)index_size + 1);
		if (index != NULL && fread(index, 1, (size_t)index_size, file) != index_size) {
			free(index);
			index = NULL;
		}
	}
	if (index == NULL) goto fail;
	archive = calloc(1, sizeof(Xp3Archive));
	if (archive == NULL) goto fail;
	archive->file = file;
	if (!parse_index(archive, index, index_size)) {
		xp3_close(archive);
		archive = NULL;
		file = NULL;
		goto fail;
	}
	free(index);
	free(packed);
	return archive;
fail:
	free(index);
	free(packed);
	if (file != NULL) fclose(file);
	return NULL;
}

void xp3_close(Xp3Archive *archive)
{
	if (archive == NULL) return;
	for (int i = 0; i < archive->count; ++i) {
		free(archive->entries[i].name);
		free(archive->entries[i].segments);
	}
	free(archive->entries);
	if (archive->file != NULL) fclose(archive->file);
	free(archive);
}

int xp3_count(const Xp3Archive *archive)
{
	return archive != NULL ? archive->count : 0;
}

const char *xp3_name(const Xp3Archive *archive, int index)
{
	return archive != NULL && index >= 0 && index < archive->count ? archive->entries[index].name : NULL;
}

int xp3_find(const Xp3Archive *archive, const char *name)
{
	if (archive == NULL) return -1;
	while (*name == '/') ++name;
	for (int i = 0; i < archive->count; ++i) {
		const char *stored = archive->entries[i].name;
		while (*stored == '/') ++stored;
		const char *a = stored, *b = name;
		while (*a && *b && (tolower((unsigned char)*a) == tolower((unsigned char)*b) ||
			((*a == '/' || *a == '\\') && (*b == '/' || *b == '\\')))) {
			++a;
			++b;
		}
		if (*a == '\0' && *b == '\0') return i;
	}
	return -1;
}

unsigned char *xp3_read(Xp3Archive *archive, int index, size_t *size)
{
	if (archive == NULL || index < 0 || index >= archive->count) return NULL;
	const Xp3Entry *entry = &archive->entries[index];
	uint64_t total = 0;
	for (int i = 0; i < entry->segment_count; ++i) total += entry->segments[i].size;
	if (total > XP3_MAX_FILE) return NULL;
	unsigned char *data = malloc((size_t)total + 1);
	if (data == NULL) return NULL;
	uint64_t at = 0;
	for (int i = 0; i < entry->segment_count; ++i) {
		const Xp3Segment *s = &entry->segments[i];
		if (s->size > total - at || s->packed > XP3_MAX_FILE) goto fail;
		if (s->flags & 7) {
			unsigned char *packed = malloc((size_t)s->packed + 1);
			unsigned char *plain = packed != NULL && read_at(archive->file, s->start, packed, (size_t)s->packed)
				? inflate_known(packed, s->packed, s->size) : NULL;
			free(packed);
			if (plain == NULL) goto fail;
			memcpy(data + at, plain, (size_t)s->size);
			free(plain);
		} else if (s->packed != s->size || !read_at(archive->file, s->start, data + at, (size_t)s->size)) {
			goto fail;
		}
		at += s->size;
	}
	data[total] = '\0';
	if (entry->has_adler && adler32(data, (size_t)total) != entry->adler) {
		/* G-Senjou's Steam release (sys.tpm): from offset 5 on, XORed with a byte of the checksum */
		unsigned char key = (unsigned char)(entry->adler >> 12);
		for (uint64_t i = 5; i < total; ++i) data[i] ^= key;
		if (adler32(data, (size_t)total) != entry->adler) goto fail;
	}
	*size = (size_t)total;
	return data;
fail:
	free(data);
	return NULL;
}

/* ---------- a game folder ---------- */

#define XP3_GAME_MAX 16
static char game_dir[700];
static Xp3Archive *game_archives[XP3_GAME_MAX];   /* data.xp3, then patch, patch2, ... */
static int game_count = -1;

static int patch_number(const char *name)
{
	/* patch.xp3 = 1, patch2.xp3 = 2, ...; -1 if not a patch archive */
	if (strncasecmp(name, "patch", 5) != 0) return -1;
	const char *p = name + 5;
	int number = 0, digits = 0;
	while (isdigit((unsigned char)*p)) {
		number = number * 10 + (*p++ - '0');
		++digits;
	}
	if (strcasecmp(p, ".xp3") != 0) return -1;
	return digits ? number : 1;
}

static int game_open(const char *dir)
{
	if (game_count >= 0 && strcmp(game_dir, dir) == 0) return game_count;
	for (int i = 0; i < game_count; ++i) xp3_close(game_archives[i]);
	game_count = 0;
	snprintf(game_dir, sizeof(game_dir), "%s", dir);
	DIR *folder = opendir(dir);
	if (folder == NULL) return 0;
	char data_name[256] = "", patch_names[XP3_GAME_MAX - 1][256];
	int patch_numbers[XP3_GAME_MAX - 1], patches = 0;
	struct dirent *found;
	while ((found = readdir(folder)) != NULL) {
		if (strlen(found->d_name) >= 256) continue;
		int number = patch_number(found->d_name);
		if (!strcasecmp(found->d_name, "data.xp3")) {
			snprintf(data_name, sizeof(data_name), "%s", found->d_name);
		} else if (number >= 0 && patches < XP3_GAME_MAX - 1) {
			int at = patches++;   /* sorted by number as they come */
			while (at > 0 && patch_numbers[at - 1] > number) {
				patch_numbers[at] = patch_numbers[at - 1];
				memcpy(patch_names[at], patch_names[at - 1], 256);
				--at;
			}
			patch_numbers[at] = number;
			snprintf(patch_names[at], 256, "%s", found->d_name);
		}
	}
	closedir(folder);
	if (data_name[0] == '\0') return 0;
	char path[1000 + 256];
	snprintf(path, sizeof(path), "%.900s/%.255s", dir, data_name);
	if ((game_archives[0] = xp3_open(path)) == NULL) return 0;
	game_count = 1;
	for (int i = 0; i < patches; ++i) {
		snprintf(path, sizeof(path), "%.900s/%.255s", dir, patch_names[i]);
		Xp3Archive *patch = xp3_open(path);
		if (patch != NULL) game_archives[game_count++] = patch;
	}
	return game_count;
}

int xp3_game_archives(const char *dir, Xp3Archive **archives, int max)
{
	int count = game_open(dir);
	if (count > max) count = max;
	for (int i = 0; i < count; ++i) archives[i] = game_archives[i];
	return count;
}

unsigned char *xp3_game_read(const char *dir, const char *storage, size_t *size)
{
	int count = game_open(dir);
	if (count == 0) return NULL;
	const char *base = strrchr(storage, '/');
	base = base != NULL ? base + 1 : storage;
	for (int i = count - 1; i >= 1; --i) {   /* the newest patch first */
		int index = xp3_find(game_archives[i], storage);
		if (index < 0) index = xp3_find(game_archives[i], base);
		if (index >= 0) return xp3_read(game_archives[i], index, size);
	}
	int index = xp3_find(game_archives[0], storage);
	return index >= 0 ? xp3_read(game_archives[0], index, size) : NULL;
}
