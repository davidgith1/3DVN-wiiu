/* KiriKiri XP3 archives read in place (source/xp3.c):
     make -C tests test_xp3;  build/tests/test_xp3 [GAME_FOLDER [LOOSE_SCENARIO_FOLDER]]
   Always: a small archive built in (written next to the program and read back): a file in a
   zlib-compressed segment, encrypted as G-Senjou's Steam release is (sys.tpm: bytes from offset 5
   XORed with (adler32 >> 12) & 0xff), and a stored plain one; the index zlib-compressed.
   With GAME_FOLDER (an installed game: data.xp3, patch*.xp3): every file of its data.xp3 and
   patches decrypts to its checksum, its scenario files read through xp3_game_read and its save
   name (dataName) is found in its scripts (kirikiri_game_data_names); with
   LOOSE_SCENARIO_FOLDER (an unpacked copy's data/scenario/, UTF-8), each one's text is that file's. */
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#include "stb_image.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "kirikiri_save.h"
#include "xp3.h"
#include "greatest.h"
#include "test_common.h"

/* written by a Python script with zlib and tools/xp3.py's xor_tail (and read back by tools/xp3.py) */
static const unsigned char fixture[] = {
	0x58, 0x50, 0x33, 0x0d, 0x0a, 0x20, 0x0a, 0x1a, 0x8b, 0x67, 0x01, 0xc1, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x78, 0xda, 0x2d, 0x8e, 0x3f, 0x0b, 0xc2, 0x30, 0x10, 0xc5, 0xa3, 0x60, 0x1d,
	0x02, 0xa5, 0x25, 0x62, 0xa9, 0x4d, 0xe2, 0xac, 0x8b, 0xb3, 0x8a, 0x93, 0xb3, 0x58, 0x0a, 0x6e,
	0xc5, 0xcf, 0x20, 0x6f, 0xea, 0xa7, 0x57, 0x7f, 0x09, 0xe5, 0x38, 0xf2, 0xf2, 0xfe, 0xdc, 0xdd,
	0xef, 0x7b, 0x34, 0x1f, 0xdd, 0x55, 0x6a, 0xd2, 0x41, 0x5e, 0x7b, 0x0d, 0x2a, 0xf4, 0x54, 0xaf,
	0xb3, 0xac, 0x82, 0xd6, 0x5a, 0xd0, 0xad, 0x1a, 0x98, 0x13, 0x7d, 0x01, 0x45, 0x2a, 0x68, 0xcc,
	0xf5, 0x80, 0x4b, 0xb9, 0x25, 0xea, 0xa4, 0x2b, 0xd9, 0x17, 0x89, 0x01, 0xdd, 0xe3, 0xb2, 0xa0,
	0x28, 0x07, 0xdb, 0x80, 0x6e, 0xaa, 0x41, 0x41, 0x15, 0x3f, 0xa3, 0x37, 0x8c, 0x05, 0x15, 0xb3,
	0x3b, 0x39, 0x6a, 0xbc, 0x9e, 0xd7, 0x91, 0x32, 0x30, 0x4e, 0xdb, 0x3c, 0x63, 0x03, 0x4e, 0x7b,
	0xd3, 0x6d, 0xbb, 0xec, 0xac, 0xd0, 0x3b, 0x36, 0xb5, 0x60, 0x4f, 0xde, 0xcc, 0x8a, 0xc9, 0xf9,
	0x15, 0x9a, 0x27, 0x3b, 0x72, 0x5b, 0xcc, 0x97, 0xfd, 0x01, 0x28, 0x3d, 0x46, 0x85, 0x70, 0x6c,
	0x61, 0x69, 0x6e, 0x20, 0x74, 0x65, 0x78, 0x74, 0x2c, 0x20, 0x73, 0x74, 0x6f, 0x72, 0x65, 0x64,
	0x0a, 0x01, 0x75, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xf0, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x78, 0xda, 0x73, 0xcb, 0xcc, 0x49, 0x2d, 0x61, 0x80, 0x80, 0xcc, 0xbc, 0xb4, 0x7c,
	0x03, 0x06, 0x38, 0x68, 0x78, 0x01, 0x65, 0xcc, 0x86, 0xd2, 0xbc, 0x0c, 0xc5, 0x0c, 0xc9, 0x0c,
	0xa9, 0x0c, 0x79, 0x0c, 0x89, 0x0c, 0x45, 0x0c, 0x99, 0x0c, 0xf9, 0x0c, 0xfa, 0x40, 0x96, 0x1e,
	0x43, 0x36, 0x50, 0xbc, 0x38, 0x35, 0x3d, 0x57, 0x06, 0xaa, 0x8e, 0x11, 0x88, 0x85, 0xa1, 0x6c,
	0x74, 0x33, 0x12, 0x53, 0x72, 0x8a, 0x58, 0xa0, 0x6c, 0x7f, 0xcd, 0x74, 0x75, 0x37, 0xa0, 0xfd,
	0x29, 0x48, 0xf6, 0x2b, 0x20, 0xec, 0x87, 0x9b, 0x01, 0xa3, 0x59, 0x19, 0x92, 0x80, 0xb6, 0x95,
	0x30, 0x54, 0x00, 0x31, 0xb2, 0x7d, 0x20, 0xb0, 0x0e, 0x87, 0x1e, 0x64, 0xfb, 0x1e, 0xb2, 0xdd,
	0x76, 0x07, 0x00, 0x9d, 0xd3, 0x1c, 0xf4,
};

