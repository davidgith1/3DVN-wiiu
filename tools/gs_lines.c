/* Lists a compiled 3DVN script's instructions: "index<TAB>op<TAB>line<TAB>text" per line
   (text: a line of dialogue, with \n for a line break and \\ for a backslash),
   with the script's save fingerprint first ("hash<TAB>0xXXXXXXXX"). Used by converters that
   write 3DVN saves (tsukihime_saves.py), which need the instruction indices.

   build:  cc -O1 -Isource -o gs_lines tools/gs_lines.c -lm
   run:    gs_lines GAME_DIR [SCRIPT]       (SCRIPT defaults to main.3vs)

   Line numbers are those of the file the instruction is in (main.3vs or an included one);
   instructions from an include follow the main script's own ones up to the include line. */

#include "../source/gs.c"

static const char *game_dir;
static unsigned hash = 2166136261u;

static char *slurp(const char *path, size_t *size_out)
{
	FILE *f = fopen(path, "rb");
	if (!f) return NULL;
	fseek(f, 0, SEEK_END);
	long size = ftell(f);
	fseek(f, 0, SEEK_SET);
	char *buf = malloc((size_t)size + 1);
	if (!buf || fread(buf, 1, (size_t)size, f) != (size_t)size) {
		fclose(f);
		free(buf);
		return NULL;
	}
	fclose(f);
	buf[size] = '\0';
	if (size_out) *size_out = (size_t)size;
	return buf;
}

static void hash_bytes(const char *data, size_t size)
{
	for (size_t i = 0; i < size; ++i) hash = (hash ^ (unsigned char)data[i]) * 16777619u;
}

static char *load(const char *name, void *ctx)
{
	(void)ctx;
	char path[1024];
	size_t size;
	snprintf(path, sizeof(path), "%s/%s", game_dir, name);
	char *text = slurp(path, &size);
	if (text) hash_bytes(text, size);
	return text;
}

int main(int argc, char **argv)
{
	if (argc < 2) {
		fprintf(stderr, "usage: gs_lines GAME_DIR [SCRIPT]\n");
		return 2;
	}
	game_dir = argv[1];
	char path[1024];
	size_t size;
	snprintf(path, sizeof(path), "%s/%s", game_dir, argc > 2 ? argv[2] : "main.3vs");
	char *source = slurp(path, &size);
	if (!source) {
		perror(path);
		return 2;
	}
	hash_bytes(source, size);
	char err[GS_TEXT_LEN];
	GsProgram *program = gs_compile_ex(source, load, NULL, err, sizeof(err));
	if (!program) {
		fprintf(stderr, "%s\n", err);
		return 1;
	}
	printf("hash\t0x%08x\n", hash);
	for (int i = 0; i < program->code_count; ++i) {
		const Instr *in = &program->code[i];
		printf("%d\t%d\t%d\t", i, (int)in->op, in->line);
		if (in->op == OP_SAY && in->b) {
			for (const char *p = in->b; *p; ++p) {
				if (*p == '\n') fputs("\\n", stdout);        /* escaped: one instruction a line */
				else if (*p == '\\') fputs("\\\\", stdout);
				else putchar(*p == '\t' ? ' ' : *p);
			}
		}
		putchar('\n');
	}
	return 0;
}
