/* KiriKiri <-> 3DVN save positions (source/kirikiri_bridge.c), on a real game and its conversion:
     cc -O1 -Isource -o /tmp/test_kirikiri_bridge tests/test_kirikiri_bridge.c source/kirikiri_bridge.c \
        source/kirikiri_save.c source/xp3.c source/gs.c source/savefile.c -lm
     /tmp/test_kirikiri_bridge KIRIKIRI_GAME CONVERTED_GAME CHAPTER [SLOT_FILE]
   e.g. gsenjou-kirikiri/ games/g-senjou-no-maou/ g01 gsst0.bmp
   KIRIKIRI_GAME may also be the game's install folder (data.xp3 and patches: the Steam release):
   the scenario is then read from its archives (source/xp3.c).
   For every saveable label (*pNN|) of scenario/CHAPTER.ks: finds its line in the converted
   ch/CHAPTER.3vs, builds a 3DVN save there, and maps that save back to a label, which must
   be the same one (or one with the same first line: labels on empty pages). Prints the
   share found and the round trips that differ. With SLOT_FILE, also shows that slot's
   position, the 3DVN line it maps to and the start scenario for KiriKiri. */
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#include "stb_image.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "kirikiri_bridge.h"
#include "xp3.h"

static char game[512];

static char *load(const char *name, void *ctx)
{
	(void)ctx;
	char path[700];
	size_t size;
	snprintf(path, sizeof(path), "%s/%s", game, name);
	return (char *)kirikiri_read_file(path, &size);
}

int main(int argc, char **argv)
{
	if (argc < 4) {
		fprintf(stderr, "usage: test_kirikiri_bridge KIRIKIRI_GAME CONVERTED_GAME CHAPTER [SLOT_FILE]\n");
		return 2;
	}
	snprintf(game, sizeof(game), "%s", argv[2]);
	char path[700], error[256];
	size_t size;
	snprintf(path, sizeof(path), "%s/scenario/%s.ks", argv[1], argv[3]);
	unsigned char *data = kirikiri_read_file(path, &size);
	if (data == NULL) {   /* a game installed with its archives (G-Senjou's Steam folder), as main.c reads it */
		snprintf(path, sizeof(path), "scenario/%s.ks", argv[3]);
		data = xp3_game_read(argv[1], path, &size);
		if (data != NULL) printf("(scenario/%s.ks read from the game's archives)\n", argv[3]);
	}
	char *ks = data != NULL ? kirikiri_decode_save(data, size) : NULL;
	free(data);
	snprintf(path, sizeof(path), "%s/ch/%s.3vs", argv[2], argv[3]);
	char *source = (char *)kirikiri_read_file(path, &size);
	GsProgram *chapter = source != NULL ? gs_compile_ex(source, load, NULL, error, sizeof(error)) : NULL;
	if (ks == NULL || chapter == NULL) {
		fprintf(stderr, "can't read the scenario or the chapter (%s)\n", chapter == NULL && source ? error : "");
		return 1;
	}
	char name[64];
	snprintf(name, sizeof(name), "ch/%s", argv[3]);
	static SaveData save;
	TjsValue *empty = tjs_parse("%[ \"user\" => %[ \"flag_kanon\" => 1 ] ]");
	int labels = 0, found = 0, back = 0, line = 0;
	for (const char *p = ks; *p; ++line) {
		size_t length = strcspn(p, "\n");
		if (p[0] == '*' && memchr(p, '|', length) != NULL) {
			char label[64];
			snprintf(label, sizeof(label), "%.*s", (int)strcspn(p, "|"), p);
			++labels;
			int pc = kirikiri_find_in_program(chapter, ks, label, line);
			if (pc >= 0) {
				++found;
				char again[64] = "";
				int again_line = -1;
				if (kirikiri_build_save(chapter, name, pc, empty, NULL, 1, 0, &save)
					&& kirikiri_find_label(ks, &save, chapter, again, sizeof(again), &again_line)) {
					if (again_line == line) ++back;
					else if (kirikiri_find_in_program(chapter, ks, again, again_line) == pc) ++back;   /* same first line */
					else printf("%s (line %d) -> pc %d \"%.50s\" -> %s (line %d)\n", label, line, pc,
						save.event.text, again, again_line);
				} else {
					printf("%s (line %d) -> pc %d: no way back\n", label, line, pc);
				}
			} else {
				printf("%s (line %d): not found in %s\n", label, line, name);
			}
		}
		p += length + (p[length] == '\n');
	}
	printf("%s: %d saveable labels, %d found in the 3DVN script, %d map back to the same place\n",
		argv[3], labels, found, back);
	int failed = labels == 0 || found < labels * 9 / 10 || back < found * 9 / 10;
	if (argc > 4) {
		data = kirikiri_read_file(argv[4], &size);
		char *text = data != NULL ? kirikiri_decode_save(data, size) : NULL;
		TjsValue *slot = tjs_parse(text);
		char storage[64], label[64];
		int at = 0;
		if (!kirikiri_slot_position(slot, storage, sizeof(storage), label, sizeof(label), &at)) {
			printf("%s: no position\n", argv[4]);
			failed = 1;
		} else {
			int pc = kirikiri_find_in_program(chapter, ks, label, at);
			printf("slot: %s %s line %d -> 3DVN pc %d\n", storage, label, at, pc);
			if (pc >= 0 && kirikiri_build_save(chapter, name, pc, slot, NULL, 1, 0, &save)) {
				printf("  line: %s%s\"%s\"\n  bg %s, music %s, %d backlog lines\n", save.event.speaker,
					save.event.speaker[0] ? ": " : "", save.event.text, save.scene.bg, save.scene.music, save.backlog.count);
				char *start = kirikiri_start_script(ks, storage, label, at, &save.state);
				printf("--- 3dvn-start.ks for the way back:\n%s---\n", start ? start : "(none)");
				free(start);
			} else {
				failed = 1;
			}
		}
		tjs_free(slot);
		free(text);
		free(data);
	}
	tjs_free(empty);
	gs_free(chapter);
	free(source);
	free(ks);
	return failed;
}
