/* KiriKiri games next to 3DVN's own: see kirikiri.h. */
#include "kirikiri.h"

#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include "stb_image.h"   /* stbi_zlib_decode_buffer (the implementation is in main.c) */

#ifdef VN_KIRIKIRI
#include <errno.h>
#include <signal.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

/* ---------- finding games ---------- */

static int is_file(const char *path)
{
	struct stat info;
	return stat(path, &info) == 0 && S_ISREG(info.st_mode);
}

/* A Windows program with an XP3 archive appended: KiriKiri looks for the archive's signature
   at 16-byte steps after the program ("XP3\r\n \n\x1a\x8b\x67\x01"). */
static int exe_has_xp3(const char *path)
{
	static const unsigned char signature[11] = {'X', 'P', '3', 0x0d, 0x0a, 0x20, 0x0a, 0x1a, 0x8b, 0x67, 0x01};
	FILE *file = fopen(path, "rb");
	if (file == NULL) return 0;
	unsigned char head[2] = {0, 0};
	int found = 0;
	if (fread(head, 1, 2, file) == 2 && head[0] == 'M' && head[1] == 'Z') {
		static unsigned char block[65536];
		long offset = 0;
		/* the program part of a KiriKiri .exe is a few MB; the data follows it */
		while (!found && offset < 64L * 1024 * 1024 && fseek(file, offset, SEEK_SET) == 0) {
			size_t got = fread(block, 1, sizeof(block), file);
			if (got < sizeof(signature)) break;
			for (size_t at = 0; at + sizeof(signature) <= got; at += 16) {
				if (block[at] == 'X' && !memcmp(block + at, signature, sizeof(signature))) {
					found = 1;
					break;
				}
			}
			offset += (long)sizeof(block);
		}
	}
	fclose(file);
	return found;
}

int kirikiri_game_target(const char *dir, char *target, size_t size)
{
	char path[600];
	snprintf(path, sizeof(path), "%s/startup.tjs", dir);
	if (is_file(path)) {   /* laid out by prepare_game.py: the folder is the project */
		snprintf(target, size, "%s/", dir);
		return 1;
	}
	snprintf(path, sizeof(path), "%s/data.xp3", dir);
	if (is_file(path)) {
		snprintf(target, size, "%s", path);
		return 1;
	}
	DIR *folder = opendir(dir);
	if (folder == NULL) return 0;
	struct dirent *entry;
	int found = 0;
	while (!found && (entry = readdir(folder)) != NULL) {
		size_t length = strlen(entry->d_name);
		if (length < 5 || strcasecmp(entry->d_name + length - 4, ".exe") != 0) continue;
		if (!strncasecmp(entry->d_name, "uninst", 6)) continue;
		snprintf(path, sizeof(path), "%s/%s", dir, entry->d_name);
		if (is_file(path) && exe_has_xp3(path)) {
			snprintf(target, size, "%s", path);
			found = 1;
		}
	}
	closedir(folder);
	return found;
}

/* ---------- starting the engine ---------- */

#ifdef VN_KIRIKIRI
static pid_t child = -1;

static int find_engine(char *out, size_t size)
{
	const char *chosen = getenv("VN_KIRIKIRI");
	if (chosen != NULL && chosen[0] != '\0') {
		snprintf(out, size, "%s", chosen);
		return access(out, X_OK) == 0;
	}
	char self[512];
	ssize_t length = readlink("/proc/self/exe", self, sizeof(self) - 1);
	if (length <= 0) return 0;
	self[length] = '\0';
	char *slash = strrchr(self, '/');
	if (slash == NULL) return 0;
	*slash = '\0';
	static const char *const places[] = {"%s/krkrsdl2", "%s/kirikiri/krkrsdl2"};
	for (int i = 0; i < 2; ++i) {
		snprintf(out, size, places[i], self);
		if (access(out, X_OK) == 0) return 1;
	}
	return 0;
}

int kirikiri_launch(const char *target, const char *datapath, const char *args, char *error, size_t error_size)
{
	char engine[600];
	if (child > 0) {
		snprintf(error, error_size, "the KiriKiri engine is already running");
		return 0;
	}
	if (!find_engine(engine, sizeof(engine))) {
		snprintf(error, error_size, "KiriKiri engine (krkrsdl2) not found next to 3DVN; set VN_KIRIKIRI");
		return 0;
	}
	char option[700];
	snprintf(option, sizeof(option), "-datapath=%s", datapath);
	char words[512];
	snprintf(words, sizeof(words), "%s", args != NULL ? args : "");
	char *argv[24];
	int argc = 0;
	argv[argc++] = engine;
	argv[argc++] = (char *)target;
	argv[argc++] = option;
	for (char *word = strtok(words, " \t\r\n"); word != NULL && argc < 23; word = strtok(NULL, " \t\r\n")) {
		argv[argc++] = word;
	}
	argv[argc] = NULL;
	fflush(NULL);
	pid_t pid = fork();
	if (pid < 0) {
		snprintf(error, error_size, "could not start the KiriKiri engine: %s", strerror(errno));
		return 0;
	}
	if (pid == 0) {
		execv(engine, argv);
		_exit(127);
	}
	child = pid;
	return 1;
}

