/* Engine saves (source/engine_saves.c): times.txt, the NScripter save file merges.
     cc -O1 -Isource -o /tmp/test_engine_saves tests/test_engine_saves.c source/engine_saves.c
     /tmp/test_engine_saves [GAME_SAVE_FOLDER]
   Built-in cases; with a folder (a copy of an NScripter game's saves: gloval.sav,
   NScrflog.dat, kidoku.dat), each file merged with itself must come back the same, and a
   flag set in a copy must win the merge either way round. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "engine_saves.h"

static int failures;
#define CHECK(cond) do { if (!(cond)) { fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #cond); ++failures; } } while (0)

static unsigned char *slurp(const char *path, size_t *size)
{
	FILE *f = fopen(path, "rb");
	if (!f) return NULL;
	fseek(f, 0, SEEK_END);
	*size = (size_t)ftell(f);
	fseek(f, 0, SEEK_SET);
	unsigned char *d = malloc(*size + 1);
	if (fread(d, 1, *size, f) != *size) { free(d); d = NULL; }
	fclose(f);
	return d;
}

/* a gloval.sav of n variables: numbers and strings given */
static unsigned char *globals(const int *values, const char *const *texts, int n, size_t *size)
{
	unsigned char *out = malloc(4096);
	size_t used = 0;
	for (int i = 0; i < n; ++i) {
		unsigned v = (unsigned)values[i];
		out[used++] = (unsigned char)v; out[used++] = (unsigned char)(v >> 8);
		out[used++] = (unsigned char)(v >> 16); out[used++] = (unsigned char)(v >> 24);
		size_t l = strlen(texts[i]);
		memcpy(out + used, texts[i], l + 1);
		used += l + 1;
	}
	*size = used;
	return out;
}

static unsigned char *flog(const char *const *names, int n, size_t *size)
{
	unsigned char *out = malloc(4096);
	size_t used = (size_t)sprintf((char *)out, "%d\n", n);
	for (int i = 0; i < n; ++i) {
		out[used++] = '"';
		for (const char *c = names[i]; *c; ++c) out[used++] = (unsigned char)(*c ^ 0x84);
		out[used++] = '"';
	}
	*size = used;
	return out;
}

