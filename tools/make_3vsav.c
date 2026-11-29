/* Writes a 3DVN save (.3vsav) from a plain-text description, with the engine's own encoders,
   for converters that carry another engine's saves over (tsukihime_saves.py).

   build:  cc -O1 -Isource -o make_3vsav tools/make_3vsav.c source/savefile.c \
               source/nvl_page.c source/gs.c -lm
   run:    make_3vsav OUT.3vsav < description

   One item per line, TEXT with \n for a line break and \\ for a backslash:
     hash 0xXXXXXXXX      the script fingerprint (gs_lines prints it)
     time SECONDS         when it was saved (Unix time)
     preview TEXT         the slot list's preview
     pc N                 the next instruction (after the line on screen)
     call N               a return point, outermost first (repeat)
     num NAME VALUE       a number variable
     str NAME TEXT        a string variable
     bg NAME | music NAME
     sprite ID ASSET POS  POS as in the scene: left, center, ... or X,Y
     say TEXT             the line on screen
     log TEXT             a backlog line, oldest first (repeat)
     page TEXT            a dialogue event on the accumulated NVL page, in order (repeat) */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "savefile.h"
#include "nvl_page.h"

static void unescape(char *s)
{
	char *out = s;
	for (char *p = s; *p; ++p) {
		if (*p == '\\' && p[1] == 'n') { *out++ = '\n'; ++p; }
		else if (*p == '\\' && p[1] == '\\') { *out++ = '\\'; ++p; }
		else *out++ = *p;
	}
	*out = '\0';
}

static void copy(char *dst, size_t size, const char *src)
{
	snprintf(dst, size, "%s", src);
}

int main(int argc, char **argv)
{
	if (argc != 2) {
		fprintf(stderr, "usage: make_3vsav OUT.3vsav < description\n");
		return 2;
	}
	static SaveData save;
	static NvlPage page;
	static char line[70000];
	int pages = 0;
	memset(&save, 0, sizeof(save));
	nvl_page_clear(&page);
	save.header.magic = SAVE_MAGIC;
	save.state.pending_menu = -1;
	save.event.type = GS_EV_SAY;
	while (fgets(line, sizeof(line), stdin)) {
		line[strcspn(line, "\r\n")] = '\0';
		char *space = strchr(line, ' ');
		if (!space) continue;
		*space = '\0';
		char *arg = space + 1;
		if (!strcmp(line, "hash")) save.header.script_hash = (unsigned)strtoul(arg, NULL, 0);
		else if (!strcmp(line, "time")) save.header.saved_at = strtoll(arg, NULL, 10);
		else if (!strcmp(line, "preview")) { unescape(arg); copy(save.header.preview, sizeof(save.header.preview), arg); }
		else if (!strcmp(line, "pc")) save.state.pc = atoi(arg);
		else if (!strcmp(line, "call")) {
			if (save.state.call_depth >= GS_MAX_CALLS) { fprintf(stderr, "too many calls\n"); return 1; }
			save.state.call_stack[save.state.call_depth++] = atoi(arg);
		} else if (!strcmp(line, "num") || !strcmp(line, "str")) {
			char *value = strchr(arg, ' ');
			if (!value || save.state.var_count >= GS_MAX_VARS) { fprintf(stderr, "bad variable\n"); return 1; }
			*value++ = '\0';
			GsVar *var = &save.state.vars[save.state.var_count++];
			copy(var->name, sizeof(var->name), arg);
			if (!strcmp(line, "num")) var->value.num = strtol(value, NULL, 10);
			else { unescape(value); var->value.is_str = 1; copy(var->value.str, sizeof(var->value.str), value); }
		} else if (!strcmp(line, "bg")) copy(save.scene.bg, sizeof(save.scene.bg), arg);
		else if (!strcmp(line, "music")) copy(save.scene.music, sizeof(save.scene.music), arg);
		else if (!strcmp(line, "sprite")) {
			char id[64], asset[256], pos[64];
			int slot;
			for (slot = 0; slot < MAX_SPRITES && save.scene.sprites[slot].active; ++slot) {}
			if (slot >= MAX_SPRITES || sscanf(arg, "%63s %255s %63s", id, asset, pos) != 3) { fprintf(stderr, "bad sprite\n"); return 1; }
			Sprite *sp = &save.scene.sprites[slot];
			sp->active = 1;
			copy(sp->name, sizeof(sp->name), id);
			copy(sp->asset, sizeof(sp->asset), asset);
			copy(sp->pos, sizeof(sp->pos), pos);
			sp->alpha = sp->from = sp->to = 1.0f;
		} else if (!strcmp(line, "say")) { unescape(arg); copy(save.event.text, sizeof(save.event.text), arg); }
		else if (!strcmp(line, "log")) {
			unescape(arg);
			Backlog *log = &save.backlog;
			int at = (log->start + log->count) % BACKLOG_MAX;
			if (log->count == BACKLOG_MAX) log->start = (log->start + 1) % BACKLOG_MAX;
			else ++log->count;
			copy(log->entries[at].text, sizeof(log->entries[at].text), arg);
		} else if (!strcmp(line, "page")) {
			unescape(arg);
			nvl_page_append_dialogue(&page, NULL, 0, arg, strlen(arg));
			++pages;
		}
	}
	static unsigned char encoded[SAVE_FILE_SIZE];
	save_encode(&save, encoded);
	FILE *out = fopen(argv[1], "wb");
	if (!out) { perror(argv[1]); return 1; }
	unsigned char loop[GS_BGLOOP_SAVE_SIZE];
	GsBgLoop none;
	memset(&none, 0, sizeof(none));
	int ok = gs_bgloop_encode(&none, loop) && fwrite(encoded, SAVE_FILE_SIZE, 1, out) == 1
		&& fwrite(loop, sizeof(loop), 1, out) == 1;
	if (ok && save.state.var_count > SAVE_FILE_VARS) {
		size_t cap = (size_t)(GS_MAX_VARS - SAVE_FILE_VARS) * (GS_NAME_LEN + GS_STR_LEN + 8) + 8;
		unsigned char *vars = malloc(cap);
		size_t size = vars ? save_encode_vars(&save, vars, cap) : 0;
		ok = size > 0 && fwrite(vars, 1, size, out) == size;
		free(vars);
	}
	if (ok) {   /* the accumulated NVL page (games with nvl_accumulate 1) */
		static unsigned char data[NVL_PAGE_SAVE_MAX_BYTES];
		size_t size = 0;
		ok = nvl_page_encode(&page, data, sizeof(data), &size) == NVL_PAGE_OK
			&& fwrite(data, 1, size, out) == size;
	}
	ok = fclose(out) == 0 && ok;
	(void)pages;
	if (!ok) { fprintf(stderr, "could not write %s\n", argv[1]); return 1; }
	return 0;
}