int kirikiri_running(int *status)
{
	if (child <= 0) return 0;
	int result = 0;
	pid_t done = waitpid(child, &result, WNOHANG);
	if (done == 0) return 1;
	child = -1;
	if (status != NULL) *status = WIFEXITED(result) ? WEXITSTATUS(result) : -1;
	return 0;
}
#else
int kirikiri_launch(const char *target, const char *datapath, const char *args, char *error, size_t error_size)
{
	(void)target; (void)datapath; (void)args;
	snprintf(error, error_size, "KiriKiri games play on PC only");
	return 0;
}

int kirikiri_running(int *status)
{
	(void)status;
	return 0;
}
#endif

/* ---------- reading saves ---------- */

/* UTF-16LE code units to UTF-8 (surrogate pairs joined). */
static char *utf16_to_utf8(const unsigned short *units, size_t count)
{
	char *out = malloc(count * 3 + 1), *o = out;
	if (out == NULL) return NULL;
	for (size_t i = 0; i < count; ++i) {
		unsigned c = units[i];
		if (c >= 0xD800 && c < 0xDC00 && i + 1 < count && units[i + 1] >= 0xDC00 && units[i + 1] < 0xE000) {
			c = 0x10000 + ((c - 0xD800) << 10) + (units[++i] - 0xDC00);
		}
		if (c < 0x80) {
			*o++ = (char)c;
		} else if (c < 0x800) {
			*o++ = (char)(0xC0 | c >> 6);
			*o++ = (char)(0x80 | (c & 0x3F));
		} else if (c < 0x10000) {
			*o++ = (char)(0xE0 | c >> 12);
			*o++ = (char)(0x80 | ((c >> 6) & 0x3F));
			*o++ = (char)(0x80 | (c & 0x3F));
		} else {
			*o++ = (char)(0xF0 | c >> 18);
			*o++ = (char)(0x80 | ((c >> 12) & 0x3F));
			*o++ = (char)(0x80 | ((c >> 6) & 0x3F));
			*o++ = (char)(0x80 | (c & 0x3F));
		}
	}
	*o = '\0';
	return out;
}

static char *utf16_bytes_to_utf8(const unsigned char *bytes, size_t size, int mode)
{
	size_t count = size / 2;
	unsigned short *units = malloc((count ? count : 1) * sizeof(unsigned short));
	if (units == NULL) return NULL;
	for (size_t i = 0; i < count; ++i) {
		unsigned c = (unsigned)bytes[2 * i] | (unsigned)bytes[2 * i + 1] << 8;
		if (mode == 0 && c >= 0x20) c ^= ((c & 0xFE) << 8) ^ 1;                 /* "simple crypt" */
		else if (mode == 1) c = ((c & 0xAAAA) >> 1) | ((c & 0x5555) << 1);      /* bit swap */
		units[i] = (unsigned short)c;
	}
	char *text = utf16_to_utf8(units, count);
	free(units);
	return text;
}

static unsigned long long little64(const unsigned char *p)
{
	unsigned long long value = 0;
	for (int i = 7; i >= 0; --i) value = value << 8 | p[i];
	return value;
}

char *kirikiri_read_save(const char *path)
{
	FILE *file = fopen(path, "rb");
	if (file == NULL) return NULL;
	fseek(file, 0, SEEK_END);
	long length = ftell(file);
	fseek(file, 0, SEEK_SET);
	if (length <= 0 || length > 64L * 1024 * 1024) {
		fclose(file);
		return NULL;
	}
	unsigned char *data = malloc((size_t)length);
	size_t size = data != NULL ? fread(data, 1, (size_t)length, file) : 0;
	fclose(file);
	if (data == NULL) return NULL;
	const unsigned char *at = data;
	/* a save slot with a thumbnail: a .bmp, the data after it */
	if (size > 6 && at[0] == 'B' && at[1] == 'M') {
		size_t image = (size_t)at[2] | (size_t)at[3] << 8 | (size_t)at[4] << 16 | (size_t)at[5] << 24;
		if (image < size) {
			at += image;
			size -= image;
		}
	}
	char *text = NULL;
	if (size >= 5 && at[0] == 0xFE && at[1] == 0xFE && at[3] == 0xFF && at[4] == 0xFE) {
		int mode = at[2];
		if (mode == 2 && size >= 21) {   /* zlib: compressed and original sizes, then the data */
			unsigned long long packed = little64(at + 5), original = little64(at + 13);
			if (packed <= size - 21 && original > 0 && original < 256ULL * 1024 * 1024) {
				unsigned char *plain = malloc((size_t)original);
				if (plain != NULL) {
					int got = stbi_zlib_decode_buffer((char *)plain, (int)original, (const char *)at + 21, (int)packed);
					if (got > 0) text = utf16_bytes_to_utf8(plain, (size_t)got, -1);
					free(plain);
				}
			}
		} else if (mode == 0 || mode == 1) {
			text = utf16_bytes_to_utf8(at + 5, size - 5, mode);
		}
	} else if (size >= 2 && at[0] == 0xFF && at[1] == 0xFE) {
		text = utf16_bytes_to_utf8(at + 2, size - 2, -1);
	} else {
		size_t skip = size >= 3 && at[0] == 0xEF && at[1] == 0xBB && at[2] == 0xBF ? 3 : 0;
		text = malloc(size - skip + 1);
		if (text != NULL) {
			memcpy(text, at + skip, size - skip);
			text[size - skip] = '\0';
		}
	}
	free(data);
	return text;
}