static void builtin(void)
{
	/* times.txt */
	char *t = engine_times_set(NULL, "save2.dat", 200);
	CHECK(t && !strcmp(t, "200 save2.dat\n"));
	char *u = engine_times_set(t, "save10.dat", 100);
	CHECK(u && !strcmp(u, "100 save10.dat\n200 save2.dat\n"));
	char *v = engine_times_set(u, "save2.dat", 300);
	CHECK(v && !strcmp(v, "100 save10.dat\n300 save2.dat\n"));
	CHECK(engine_times_get(v, "save2.dat") == 300 && engine_times_get(v, "save10.dat") == 100);
	CHECK(engine_times_get(v, "save1.dat") == 0 && engine_times_get(NULL, "x") == 0);
	CHECK(engine_times_get("junk\n5 a b\n", "a b") == 5);
	free(t); free(u); free(v);

	/* names */
	CHECK(nscripter_slot_number("save1.dat") == 1 && nscripter_slot_number("SAVE14.DAT") == 14);
	CHECK(nscripter_slot_number("save.dat") == -1 && nscripter_slot_number("savex.dat") == -1);
	CHECK(nscripter_slot_number("save1.dat.bak") == -1 && nscripter_slot_number("gloval.sav") == -1);
	CHECK(nscripter_is_save_file("gloval.sav") && nscripter_is_save_file("NScrflog.dat") && nscripter_is_save_file("envdata"));
	CHECK(nscripter_is_save_file("kidoku.dat") && nscripter_is_save_file("save0.dat") && !nscripter_is_save_file("stdout.txt"));

	/* gloval.sav: larger number, its string; equal: local's unless empty; longer file kept */
	int av[] = {1, 0, 5, 2, 7}, bv[] = {0, 3, 5, 2, 7, 9};
	const char *at[] = {"a", "", "", "x", "loc"}, *bt[] = {"b", "B", "r", "y", "rem", "z"};
	size_t as, bs, ms;
	unsigned char *a = globals(av, at, 5, &as), *b = globals(bv, bt, 6, &bs);
	unsigned char *m = nscripter_merge_globals(a, as, b, bs, &ms);
	int ev[] = {1, 3, 5, 2, 7, 9};
	const char *et[] = {"a", "B", "r", "x", "loc", "z"};
	size_t es;
	unsigned char *e = globals(ev, et, 6, &es);
	CHECK(m && ms == es && !memcmp(m, e, es));
	int values[8];
	CHECK(nscripter_globals_read(m, ms, 200, values, 8) == 6 && values[1] == 3 && values[5] == 9 && values[6] == 0);
	size_t ss;
	unsigned char *set = nscripter_globals_set(m, ms, 200, 203, 42, &ss);
	CHECK(set && ss == ms && nscripter_globals_read(set, ss, 200, values, 8) == 6 && values[3] == 42 && values[1] == 3);
	CHECK(nscripter_globals_set(m, ms, 200, 206, 1, &ss) == NULL);   /* past the end */
	unsigned char *n = nscripter_merge_globals(NULL, 0, b, bs, &ms);
	CHECK(n && ms == bs && !memcmp(n, b, bs));
	free(a); free(b); free(m); free(e); free(set); free(n);

	/* kidoku: OR */
	unsigned char k1[] = {1, 0, 4}, k2[] = {2, 8}, kr[] = {3, 8, 4};
	unsigned char *k = nscripter_merge_kidoku(k1, 3, k2, 2, &ms);
	CHECK(k && ms == 3 && !memcmp(k, kr, 3));
	free(k);

	/* NScrflog: union, local's order first */
	const char *l1[] = {"IMAGE\\A.JPG", "WAVE\\B.WAV"}, *l2[] = {"WAVE\\B.WAV", "IMAGE\\C.JPG"};
	const char *lr[] = {"IMAGE\\A.JPG", "WAVE\\B.WAV", "IMAGE\\C.JPG"};
	size_t s1, s2, sr;
	unsigned char *f1 = flog(l1, 2, &s1), *f2 = flog(l2, 2, &s2), *fr = flog(lr, 3, &sr);
	unsigned char *f = nscripter_merge_log(f1, s1, f2, s2, &ms);
	CHECK(f && ms == sr && !memcmp(f, fr, sr));
	free(f);
	f = nscripter_merge_log(NULL, 0, f2, s2, &ms);
	CHECK(f && ms == s2 && !memcmp(f, f2, s2));
	free(f); free(f1); free(f2); free(fr);
}

static void folder(const char *dir)
{
	const char *names[] = {"gloval.sav", "NScrflog.dat", "kidoku.dat"};
	for (int i = 0; i < 3; ++i) {
		char path[600];
		size_t size, out_size;
		snprintf(path, sizeof(path), "%s/%s", dir, names[i]);
		unsigned char *data = slurp(path, &size), *out;
		if (data == NULL) continue;
		out = i == 0 ? nscripter_merge_globals(data, size, data, size, &out_size)
			: i == 1 ? nscripter_merge_log(data, size, data, size, &out_size)
			: nscripter_merge_kidoku(data, size, data, size, &out_size);
		CHECK(out && out_size == size && !memcmp(out, data, size));
		printf("%s: %zu bytes, merged with itself: %s\n", names[i], size, out && out_size == size && !memcmp(out, data, size) ? "same" : "DIFFERENT");
		if (i == 0) {
			static int values[4096];
			int count = nscripter_globals_read(data, size, 200, values, 4096), seen = 0;
			for (int v = 0; v < count && v < 4096; ++v) seen += values[v] != 0;
			printf("gloval.sav: %d variables, %d set\n", count, seen);
			size_t set_size, merged_size;
			int last = 200 + count - 1;
			unsigned char *set = nscripter_globals_set(data, size, 200, last, values[count - 1] + 5, &set_size);
			for (int side = 0; side < 2 && set != NULL; ++side) {
				unsigned char *merged = side == 0 ? nscripter_merge_globals(data, size, set, set_size, &merged_size)
					: nscripter_merge_globals(set, set_size, data, size, &merged_size);
				CHECK(merged && merged_size == set_size && !memcmp(merged, set, set_size));
				free(merged);
			}
			free(set);
		}
		free(out);
		free(data);
	}
}

int main(int argc, char **argv)
{
	builtin();
	for (int i = 1; i < argc; ++i) folder(argv[i]);
	if (failures) {
		fprintf(stderr, "%d failure(s)\n", failures);
		return 1;
	}
	printf("ok\n");
	return 0;
}
