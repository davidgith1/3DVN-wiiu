/* The ONScripter <-> 3DVN save bridge (source/onscripter_bridge.c) on real files:
     cc -O1 -Isource -o /tmp/test_onscripter_bridge tests/test_onscripter_bridge.c \
        source/onscripter_bridge.c source/gs.c source/savefile.c source/nvl_page.c -lm
     /tmp/test_onscripter_bridge CONVERTED_DIR GAME_DIR OUT_DIR SAVE ...
   CONVERTED_DIR: import_tsukihime.py's output (ch/partNN.3vs, main.3vs, onscripter.map), GAME_DIR:
   nscript.dat (read only), SAVE: copies of saveN.dat. For each save: ONScripter -> 3DVN
   (OUT_DIR/<name>.3vsav, as tsukihime_saves.py writes it: compare them byte for byte), then
   that 3DVN save -> ONScripter (OUT_DIR/<name>.back.dat, the save itself the template):
   the same scene, variables and calls, and its line is the one of the 3DVN line on screen,
   which converted forward again gives the line before it (ONScripter shows it again). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include "onscripter_bridge.h"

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
	else d[*size] = '\0';
	fclose(f);
	return d;
}

static const char *converted;
static unsigned hash = 2166136261u;
static int hashing;

static char *load(const char *name, void *context)
{
	(void)context;
	char path[1024];
	size_t size;
	snprintf(path, sizeof(path), "%s/%s", converted, name);
	char *text = (char *)slurp(path, &size);
	if (text != NULL && hashing) for (size_t i = 0; i < size; ++i) hash = (hash ^ (unsigned char)text[i]) * 16777619u;
	return text;
}

static GsProgram *load_part(const char *part, void *context)
{
	char name[300], error[GS_TEXT_LEN];
	snprintf(name, sizeof(name), "%s.3vs", part);
	char *source = load(name, context);
	GsProgram *program = source != NULL ? gs_compile_ex(source, load, NULL, error, sizeof(error)) : NULL;
	if (source != NULL && program == NULL) fprintf(stderr, "%s: %s\n", part, error);
	free(source);
	return program;
}

int main(int argc, char **argv)
{
	if (argc < 5) {
		fprintf(stderr, "usage: test_onscripter_bridge CONVERTED_DIR GAME_DIR OUT_DIR SAVE...\n");
		return 2;
	}
	converted = argv[1];
	char path[1024];
	size_t size = 0, script_size = 0;
	snprintf(path, sizeof(path), "%s/onscripter.map", converted);
	char *text = (char *)slurp(path, &size);
	OnsMap *map = ons_map_parse(text);
	free(text);
	CHECK(map != NULL);
	snprintf(path, sizeof(path), "%s/nscript.dat", argv[2]);
	unsigned char *script = slurp(path, &script_size);
	CHECK(script != NULL && map != NULL && (long)script_size == ons_map_script_size(map));
	if (map == NULL || script == NULL) return 1;
	for (size_t i = 0; i < script_size; ++i) script[i] ^= 0x84;
	/* the fingerprint: main.3vs and its includes */
	hashing = 1;
	char *main_source = load("main.3vs", NULL), error[GS_TEXT_LEN];
	GsProgram *main_program = gs_compile_ex(main_source, load, NULL, error, sizeof(error));
	hashing = 0;
	gs_free(main_program);
	free(main_source);
	snprintf(path, sizeof(path), "%s/gloval.sav", argv[2]);
	static int globals[3896];
	int global_count = 0;
	unsigned char *globals_data = slurp(path, &size);
	if (globals_data != NULL) {   /* as nscripter.read_globals: int + string each */
		size_t pos = 0;
		while (pos + 4 < size && global_count < 3896) {
			globals[global_count++] = (int)(globals_data[pos] | globals_data[pos + 1] << 8 | globals_data[pos + 2] << 16
				| (unsigned)globals_data[pos + 3] << 24);
			pos += 4;
			while (pos < size && globals_data[pos]) ++pos;
			++pos;
		}
	}
	static SaveData save, again;
	static NvlPage page, page2;
	for (int a = 4; a < argc; ++a) {
		size_t save_size = 0;
		unsigned char *data = slurp(argv[a], &save_size);
		NscripterSave ns, back_ns;
		char why[200] = "";
		const char *base = strrchr(argv[a], '/');
		base = base ? base + 1 : argv[a];
		CHECK(data != NULL && nscripter_save_read(data, save_size, &ns));
		if (data == NULL) continue;
		struct stat info;
		long long when = stat(argv[a], &info) == 0 ? (long long)info.st_mtime : 0;
		int ok = ons_to_3dvn(map, &ns, (const char *)script, script_size, load_part, NULL, globals, global_count, hash,
			when, &save, &page, why, sizeof(why));
		CHECK(ok);
		if (!ok) {
			fprintf(stderr, "%s: %s\n", base, why);
			continue;
		}
		size_t out_size = 0;
		unsigned char *out = ons_encode_3vsav(&save, &page, &out_size);
		snprintf(path, sizeof(path), "%s/%.*s.3vsav", argv[3], (int)(strlen(base) - 4), base);
		FILE *f = fopen(path, "wb");
		fwrite(out, 1, out_size, f);
		fclose(f);
		free(out);
		printf("%s: line %d -> %s pc %d, %d calls: \"%.60s\"\n", base, ns.line + 1,
			gs_variable_text(&save.state, "_script"), save.state.pc, save.state.call_depth, save.event.text);
		/* back to ONScripter, the save itself the template */
		size_t back_size = 0;
		unsigned char *back = ons_from_3dvn(map, data, save_size, &save, load_part, NULL, (const char *)script, script_size,
			&back_size, why, sizeof(why));
		CHECK(back != NULL);
		if (back == NULL) {
			fprintf(stderr, "%s back: %s\n", base, why);
			continue;
		}
		snprintf(path, sizeof(path), "%s/%.*s.back.dat", argv[3], (int)(strlen(base) - 4), base);
		f = fopen(path, "wb");
		fwrite(back, 1, back_size, f);
		fclose(f);
		CHECK(nscripter_save_read(back, back_size, &back_ns));
		if (strcasecmp(back_ns.bg, ns.bg)) printf("  bg %s -> %s (3DVN %s)\n", ns.bg, back_ns.bg, save.scene.bg);
		CHECK(!strcasecmp(back_ns.bg, ns.bg));   /* NScripter: archive names without case */
		for (int i = 0; i < 3; ++i) {
			CHECK(!strcasecmp(back_ns.tachi[i], ns.tachi[i]));
			if (ns.tachi[i][0] && (back_ns.tachi_x[i] != ns.tachi_x[i] || back_ns.tachi_y[i] != ns.tachi_y[i])) printf("  tachi %d %s: %d,%d -> %d,%d\n", i, ns.tachi[i], ns.tachi_x[i], ns.tachi_y[i], back_ns.tachi_x[i], back_ns.tachi_y[i]);
			if (ns.tachi[i][0]) CHECK(back_ns.tachi_x[i] == ns.tachi_x[i] && back_ns.tachi_y[i] == ns.tachi_y[i]);
		}
		CHECK(back_ns.return_count == ns.return_count);
		for (int i = 0; i < ns.return_count && i < back_ns.return_count; ++i) {
			if (back_ns.returns[i] != ns.returns[i]) printf("  return %d: %d -> %d\n", i, ns.returns[i], back_ns.returns[i]);
			CHECK(back_ns.returns[i] == ns.returns[i]);
		}
		for (int i = 0; i < NS_SAVE_VARS; ++i) CHECK(back_ns.nums[i] == ns.nums[i] && !strcmp(back_ns.strs[i], ns.strs[i]));
		CHECK(back_ns.cd_track == (ns.cd_track > 0 ? ns.cd_track : -1) || back_ns.cd_track == ns.cd_track);
		CHECK(back_ns.monocro == ns.monocro);
		/* its line: the 3DVN line's own; forward again: the line before it */
		int ok2 = ons_to_3dvn(map, &back_ns, (const char *)script, script_size, load_part, NULL, globals, global_count,
			hash, 1000, &again, &page2, why, sizeof(why));
		CHECK(ok2);
		const char *line_start = (const char *)script;
		for (int n = 0; n < back_ns.line; ++n) line_start = strchr(line_start, '\n') + 1;
		printf("  back: line %d \"%.50s\"; forward again: pc %d (was %d)\n", back_ns.line + 1, line_start,
			again.state.pc, save.state.pc);
		CHECK(back_ns.line < ns.line && ok2 && again.state.pc < save.state.pc);
		free(back);
		free(data);
	}
	ons_map_free(map);
	free(script);
	free(globals_data);
	if (failures) {
		fprintf(stderr, "%d failure(s)\n", failures);
		return 1;
	}
	printf("ok\n");
	return 0;
}