/* A small reader for TJS2 structure text: (const) %[ "key" => value, ... ], [ ... ],
   "strings", numbers (also 0x1.8p-1 hex floats), void, true/false, <% octets %>,
   comments. */
static const char *skip_space(const char *p)
{
	for (;;) {
		while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n' || *p == ',') ++p;
		if (p[0] == '/' && p[1] == '*') {
			const char *end = strstr(p + 2, "*/");
			p = end != NULL ? end + 2 : p + strlen(p);
		} else if (p[0] == '/' && p[1] == '/') {
			while (*p && *p != '\n') ++p;
		} else if (!strncmp(p, "(const)", 7)) {
			p += 7;
		} else {
			return p;
		}
	}
}

/* Skips a string at p (its quote); copies its text (escapes kept simple) to out. */
static const char *read_string(const char *p, char *out, size_t size)
{
	char quote = *p++;
	size_t used = 0;
	while (*p && *p != quote) {
		char c = *p++;
		if (c == '\\' && *p) {
			c = *p++;
			if (c == 'n') c = '\n';
			else if (c == 't') c = '\t';
		}
		if (out != NULL && used + 1 < size) out[used++] = c;
	}
	if (out != NULL && size > 0) out[used] = '\0';
	return *p ? p + 1 : p;
}

/* Reads (or skips) the value at p. When `path` is empty and the value is a number, *found
   and *value are set; otherwise the dictionary's key that starts `path` is followed. */
static const char *read_value(const char *p, const char *path, int *found, double *value, int depth)
{
	p = skip_space(p);
	if (depth > 64) return p + strlen(p);
	if (p[0] == '%' && p[1] == '[') {
		p += 2;
		const char *dot = strchr(path, '.');
		size_t first = dot != NULL ? (size_t)(dot - path) : strlen(path);
		for (;;) {
			p = skip_space(p);
			if (*p == ']') return p + 1;
			if (*p != '"' && *p != '\'') return p + strlen(p);   /* not a structure we know */
			char key[256];
			p = read_string(p, key, sizeof(key));
			p = skip_space(p);
			if (p[0] == '=' && p[1] == '>') p += 2;
			int match = path[0] != '\0' && strlen(key) == first && !strncmp(key, path, first);
			p = read_value(p, match ? (dot != NULL ? dot + 1 : "") : "\x01", match ? found : NULL, value, depth + 1);
		}
	}
	if (*p == '[') {
		++p;
		for (;;) {
			p = skip_space(p);
			if (*p == ']') return p + 1;
			if (*p == '\0') return p;
			p = read_value(p, "\x01", NULL, value, depth + 1);
		}
	}
	if (*p == '"' || *p == '\'') return read_string(p, NULL, 0);
	if (p[0] == '<' && p[1] == '%') {
		const char *end = strstr(p, "%>");
		return end != NULL ? end + 2 : p + strlen(p);
	}
	const char *start = p;
	while (*p && *p != ',' && *p != ']' && *p != '\n' && *p != '\r' && !(p[0] == '/' && p[1] == '*')) ++p;
	if (found != NULL && path[0] == '\0') {
		char word[64];
		size_t length = (size_t)(p - start);
		while (length > 0 && start[length - 1] == ' ') --length;
		if (length >= sizeof(word)) length = sizeof(word) - 1;
		memcpy(word, start, length);
		word[length] = '\0';
		char *end = NULL;
		double number = 0.0;
		if (!strcmp(word, "true")) number = 1.0, end = word + 4;
		else if (!strcmp(word, "false")) number = 0.0, end = word + 5;
		else if (word[0] != '\0') number = strtod(word, &end);   /* hex floats too (C99) */
		if (end != NULL && end != word && *end == '\0') {
			*found = 1;
			*value = number;
		}
	}
	return p;
}

int kirikiri_save_number(const char *text, const char *path, double *value)
{
	if (text == NULL || path == NULL || path[0] == '\0') return 0;
	if (!strncmp(path, "sf.", 3)) path += 3;   /* KAG scripts' name for the system flags */
	int found = 0;
	double number = 0.0;
	read_value(text, path, &found, &number, 0);
	if (found && value != NULL) *value = number;
	return found;
}