static const char *program;

/* a small archive built in, written next to the program and read back */
TEST builtin_archive(void)
{
	char path[600];
	snprintf(path, sizeof(path), "%s.xp3", program);
	FILE *file = fopen(path, "wb");
	ASSERT(file != NULL);
	fwrite(fixture, 1, sizeof(fixture), file);
	fclose(file);
	Xp3Archive *archive = xp3_open(path);
	ASSERT(archive != NULL);
	ASSERT(xp3_count(archive) == 2);
	int ks = xp3_find(archive, "SCENARIO/A.KS"), txt = xp3_find(archive, "b.txt");
	ASSERT(ks == 0 && txt == 1 && xp3_find(archive, "a.ks") < 0);
	ASSERT(!strcmp(xp3_name(archive, 0), "scenario/a.ks"));
	size_t size = 0;
	unsigned char *data = xp3_read(archive, ks, &size);
	char *text = data != NULL ? kirikiri_decode_save(data, size) : NULL;   /* UTF-16LE with a BOM */
	ASSERT(size == 232);
	ASSERT(text != NULL && strstr(text, "[nm t=\"Kyousuke\"]\"Hello...?\"[np]\nIt's only late October") != NULL);
	free(text);
	free(data);
	data = xp3_read(archive, txt, &size);
	ASSERT(data != NULL && size == 19 && !memcmp(data, "plain text, stored\n", 19));
	free(data);
	xp3_close(archive);
	/* a damaged file fails its checksum: NULL, not wrong data */
	unsigned char broken[sizeof(fixture)];
	memcpy(broken, fixture, sizeof(broken));
	broken[0x15] ^= 0x40;   /* inside a.ks's compressed data (from offset 19) */
	file = fopen(path, "wb");
	fwrite(broken, 1, sizeof(broken), file);
	fclose(file);
	archive = xp3_open(path);
	ASSERT(archive != NULL);
	data = xp3_read(archive, xp3_find(archive, "scenario/a.ks"), &size);
	ASSERT(data == NULL);
	free(data);
	xp3_close(archive);
	remove(path);
	/* not an archive */
	ASSERT(xp3_open(program) == NULL);
	PASS();
}

/* an installed game: data.xp3 and patches, optionally against an unpacked copy's scenario */
TEST game(const char *dir, const char *loose)
{
	Xp3Archive *archives[16];
	int count = xp3_game_archives(dir, archives, 16), files = 0, bad = 0, scenarios = 0, same = 0;
	ASSERT(count > 0);
	for (int a = 0; a < count; ++a) {
		for (int i = 0; i < xp3_count(archives[a]); ++i) {
			const char *name = xp3_name(archives[a], i);
			if (!strncmp(name, "$$$", 3)) continue;   /* the "protected archive" notice */
			size_t size;
			unsigned char *data = xp3_read(archives[a], i, &size);
			++files;
			if (data == NULL) {
				printf("can't read %s\n", name);
				++bad;
			}
			free(data);
		}
	}
	printf("%s: %d archives, %d files, %d unreadable\n", dir, count, files, bad);
	ASSERT(bad == 0);
	/* the scenario files, as the save bridge reads them (main.c: bridge_scenario) */
	for (int i = 0; i < xp3_count(archives[0]); ++i) {
		const char *name = xp3_name(archives[0], i);
		size_t length = strlen(name);
		if (strncmp(name, "scenario/", 9) != 0 || length < 4 || strcmp(name + length - 3, ".ks")) continue;
		size_t size;
		unsigned char *data = xp3_game_read(dir, name, &size);
		char *text = data != NULL ? kirikiri_decode_save(data, size) : NULL;
		ASSERT(text != NULL);
		++scenarios;
		if (loose != NULL && text != NULL) {
			char path[800];
			snprintf(path, sizeof(path), "%s/%s", loose, name + 9);
			unsigned char *want = kirikiri_read_file(path, &size);
			char *want_text = want != NULL ? kirikiri_decode_save(want, size) : NULL;
			if (want_text != NULL && !strcmp(want_text, text)) ++same;
			else printf("differs from the loose file: %s\n", name);
			free(want_text);
			free(want);
		}
		free(text);
		free(data);
	}
	printf("scenario files: %d", scenarios);
	if (loose != NULL) printf(", %d the same as in %s", same, loose);
	printf("\n");
	ASSERT(scenarios > 0 && (loose == NULL || same == scenarios));
	ASSERT(xp3_game_read(dir, "no-such-file.ks", &(size_t){0}) == NULL);
	/* the save name (KAG's dataName) from the archives' scripts */
	char names[8][64];
	int found = kirikiri_game_data_names(dir, names, 8);
	printf("dataName:");
	for (int i = 0; i < found; ++i) printf(" %s", names[i]);
	printf("\n");
	ASSERT(found > 0);
	PASS();
}

GREATEST_MAIN_DEFS();

int main(int argc, char **argv)
{
	program = argv[0];
	GREATEST_MAIN_BEGIN();
	RUN_TEST(builtin_archive);
	int i = 0;
	if (next_data_arg(argc, argv, &i)) {
		const char *dir = argv[i];
		const char *loose = next_data_arg(argc, argv, &i) ? argv[i] : NULL;
		RUN_TESTp(game, dir, loose);
	}
	GREATEST_MAIN_END();
}
