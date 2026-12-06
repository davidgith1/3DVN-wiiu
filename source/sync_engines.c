/* Save sync for games played in their own engine (KiriKiri, ONScripter): their saves, each
   engine's adapter, the conversion to and from 3DVN saves, and syncing around Play. */

#include "app.h"

static void esync_begin(int then_play);

/* ---- Engine saves: games played in their own engine (KiriKiri, ONScripter) ----
   One sync for both (platform/kirikiri/README.md and platform/onscripter/README.md, "Save
   sync"): the game's save folder saves/<engine>/<name>/ (engine_save_dir) against the
   server's /3dvn/<engine>/<name>/, or Import saves against a folder on this computer
   (esync_import >= 0: esync_source), with the same review (Pull / Push / Newest of each),
   file by file. This shared part lists the other side, compares the slots by the times the
   adapter gave them, copies the chosen ones whole (a replaced file is kept as .bak, here and
   on the server), syncs around Play (before the engine starts, again when it exits) and, on
   a Play with an empty save folder, first imports the saves in the game's folder. Each
   engine's adapter (EngineSaves) knows its own files: which are slots and when each was
   saved, what is merged rather than copied, and the bridge row to its 3DVN conversion. */
static const EngineSaves kirikiri_saves, onscripter_saves;

/* The game being played in its own engine: its adapter; NULL for 3DVN's own games. */
const EngineSaves *esync_engine(void)
{
	return kirikiri_game ? &kirikiri_saves : onscripter_game ? &onscripter_saves : NULL;
}

static void esync_local_path(const char *name, char *out, size_t size)
{
	char folder[400];
	engine_save_dir(esync_engine()->engine, folder, sizeof(folder));   /* ends with '/' */
	snprintf(out, size, "%s%s", folder, name);
}

static void esync_remote_path(const char *name, char *out, size_t size)
{
	snprintf(out, size, "%s/%s/%s/%s", sync_folder, esync_engine()->engine, game_name, name);
}

/* The review row of a file (slot: the game's number for it). */
static SyncItem *esync_item(const char *file, int number)
{
	for (int i = 0; i < sync_item_count; ++i) {
		if (!strcmp(sync_items[i].file, file)) return &sync_items[i];
	}
	if (sync_item_count >= SYNC_ITEMS_MAX) return NULL;
	SyncItem *item = &sync_items[sync_item_count++];
	memset(item, 0, sizeof(*item));
	item->slot = number;
	snprintf(item->file, sizeof(item->file), "%s", file);
	return item;
}

/* The other side's file: from the server, or the import folder. 0 on success. */
static int esync_get(FtpConn *ftp, const char *name, unsigned char **data, size_t *size)
{
	char path[600];
	if (ftp == NULL) {
		snprintf(path, sizeof(path), "%s/%s", esync_source, name);
		*data = kirikiri_read_file(path, size);
		return *data != NULL ? 0 : -1;
	}
	esync_remote_path(name, path, sizeof(path));
	return ftp_get(ftp, path, data, size);
}

/* The other side's file names, one per line: the server's folder of the game, or the import
   folder. -1 when the server could not list it (then back to the address, why in the
   message, the connection closed). */
static int esync_list(FtpConn *ftp, char *listing, size_t size)
{
	listing[0] = '\0';
	if (ftp == NULL) {   /* Import saves: the folder's files */
		DIR *source = opendir(esync_source);
		struct dirent *entry;
		size_t used = 0;
		while (source != NULL && (entry = readdir(source)) != NULL) {
			size_t length = strlen(entry->d_name);
			if (used + length + 2 >= size) break;
			memcpy(listing + used, entry->d_name, length);
			used += length;
			listing[used++] = '\n';
			listing[used] = '\0';
		}
		if (source != NULL) closedir(source);
		return 0;
	}
	char folder[400];
	snprintf(folder, sizeof(folder), "%s/%s/%s", sync_folder, esync_engine()->engine, game_name);
	if (ftp_list(ftp, folder, listing, size) < 0) {
		snprintf(sync_message, sizeof(sync_message), "%s", ftp->error);
		ftp_close(ftp);
		ftp_net_exit();
		sync_step = SYNC_ADDRESS;
		return -1;
	}
	return 0;
}

/* The next name of a listing (advances *line), or 0 at its end. */
static int esync_next_name(const char **line, char *name, size_t size)
{
	if (**line == '\0') return 0;
	size_t length = strcspn(*line, "\n");
	snprintf(name, size, "%.*s", (int)(length < size ? length : size - 1), *line);
	*line += length + ((*line)[length] == '\n');
	return 1;
}

/* Each row's status from its two copies (the slots: local_time / remote_time set, remote
   read; the bridge row is the adapter's). */
static void esync_compare(FtpConn *ftp)
{
	char path[600];
	for (int i = 0; i < sync_item_count; ++i) {
		SyncItem *item = &sync_items[i];
		if (item->slot == ESYNC_BRIDGE) continue;
		size_t size = 0;
		esync_local_path(item->file, path, sizeof(path));
		unsigned char *local = read_local(path, &size);
		if (local == NULL) item->status = SYNC_REMOTE_ONLY;
		else if (item->remote == NULL) item->status = SYNC_LOCAL_ONLY;
		else if (size == item->remote_size && !memcmp(local, item->remote, size)) item->status = SYNC_SAME;
		else if (item->local_time == item->remote_time) item->status = ftp == NULL ? SYNC_REMOTE_NEWER : SYNC_LOCAL_NEWER;
		else item->status = item->local_time > item->remote_time ? SYNC_LOCAL_NEWER : SYNC_REMOTE_NEWER;
		free(local);
		if (ftp == NULL && item->status == SYNC_LOCAL_ONLY) item->status = SYNC_SAME;   /* kept, not imported */
		if (item->status != SYNC_SAME) ++sync_differ;
	}
}

/* The review's rows: the bridge, then what differs, then by slot */
static int esync_order(const void *a, const void *b)
{
	const SyncItem *x = a, *y = b;
	if ((x->slot == ESYNC_BRIDGE) != (y->slot == ESYNC_BRIDGE)) return x->slot == ESYNC_BRIDGE ? -1 : 1;
	if ((x->status == SYNC_SAME) != (y->status == SYNC_SAME)) return x->status == SYNC_SAME ? 1 : -1;
	return x->slot != y->slot ? (x->slot < y->slot ? -1 : 1) : strcmp(x->file, y->file);
}

/* After the adapter's scan: the review (the connection closed), the direction the
   differences point to suggested; with nothing to choose between, straight on to merging
   (the sync around Play). */
static void esync_scan_done(FtpConn *ftp, const char *merging)
{
	if (ftp != NULL) {
		ftp_close(ftp);
		ftp_net_exit();
	}
	qsort(sync_items, (size_t)sync_item_count, sizeof(sync_items[0]), esync_order);
	sync_step = SYNC_REVIEW;
	int remote = 0, local = 0;
	for (int i = 0; i < sync_item_count; ++i) {
		int s = sync_items[i].status;
		remote += s == SYNC_REMOTE_NEWER || s == SYNC_REMOTE_ONLY;
		local += s == SYNC_LOCAL_NEWER || s == SYNC_LOCAL_ONLY;
	}
	sync_cursor = ftp == NULL ? 0 : remote && !local ? 0 : local && !remote ? 1 : 2;
	sync_message[0] = '\0';
	if (ftp != NULL && sync_differ == 0) sync_start(WORK_NEWEST, merging);
}

/* The server's folders of the game. */
static void esync_server_folders(FtpConn *ftp)
{
	char folder[400];
	snprintf(folder, sizeof(folder), "%s/%s", sync_folder, esync_engine()->engine);
	ftp_mkdir(ftp, sync_folder);
	ftp_mkdir(ftp, folder);
	snprintf(folder, sizeof(folder), "%s/%s/%s", sync_folder, esync_engine()->engine, game_name);
	ftp_mkdir(ftp, folder);
}

/* What esync_copy did. */
typedef struct {
	int pulled, pushed, failed;
	int pulled_items[SYNC_ITEMS_MAX], pushed_items[SYNC_ITEMS_MAX];   /* rows (sync_items) copied */
	int newest_here, newest_there;   /* each side's newest slot afterwards, -1 if none */
} EsyncCopied;

/* Copies the chosen slots whole (work: Pull, Push or Newest of each), the bridge row left
   to the adapter. Files here are written with a .bak of the old one (as on the server). */
static void esync_copy(int work, FtpConn *ftp, EsyncCopied *copied)
{
	char path[600];
	long long time_here = -1, time_there = -1;
	memset(copied, 0, sizeof(*copied));
	copied->newest_here = copied->newest_there = -1;
	for (int i = 0; i < sync_item_count; ++i) {
		SyncItem *item = &sync_items[i];
		int remote_wins = item->status == SYNC_REMOTE_NEWER || item->status == SYNC_REMOTE_ONLY;
		int pull = item->status != SYNC_SAME && (work == WORK_PULL ? item->remote != NULL : work == WORK_PUSH ? 0 : remote_wins);
		int push = item->status != SYNC_SAME && (work == WORK_PUSH ? item->status != SYNC_REMOTE_ONLY : work == WORK_PULL ? 0 : !remote_wins);
		if (item->slot == ESYNC_BRIDGE) continue;   /* after the slots */
		esync_local_path(item->file, path, sizeof(path));
		if (pull) {
			if (kirikiri_write_file(path, item->remote, item->remote_size) == 0) copied->pulled_items[copied->pulled++] = i;
			else ++copied->failed;
		} else if (push) {
			size_t size = 0;
			unsigned char *local = read_local(path, &size);
			char remote_path[600];
			esync_remote_path(item->file, remote_path, sizeof(remote_path));
			if (local != NULL && ftp_put(ftp, remote_path, local, size) == 0) copied->pushed_items[copied->pushed++] = i;
			else ++copied->failed;
			free(local);
		}
		/* each side's newest slot afterwards (G-Senjou's Continue) */
		long long here = pull ? item->remote_time : item->status == SYNC_REMOTE_ONLY ? -1 : item->local_time;
		long long there = push ? item->local_time : item->remote != NULL ? item->remote_time : -1;
		if (here > time_here) time_here = here, copied->newest_here = item->slot;
		if (there > time_there) time_there = there, copied->newest_there = item->slot;
	}
}

/* ---- KiriKiri's adapter (platform/kirikiri/README.md, "Save sync") ----
   A KiriKiri game's save folder (kirikiri_datapath) against the server's
   /3dvn/kirikiri/<name>/, file by file: slots whole, the newer one by the time stored in it;
   the system flags (<prefix>su.ksd: endings, read marks) merged both ways; the settings
   (<prefix>sc.ksd) keep each side's own and take the bookmark entries of the slots that came
   from the other side. Import saves is the same review against a folder on this computer
   (a Windows install's savedata/, Kirikiri SDL2's own folder): its slots are copied in, the
   flags merged; the source is only read.
   The bridge row, for a game with "converted <name>" in its .kirikiri.txt (the 3DVN
   conversion, in the game list too): the newest KiriKiri save against the converted game's
   resume (here and on the server). KiriKiri newer: a 3DVN resume is made at the same line
   (Continue there, on any console, after its sync). 3DVN newer: a start request
   (3dvn-start.ks in the save folder) makes the engine continue there on the next Play. */
static TjsValue *ksync_parse(const unsigned char *data, size_t size)
{
	char *text = data != NULL ? kirikiri_decode_save(data, size) : NULL;
	TjsValue *tree = tjs_parse(text);
	free(text);
	return tree;
}

/* The game's conversion ("converted <name>" in its .kirikiri.txt / .onscripter.txt): its
   name and folder (or .3vp archive's folder), 1 if listed. */
static int bridge_converted(char *name, size_t name_size, char *dir, size_t dir_size)
{
	if (!engine_setting(games_dir, game_name, kirikiri_game ? ".kirikiri.txt" : ".onscripter.txt", "converted", name,
		name_size)) return 0;
	for (int i = 0; i < game_count; ++i) {
		if (!strcmp(game_names[i], name) && !game_is_kirikiri[i] && !game_is_onscripter[i]) {
			snprintf(dir, dir_size, "%s/%s", game_bases[i], name);
			return 1;
		}
	}
	return 0;
}

static char *bridge_load(const char *name, void *context)
{
	char path[600];
	size_t size;
	if (strstr(name, "..") != NULL || name[0] == '/') return NULL;
	snprintf(path, sizeof(path), "%s/%s", (const char *)context, name);
	return (char *)read_file(path, &size);
}

/* A chapter of the converted game (folder or .3vp), compiled. */
static GsProgram *bridge_chapter(const char *dir, const char *chapter)
{
	char path[600], error[GS_TEXT_LEN];
	struct stat info;
	size_t size;
	snprintf(path, sizeof(path), "%s" PACK_SUFFIX, dir);
	int packed = stat(path, &info) == 0 && pack_open(path, dir, stat(dir, &info) == 0 && S_ISDIR(info.st_mode));
	snprintf(path, sizeof(path), "%s/%s.3vs", dir, chapter);
	char *source = (char *)read_file(path, &size);
	GsProgram *program = source != NULL ? gs_compile_ex(source, bridge_load, (void *)dir, error, sizeof(error)) : NULL;
	if (source != NULL && program == NULL) vn_log("bridge: %s: %s", chapter, error);
	free(source);
	if (packed) pack_close();
	return program;
}

/* The KiriKiri game's scenario file, as text: scenario/<storage> in a prepared folder, else
   from the game's archives (a game folder as installed: data.xp3 and its patches, as the
   game finds it; G-Senjou's Steam folder). */
static char *bridge_scenario(const char *storage)
{
	char path[600];
	size_t size = 0;
	if (strchr(storage, '/') != NULL || strstr(storage, "..") != NULL) return NULL;
	snprintf(path, sizeof(path), "%s/scenario/%s", game_dir, storage);
	unsigned char *data = kirikiri_read_file(path, &size);
	if (data == NULL) {
		snprintf(path, sizeof(path), "scenario/%s", storage);
		data = xp3_game_read(game_dir, path, &size);
	}
	char *text = data != NULL ? kirikiri_decode_save(data, size) : NULL;
	free(data);
	return text;
}

static long long bridge_consumed(void)
{
	char path[600];
	long long when = 0;
	esync_local_path("3dvn-bridge.txt", path, sizeof(path));
	FILE *file = fopen(path, "rb");
	if (file != NULL) {
		if (fscanf(file, "%lld", &when) != 1) when = 0;
		fclose(file);
	}
	return when;
}

/* The bridge row: the newest KiriKiri save (here or on the server) against the converted
   game's resume. */
static void bridge_scan(FtpConn *ftp)
{
	char name[64], dir[300], path[600];
	if (ftp == NULL || !bridge_converted(name, sizeof(name), dir, sizeof(dir))) return;
	long long kirikiri = 0;
	for (int i = 0; i < sync_item_count; ++i) {
		if (sync_items[i].local_time > kirikiri) kirikiri = sync_items[i].local_time;
		if (sync_items[i].remote_time > kirikiri) kirikiri = sync_items[i].remote_time;
	}
	size_t local_size = 0, remote_size = 0;
	snprintf(path, sizeof(path), SAVES_DIR "/%s_resume" SAVE_EXT, name);
	unsigned char *local = read_local(path, &local_size), *remote = NULL;
	snprintf(path, sizeof(path), "%s/saves/%s_resume" SAVE_EXT, sync_folder, name);
	if (ftp_get(ftp, path, &remote, &remote_size) != 0) remote = NULL;
	long long here = save_data_time(local, local_size), there = save_data_time(remote, remote_size);
	SyncItem *item = esync_item("3DVN", ESYNC_BRIDGE);
	if (item == NULL) {
		free(local);
		free(remote);
		return;
	}
	item->local_time = kirikiri;
	item->remote_time = here > there ? here : there;
	if (here > there) {   /* the newer resume, for a start request */
		free(remote);
		item->remote = local;
		item->remote_size = local_size;
	} else {
		free(local);
		item->remote = remote;
		item->remote_size = remote_size;
	}
	long long resume = item->remote_time > bridge_consumed() ? item->remote_time : 0;   /* not used up yet */
	if (kirikiri > item->remote_time) item->status = SYNC_LOCAL_NEWER;
	else if (resume > kirikiri && item->remote != NULL) item->status = SYNC_REMOTE_NEWER;
	else item->status = SYNC_SAME;
	if (item->status != SYNC_SAME) ++sync_differ;
}

/* KiriKiri -> 3DVN: the newest slot here as the converted game's resume (here and on the
   server). 1 done; else 0 and why. */
static int bridge_to_3dvn(FtpConn *ftp, char *why, size_t why_size)
{
	char name[64], dir[300], folder[400], path[600], storage[64], label[64];
	static KirikiriFolder here;
	if (!bridge_converted(name, sizeof(name), dir, sizeof(dir))) return 0;
	kirikiri_datapath(folder, sizeof(folder));
	kirikiri_folder_scan(folder, ksync_prefix, &here);
	const KirikiriFile *newest = NULL;
	for (int i = 0; i < here.count; ++i) {
		if (here.files[i].kind == KIRIKIRI_FILE_SLOT && (newest == NULL || here.files[i].time > newest->time)) newest = &here.files[i];
	}
	if (newest == NULL) return 0;
	size_t size = 0;
	snprintf(path, sizeof(path), "%s%s", folder, newest->name);
	unsigned char *data = kirikiri_read_file(path, &size);
	TjsValue *slot = ksync_parse(data, size);
	free(data);
	int line = 0, ok = 0;
	char *ks = NULL;
	GsProgram *chapter = NULL;
	SaveData *save = calloc(2, sizeof(SaveData)), *previous = save != NULL ? save + 1 : NULL;
	if (!kirikiri_slot_position(slot, storage, sizeof(storage), label, sizeof(label), &line)) {
		snprintf(why, why_size, "%s: no position in it", newest->name);
	} else if ((ks = bridge_scenario(storage)) == NULL) {
		snprintf(why, why_size, "scenario/%s not in the game folder or its archives", storage);
	} else {
		char chapter_name[80];
		snprintf(chapter_name, sizeof(chapter_name), "ch/%.*s", (int)strcspn(storage, "."), storage);
		chapter = bridge_chapter(dir, chapter_name);
		int pc = chapter != NULL ? kirikiri_find_in_program(chapter, ks, label, line) : -1;
		/* the 3DVN side's own variables (adult scenes or not) from its resume */
		snprintf(path, sizeof(path), SAVES_DIR "/%s_resume" SAVE_EXT, name);
		size_t old_size = 0;
		unsigned char *old = read_local(path, &old_size);
		int has_previous = old != NULL && previous != NULL && save_decode(old, old_size, previous);
		free(old);
		if (chapter == NULL) {
			snprintf(why, why_size, "%s is not in %s", chapter_name, name);
		} else if (pc < 0) {
			snprintf(why, why_size, "%s %s not found in %s", storage, label, chapter_name);
		} else if (save != NULL && kirikiri_build_save(chapter, chapter_name, pc, slot, has_previous ? &previous->state : NULL,
			newest->time, 0, save)) {
			/* script fingerprint 0: 3DVN finds the line by its text when it loads it */
			size_t cap = SAVE_FILE_SIZE + (size_t)(GS_MAX_VARS - SAVE_FILE_VARS) * (GS_NAME_LEN + GS_STR_LEN + 8) + 8;
			unsigned char *encoded = malloc(cap);
			if (encoded != NULL) {
				save_encode(save, encoded);
				size_t total = SAVE_FILE_SIZE;
				if (save->state.var_count > SAVE_FILE_VARS) {
					unsigned char loop[GS_BGLOOP_SAVE_SIZE];
					GsBgLoop none = {0};
					gs_bgloop_encode(&none, loop);   /* the variables block follows the loop block */
					memcpy(encoded + total, loop, sizeof(loop));
					total += sizeof(loop);
					total += save_encode_vars(save, encoded + total, cap - total);
				}
				snprintf(path, sizeof(path), SAVES_DIR "/%s_resume" SAVE_EXT, name);
				ok = write_local(path, encoded, total) == 0;
				snprintf(path, sizeof(path), "%s/saves/%s_resume" SAVE_EXT, sync_folder, name);
				if (ok && ftp != NULL) {
					snprintf(folder, sizeof(folder), "%s/saves", sync_folder);
					ftp_mkdir(ftp, folder);
					ok = ftp_put(ftp, path, encoded, total) == 0;
				}
				if (!ok) snprintf(why, why_size, "could not write the 3DVN resume");
				vn_log("bridge: %s %s %s -> %s pc %d \"%.40s\"", newest->name, storage, label, chapter_name, pc, save->event.text);
				free(encoded);
			}
		}
	}
	free(save);
	gs_free(chapter);
	free(ks);
	tjs_free(slot);
	return ok;
}

/* 3DVN -> KiriKiri: a start request from the converted game's resume (the bridge row's
   data): KiriKiri continues at the label before its line on the next Play. */
static int bridge_to_kirikiri(const unsigned char *data, size_t size, long long when, char *why, size_t why_size)
{
	char name[64], dir[300], storage[80], label[64], path[600];
	SaveData *save = malloc(sizeof(*save));
	if (save == NULL || !bridge_converted(name, sizeof(name), dir, sizeof(dir)) || !save_decode(data, size, save)) {
		free(save);
		return 0;
	}
	const char *script = gs_variable_text(&save->state, "_script");
	const char *stem = script != NULL ? strrchr(script, '/') : NULL;
	stem = stem != NULL ? stem + 1 : script;
	int ok = 0, line = 0;
	char *ks = NULL;
	if (stem == NULL || stem[0] == '\0') {
		snprintf(why, why_size, "the 3DVN resume is not in a chapter");
	} else {
		snprintf(storage, sizeof(storage), "%.60s.ks", stem);
		ks = bridge_scenario(storage);
		GsProgram *chapter = ks != NULL ? bridge_chapter(dir, script) : NULL;
		if (ks == NULL) {
			snprintf(why, why_size, "scenario/%s not in the game folder or its archives", storage);
		} else if (!kirikiri_find_label(ks, save, chapter, label, sizeof(label), &line)) {
			snprintf(why, why_size, "the 3DVN line is not in %s", storage);
		} else {
			char *start = kirikiri_start_script(ks, storage, label, line, &save->state);
			size_t file_size = 0;
			unsigned char *file = start != NULL ? kirikiri_encode_text(start, &file_size) : NULL;
			esync_local_path("3dvn-start.ks", path, sizeof(path));
			ok = file != NULL && kirikiri_write_file(path, file, file_size) == 0;
			if (ok) {
				esync_local_path("3dvn-bridge.txt", path, sizeof(path));
				FILE *marker = fopen(path, "wb");
				if (marker != NULL) {
					fprintf(marker, "%lld\n", when);   /* this resume is used up */
					fclose(marker);
				}
				vn_log("bridge: 3DVN %s \"%.40s\" -> %s %s", script, save->event.text, storage, label);
			}
			free(file);
			free(start);
		}
		gs_free(chapter);
	}
	free(ks);
	free(save);
	return ok;
}

/* The engine has exited: the start request (if any) has been used. */
void kirikiri_start_request_done(void)
{
	char path[600], kept[620];
	esync_local_path("3dvn-start.ks", path, sizeof(path));
	snprintf(kept, sizeof(kept), "%s.bak", path);
	remove(kept);
	rename(path, kept);
}

/* A text file: `path` itself (dir NULL), or `path` in a game folder or its .3vp archive.
   '\0'-terminated, or NULL. */
static char *bridge_text(const char *dir, const char *path)
{
	char full[600];
	struct stat info;
	size_t size = 0;
	int packed = 0;
	if (dir != NULL) {
		snprintf(full, sizeof(full), "%s" PACK_SUFFIX, dir);
		packed = stat(full, &info) == 0 && pack_open(full, dir, stat(dir, &info) == 0 && S_ISDIR(info.st_mode));
		snprintf(full, sizeof(full), "%s/%s", dir, path);
	} else {
		snprintf(full, sizeof(full), "%s", path);
	}
	unsigned char *data = read_file(full, &size);
	if (packed) pack_close();
	char *text = data != NULL ? calloc(1, size + 1) : NULL;
	if (text != NULL) memcpy(text, data, size);
	free(data);
	return text;
}

static char *bridge_share_scenario(const char *storage, void *context)
{
	(void)context;
	return bridge_scenario(storage);
}

static GsProgram *bridge_share_chapter(const char *chapter, void *context)
{
	return bridge_chapter((const char *)context, chapter);
}

/* Endings, read marks and image unlocks between the KiriKiri game and its conversion
   (README "Save sync", (c)), after the system flags were merged: the converted game's
   .3vglobal / .3vread are merged with the server's, then each side gets what only the
   other has seen (kirikiri_share_progress), here and on the server. How many were shared. */
static int bridge_share_progress(FtpConn *ftp, int *failed)
{
	char name[64], dir[300], path[600], remote[600], file[400], globals_file[300], reads_file[300], su[96];
	if (ftp == NULL || ksync_prefix[0] == '\0' || !bridge_converted(name, sizeof(name), dir, sizeof(dir))) return 0;
	int changed = 0, count = 0;
	snprintf(file, sizeof(file), "%s/saves", sync_folder);
	ftp_mkdir(ftp, file);
	snprintf(file, sizeof(file), "%s/settings", sync_folder);
	ftp_mkdir(ftp, file);
	snprintf(globals_file, sizeof(globals_file), SAVES_DIR "/%s.3vglobal", name);
	snprintf(file, sizeof(file), "%s.3vglobal", name);
	sync_merge_file(ftp, globals_file, "saves", file, 1, &changed);
	snprintf(reads_file, sizeof(reads_file), SETTINGS_DIR "/%s.3vread", name);
	snprintf(file, sizeof(file), "%s.3vread", name);
	sync_merge_file(ftp, reads_file, "settings", file, 0, &changed);
	snprintf(su, sizeof(su), "%ssu.ksd", ksync_prefix);
	esync_local_path(su, path, sizeof(path));
	esync_remote_path(su, remote, sizeof(remote));
	size_t su_size = 0, globals_size = 0, reads_size = 0;
	unsigned char *su_data = read_local(path, &su_size);
	TjsValue *system = ksync_parse(su_data, su_size);   /* none yet (never played): next time */
	char *globals = system != NULL ? (char *)read_local(globals_file, &globals_size) : NULL;
	unsigned char *reads = system != NULL ? read_local(reads_file, &reads_size) : NULL;
	char *ours = NULL, *theirs = NULL;
	if (system != NULL) {
		snprintf(file, sizeof(file), "%s/%s.endings.txt", games_dir, game_name);
		if ((ours = bridge_text(NULL, file)) == NULL) ours = bridge_text(game_dir, "endings.txt");
		snprintf(file, sizeof(file), "%s/%s.endings.txt", games_dir, name);
		if ((theirs = bridge_text(NULL, file)) == NULL) theirs = bridge_text(dir, "endings.txt");
	}
	KirikiriShared shared;
	if (system != NULL && kirikiri_share_progress(system, globals, reads, reads_size, ours, theirs,
		bridge_share_scenario, bridge_share_chapter, dir, &shared)) {
		count = shared.endings_to_kirikiri + shared.labels_to_kirikiri + shared.images_to_kirikiri
			+ shared.endings_to_3dvn + shared.lines_to_3dvn;
		/* KiriKiri: its system flags with the additions, here and on the server */
		for (int side = 0; side < 2 && shared.system != NULL; ++side) {
			unsigned char *data = NULL;
			size_t size = 0;
			if (side == 1 && ftp_get(ftp, remote, &data, &size) != 0) continue;
			TjsValue *tree = side == 0 ? system : ksync_parse(data, size);
			TjsValue *merged = tree != NULL ? kirikiri_merge_system(tree, shared.system) : NULL;
			char *text = merged != NULL ? tjs_write(merged) : NULL;
			size_t out_size = 0;
			unsigned char *out = text != NULL ? kirikiri_encode_text(text, &out_size) : NULL;
			if (out == NULL || (side == 0 ? kirikiri_write_file(path, out, out_size) : ftp_put(ftp, remote, out, out_size)) != 0) {
				++*failed;
			}
			free(out);
			free(text);
			tjs_free(merged);
			if (side == 1) tjs_free(tree);
			free(data);
		}
		/* the converted game: its globals and read lines, here and on the server */
		for (int kind = 0; kind < 2; ++kind) {
			const unsigned char *data = kind == 0 ? (const unsigned char *)shared.globals : shared.reads;
			size_t size = kind == 0 ? (shared.globals != NULL ? strlen(shared.globals) : 0) : shared.reads_size;
			if (data == NULL) continue;
			snprintf(file, sizeof(file), "%s/%s/%s%s", sync_folder, kind == 0 ? "saves" : "settings", name,
				kind == 0 ? ".3vglobal" : ".3vread");
			if (write_local(kind == 0 ? globals_file : reads_file, data, size) != 0 || ftp_put(ftp, file, data, size) != 0) ++*failed;
		}
		vn_log("bridge: shared %d endings, %d labels, %d images -> KiriKiri; %d endings, %d lines -> %s",
			shared.endings_to_kirikiri, shared.labels_to_kirikiri, shared.images_to_kirikiri, shared.endings_to_3dvn,
			shared.lines_to_3dvn, name);
		kirikiri_shared_free(&shared);
	}
	free(ours);
	free(theirs);
	free(reads);
	free(globals);
	tjs_free(system);
	free(su_data);
	return count;
}

/* Lists the other side (server or import folder) and compares every save file. */
static void kirikiri_sync_scan(FtpConn *ftp)
{
	static KirikiriFolder here;
	static char listing[16384];
	char folder[400], name[128];
	sync_free_items();
	sync_differ = 0;
	if (esync_list(ftp, listing, sizeof(listing)) < 0) return;
	kirikiri_datapath(folder, sizeof(folder));
	if (ftp != NULL) {   /* the game's save name: from the files here, else the server's */
		ksync_prefix[0] = '\0';
		char found[1][64];
		if (kirikiri_folder_prefixes(folder, found, 1) == 1) snprintf(ksync_prefix, sizeof(ksync_prefix), "%s", found[0]);
		for (const char *line = listing; ksync_prefix[0] == '\0' && esync_next_name(&line, name, sizeof(name));) {
			kirikiri_file_prefix(name, ksync_prefix, sizeof(ksync_prefix));
		}
	}
	kirikiri_folder_scan(folder, ksync_prefix, &here);
	/* the other side's settings: bookmark dates, for games that keep no time in a slot */
	TjsValue *settings = NULL;
	{
		unsigned char *data = NULL;
		size_t size = 0;
		snprintf(name, sizeof(name), "%ssc.ksd", ksync_prefix);
		if (ksync_prefix[0] && esync_get(ftp, name, &data, &size) == 0) settings = ksync_parse(data, size);
		free(data);
	}
	for (int i = 0; i < here.count; ++i) {
		const KirikiriFile *file = &here.files[i];
		if (file->kind != KIRIKIRI_FILE_SLOT) continue;
		SyncItem *item = esync_item(file->name, file->number);
		if (item != NULL) item->local_time = file->time;
	}
	for (const char *line = listing; esync_next_name(&line, name, sizeof(name));) {
		int number = 0;
		if (ksync_prefix[0] == '\0' || kirikiri_file_kind(name, ksync_prefix, &number) != KIRIKIRI_FILE_SLOT) continue;
		SyncItem *item = esync_item(name, number);
		if (item == NULL || esync_get(ftp, name, &item->remote, &item->remote_size) != 0) continue;
		char *text = kirikiri_decode_save(item->remote, item->remote_size);
		TjsValue *slot = tjs_parse(text);
		item->remote_time = kirikiri_slot_time(slot, settings, number);
		tjs_free(slot);
		free(text);
	}
	tjs_free(settings);
	esync_compare(ftp);
	bridge_scan(ftp);
	esync_scan_done(ftp, "Merging the game's flags...");
}

/* Copies what was chosen, merges the flags and settings both ways. */
static void kirikiri_sync_apply(int work, FtpConn *ftp)
{
	char folder[400], path[600], why[160] = "";
	if (ftp == NULL) {   /* Import saves */
		kirikiri_datapath(folder, sizeof(folder));
		int copied = kirikiri_import(esync_source, folder, ksync_prefix, sync_message, sizeof(sync_message));
		if (copied >= 0) {
			size_t length = strlen(sync_message);
			snprintf(sync_message + length, sizeof(sync_message) - length, " from %.120s.", esync_source);
		}
		sync_free_items();
		kirikiri_load_system_save();
		sync_step = SYNC_DONE;
		return;
	}
	esync_server_folders(ftp);
	EsyncCopied copied;
	esync_copy(work, ftp, &copied);
	int pulled_slots[SYNC_ITEMS_MAX], pushed_slots[SYNC_ITEMS_MAX];
	int pulled = copied.pulled, pushed = copied.pushed, failed = copied.failed, merged = 0, bridged = 0;
	int newest_here = copied.newest_here, newest_there = copied.newest_there;
	for (int i = 0; i < pulled; ++i) pulled_slots[i] = sync_items[copied.pulled_items[i]].slot;
	for (int i = 0; i < pushed; ++i) pushed_slots[i] = sync_items[copied.pushed_items[i]].slot;
	/* the system flags and the settings, both ways */
	for (int k = 0; k < 2 && ksync_prefix[0]; ++k) {
		char name[96], remote_path[600];
		snprintf(name, sizeof(name), "%s%s", ksync_prefix, k == 0 ? "su.ksd" : "sc.ksd");
		esync_local_path(name, path, sizeof(path));
		esync_remote_path(name, remote_path, sizeof(remote_path));
		size_t here_size = 0, there_size = 0, size_here = 0, size_there = 0;
		unsigned char *here = read_local(path, &here_size), *there = NULL;
		if (ftp_get(ftp, remote_path, &there, &there_size) != 0) there = NULL, there_size = 0;
		if (here == NULL) here_size = 0;
		unsigned char *new_here = NULL, *new_there = NULL;
		if (k == 0) {
			new_here = kirikiri_merge_system_file(here, here_size, there, there_size, newest_here, &size_here);
			new_there = kirikiri_merge_system_file(here, here_size, there, there_size, newest_there, &size_there);
		} else {
			if (pulled > 0 || here == NULL) new_here = kirikiri_settings_file(here, here_size, there, there_size, pulled_slots, pulled, &size_here);
			if (pushed > 0 || there == NULL) new_there = kirikiri_settings_file(there, there_size, here, here_size, pushed_slots, pushed, &size_there);
		}
		if (new_here != NULL && (here == NULL || here_size != size_here || memcmp(here, new_here, size_here))) {
			if (kirikiri_write_file(path, new_here, size_here) == 0) ++merged;
			else ++failed;
		}
		if (new_there != NULL && (there == NULL || there_size != size_there || memcmp(there, new_there, size_there))) {
			if (ftp_put(ftp, remote_path, new_there, size_there) == 0) ++merged;
			else ++failed;
		}
		free(here);
		free(there);
		free(new_here);
		free(new_there);
	}
	int progress = bridge_share_progress(ftp, &failed);   /* endings, read marks, unlocks with the conversion */
	for (int i = 0; i < sync_item_count; ++i) {
		SyncItem *item = &sync_items[i];
		if (item->slot != ESYNC_BRIDGE || item->status == SYNC_SAME) continue;
		if (item->status == SYNC_LOCAL_NEWER && work != WORK_PULL) bridged = bridge_to_3dvn(ftp, why, sizeof(why)) ? 1 : -1;
		if (item->status == SYNC_REMOTE_NEWER && work != WORK_PUSH) {
			bridged = bridge_to_kirikiri(item->remote, item->remote_size, item->remote_time, why, sizeof(why)) ? 2 : -1;
		}
	}
	ftp_close(ftp);
	ftp_net_exit();
	sync_free_items();
	kirikiri_load_system_save();
	const char *bridge = bridged == 1 ? " The newest save continues in 3DVN (its resume)."
		: bridged == 2 ? " KiriKiri continues the 3DVN resume on the next Play." : "";
	if (failed) {
		snprintf(sync_message, sizeof(sync_message), "%d save(s) downloaded, %d uploaded, %d failed: %s",
			pulled, pushed, failed, ftp->error[0] ? ftp->error : "could not write");
	} else {
		snprintf(sync_message, sizeof(sync_message), "%s%d save(s) downloaded, %d uploaded%s.%s",
			pulled + pushed ? "Done: " : "", pulled, pushed, merged ? "; flags and settings merged" : "", bridge);
	}
	if (progress > 0) {
		size_t length = strlen(sync_message);
		snprintf(sync_message + length, sizeof(sync_message) - length, " Endings and read text shared with 3DVN.");
	}
	if (bridged < 0) {
		size_t length = strlen(sync_message);
		snprintf(sync_message + length, sizeof(sync_message) - length, " Not carried over to 3DVN / KiriKiri: %s.", why);
	}
	sync_step = SYNC_DONE;
}

static int kirikiri_auto_import(char *message, size_t size);
static const EngineSaves kirikiri_saves = {
	"kirikiri", kirikiri_sync_scan, kirikiri_sync_apply, launch_kirikiri, kirikiri_auto_import,
	"Pull: the server's saves replace yours. Push: yours replace the server's. Endings and "
	"read marks are merged either way. 3DVN: the newest save, continued on the other side.",
};

/* ---- ONScripter's adapter (platform/onscripter/README.md, "Save sync") ----
   The game's save folder (onscripter_savedir) against the server's /3dvn/onscripter/<name>/:
   saveN.dat whole, the newer one by the file's date (the save holds none; ONScripter's own
   save list shows the file date). Dates are kept when a file is copied here; the server
   cannot be trusted to keep them, so they go along in its times.txt ("<seconds> <name>").
   gloval.sav (global variables: endings, unlocks), kidoku.dat (read marks) and NScrflog.dat
   (pictures and music seen) are merged both ways (engine_saves.h: never anything taken
   away); envdata (the engine's settings: window, volume) stays each device's own. */
static char *osync_times;   /* the server's times.txt, from the scan */
static void obridge_scan(FtpConn *ftp);

static void onscripter_sync_scan(FtpConn *ftp)
{
	static char listing[16384];
	char folder[400], name[128], path[600];
	sync_free_items();
	sync_differ = 0;
	free(osync_times);
	osync_times = NULL;
	if (ftp == NULL || esync_list(ftp, listing, sizeof(listing)) < 0) return;
	size_t size = 0;
	unsigned char *times = NULL;
	if (in_listing(listing, "times.txt\n") && esync_get(ftp, "times.txt", &times, &size) == 0) osync_times = (char *)times;
	onscripter_savedir(folder, sizeof(folder));
	DIR *dir = opendir(folder);
	struct dirent *entry;
	while (dir != NULL && (entry = readdir(dir)) != NULL) {
		int number = nscripter_slot_number(entry->d_name);
		if (number < 0) continue;
		SyncItem *item = esync_item(entry->d_name, number);
		snprintf(path, sizeof(path), "%s/%s", folder, entry->d_name);
		if (item != NULL) item->local_time = engine_file_time(path);
	}
	if (dir != NULL) closedir(dir);
	for (const char *line = listing; esync_next_name(&line, name, sizeof(name));) {
		int number = nscripter_slot_number(name);
		if (number < 0) continue;
		SyncItem *item = esync_item(name, number);
		if (item == NULL || esync_get(ftp, name, &item->remote, &item->remote_size) != 0) continue;
		item->remote_time = engine_times_get(osync_times, name);
	}
	esync_compare(ftp);
	obridge_scan(ftp);
	esync_scan_done(ftp, "Merging the game's progress...");
}

/* A file both sides add to, merged (merge(local, remote)) and written where it differs:
   here (a .bak kept) and on the server. How many sides changed; *failed counts errors. */
static int esync_merge(FtpConn *ftp, const char *name, unsigned char *(*merge)(const unsigned char *, size_t,
	const unsigned char *, size_t, size_t *), int *failed)
{
	char path[600], remote_path[600];
	esync_local_path(name, path, sizeof(path));
	esync_remote_path(name, remote_path, sizeof(remote_path));
	size_t here_size = 0, there_size = 0, size = 0;
	unsigned char *here = read_local(path, &here_size), *there = NULL;
	if (ftp_get(ftp, remote_path, &there, &there_size) != 0) there = NULL, there_size = 0;
	if (here == NULL) here_size = 0;
	int changed = 0;
	unsigned char *merged = here != NULL || there != NULL ? merge(here, here_size, there, there_size, &size) : NULL;
	if (merged != NULL) {
		if (here == NULL || here_size != size || memcmp(here, merged, size)) {
			if (kirikiri_write_file(path, merged, size) == 0) ++changed;
			else ++*failed;
		}
		if (there == NULL || there_size != size || memcmp(there, merged, size)) {
			if (ftp_put(ftp, remote_path, merged, size) == 0) ++changed;
			else ++*failed;
		}
	}
	free(here);
	free(there);
	free(merged);
	return changed;
}

/* The ONScripter game's 3DVN conversion: bridge_converted. */
static int onscripter_converted(char *name, size_t name_size, char *dir, size_t dir_size)
{
	return bridge_converted(name, name_size, dir, dir_size);
}

/* Endings and the other global flags shared with the 3DVN conversion (README "Save sync",
   (c)): the conversion keeps NScripter's variable numbers, so 3DVN's g_vN in
   saves/<converted>.3vglobal is gloval.sav's variable N. Each side gets the larger value of
   every variable (only numbers; nothing taken away, so running it again changes nothing).
   With a server (ftp), the .3vglobal is first merged with the server's copy (as the
   converted game's own sync does) and both files are written there too (gloval.sav: the
   server's merged with ours first). How many values changed; *failed counts errors. */
int onscripter_share_progress(FtpConn *ftp, int *failed)
{
	char name[64], dir[300], globals_file[300], file[300], gloval[600], remote[600];
	if (!onscripter_converted(name, sizeof(name), dir, sizeof(dir))) return 0;
	int changed = 0, count = 0;
	snprintf(globals_file, sizeof(globals_file), SAVES_DIR "/%s.3vglobal", name);
	if (ftp != NULL) {
		snprintf(file, sizeof(file), "%s/saves", sync_folder);
		ftp_mkdir(ftp, file);
		snprintf(file, sizeof(file), "%s.3vglobal", name);
		sync_merge_file(ftp, globals_file, "saves", file, 1, &changed);
	}
	esync_local_path("gloval.sav", gloval, sizeof(gloval));
	size_t size = 0, text_size = 0;
	unsigned char *data = read_local(gloval, &size);
	static int values[ONSCRIPTER_GLOBALS];
	int held = data != NULL ? nscripter_globals_read(data, size, ONSCRIPTER_GLOBAL_BORDER, values, ONSCRIPTER_GLOBALS) : -1;
	if (held <= 0) {   /* never played (no gloval.sav yet): next time */
		free(data);
		return 0;
	}
	char *text = (char *)read_local(globals_file, &text_size);
	size_t additions_size = 64, additions_used = 0;
	char *additions = malloc(additions_size);
	if (additions == NULL) {
		free(data);
		free(text);
		return 0;
	}
	additions[0] = '\0';
	int updated = 0;
	for (const char *p = text; p != NULL && *p;) {   /* 3DVN -> gloval.sav */
		char key[GS_NAME_LEN];
		long value;
		int number;
		if (sscanf(p, "%31s %ld", key, &value) == 2 && sscanf(key, "g_v%d", &number) == 1
			&& number >= ONSCRIPTER_GLOBAL_BORDER && number - ONSCRIPTER_GLOBAL_BORDER < held
			&& value > values[number - ONSCRIPTER_GLOBAL_BORDER]) {
			size_t new_size = 0;
			unsigned char *next = nscripter_globals_set(data, size, ONSCRIPTER_GLOBAL_BORDER, number, (int)value, &new_size);
			if (next != NULL) {
				free(data);
				data = next;
				size = new_size;
				values[number - ONSCRIPTER_GLOBAL_BORDER] = (int)value;
				++updated;
			}
		}
		p = strchr(p, '\n');
		if (p != NULL) ++p;
	}
	for (int i = 0; i < held && i < ONSCRIPTER_GLOBALS; ++i) {   /* gloval.sav -> 3DVN */
		if (values[i] <= 0) continue;
		if (additions_used + 48 > additions_size) {
			char *more = realloc(additions, additions_size *= 2);
			if (more == NULL) break;
			additions = more;
		}
		additions_used += (size_t)snprintf(additions + additions_used, additions_size - additions_used, "g_v%d %d\n",
			i + ONSCRIPTER_GLOBAL_BORDER, values[i]);
	}
	char *merged = merge_globals_text(text != NULL ? text : "", additions);
	int text_changed = merged != NULL && (text == NULL ? merged[0] != '\0' : strcmp(text, merged) != 0);
	if (text_changed) {
		++count;
		if (write_local(globals_file, (const unsigned char *)merged, strlen(merged)) != 0) ++*failed;
		snprintf(remote, sizeof(remote), "%s/saves/%s.3vglobal", sync_folder, name);
		if (ftp != NULL && ftp_put(ftp, remote, (const unsigned char *)merged, strlen(merged)) != 0) ++*failed;
	}
	if (updated > 0) {
		count += updated;
		if (kirikiri_write_file(gloval, data, size) != 0) ++*failed;
		if (ftp != NULL) {   /* the server's gloval.sav: merged with ours (as esync_merge did) */
			esync_remote_path("gloval.sav", remote, sizeof(remote));
			unsigned char *there = NULL, *both = NULL;
			size_t there_size = 0, both_size = 0;
			if (ftp_get(ftp, remote, &there, &there_size) != 0) there = NULL, there_size = 0;
			both = nscripter_merge_globals(data, size, there, there_size, &both_size);
			if (both == NULL || ftp_put(ftp, remote, both, both_size) != 0) ++*failed;
			free(there);
			free(both);
		}
	}
	if (count > 0) vn_log("onscripter: shared %d globals with %s (%d to gloval.sav)", count, name, updated);
	free(merged);
	free(additions);
	free(text);
	free(data);
	return count + changed;
}

/* ---- ONScripter <-> the 3DVN conversion (README "Save sync" (b); onscripter_bridge.c) ----
   With "converted <name>" and the conversion's onscripter.map (import_tsukihime.py writes
   it), the review has a 3DVN row, as KiriKiri's: the newest saveN.dat (here or on the
   server) against the conversion's resume (here or on the server). ONScripter newer: the
   resume is made from that save. 3DVN newer: a saveN.dat is made from the resume (the newest
   saveN.dat as the template) in a free slot (the same one the next time), dated with the
   resume's time; ONScripter's Load lists it. */

/* The conversion's map and the game's script (nscript.dat decoded), if they belong
   together; else NULL and why. */
static OnsMap *obridge_map(const char *dir, char **script, size_t *script_size, char *why, size_t why_size)
{
	char *text = bridge_text(dir, "onscripter.map"), path[600];
	OnsMap *map = text != NULL ? ons_map_parse(text) : NULL;
	free(text);
	if (map == NULL) {
		snprintf(why, why_size, "the conversion has no onscripter.map (convert it again)");
		return NULL;
	}
	size_t size = 0;
	snprintf(path, sizeof(path), "%s/nscript.dat", game_dir);
	unsigned char *data = kirikiri_read_file(path, &size);
	if (data == NULL || (long)size != ons_map_script_size(map)) {
		snprintf(why, why_size, data == NULL ? "no nscript.dat in the game" : "the conversion is of another nscript.dat");
		free(data);
		ons_map_free(map);
		return NULL;
	}
	for (size_t i = 0; i < size; ++i) data[i] ^= 0x84;
	*script = (char *)data;
	*script_size = size;
	return map;
}

static GsProgram *obridge_part(const char *part, void *context)
{
	return bridge_chapter((const char *)context, part);
}

/* The conversion's save fingerprint: main.3vs and its includes (as start_game counts them). */
static unsigned obridge_hash;
static char *obridge_hash_load(const char *name, void *context)
{
	char *text = bridge_load(name, context);
	for (const char *p = text; p != NULL && *p; ++p) obridge_hash = (obridge_hash ^ (unsigned char)*p) * 16777619u;
	return text;
}

static unsigned obridge_script_hash(const char *dir)
{
	char path[600], error[GS_TEXT_LEN];
	struct stat info;
	size_t size = 0;
	snprintf(path, sizeof(path), "%s" PACK_SUFFIX, dir);
	int packed = stat(path, &info) == 0 && pack_open(path, dir, stat(dir, &info) == 0 && S_ISDIR(info.st_mode));
	snprintf(path, sizeof(path), "%s/" SCRIPT_FILE, dir);
	unsigned char *source = read_file(path, &size);
	obridge_hash = 2166136261u;
	for (size_t i = 0; source != NULL && i < size; ++i) obridge_hash = (obridge_hash ^ source[i]) * 16777619u;
	GsProgram *program_main = source != NULL ? gs_compile_ex((const char *)source, obridge_hash_load, (void *)dir, error, sizeof(error)) : NULL;
	gs_free(program_main);
	free(source);
	if (packed) pack_close();
	return obridge_hash;
}

/* The newest saveN.dat here: its name (and time); 0 if none. */
static int obridge_newest(char *name, size_t size, long long *when)
{
	char folder[400], path[700];
	onscripter_savedir(folder, sizeof(folder));
	DIR *dir = opendir(folder);
	struct dirent *entry;
	long long best = -1;
	while (dir != NULL && (entry = readdir(dir)) != NULL) {
		if (nscripter_slot_number(entry->d_name) < 0) continue;
		snprintf(path, sizeof(path), "%s/%s", folder, entry->d_name);
		long long time = engine_file_time(path);
		if (time > best) {
			best = time;
			snprintf(name, size, "%s", entry->d_name);
		}
	}
	if (dir != NULL) closedir(dir);
	if (when != NULL) *when = best;
	return best >= 0;
}

/* The 3DVN row (after the slots were compared), or why there is none (esync_note). */
static void obridge_scan(FtpConn *ftp)
{
	char name[64], dir[300], *script = NULL;
	size_t script_size = 0;
	esync_note[0] = '\0';
	if (ftp == NULL || !bridge_converted(name, sizeof(name), dir, sizeof(dir))) return;
	OnsMap *map = obridge_map(dir, &script, &script_size, esync_note, sizeof(esync_note));
	if (map != NULL) bridge_scan(ftp);
	ons_map_free(map);
	free(script);
}

/* A whole 3DVN save file: the main block, then the loop block and the variables past it. */
static int decode_save_file(const unsigned char *data, size_t size, SaveData *save)
{
	if (!save_decode(data, size, save)) return 0;
	if (size <= SAVE_FILE_SIZE + 4) return 1;
	const unsigned char *rest = data + SAVE_FILE_SIZE;
	size_t loop = !memcmp(rest, "BGL1", 4) ? GS_BGLOOP_V1_SAVE_SIZE : !memcmp(rest, "BGL2", 4) ? GS_BGLOOP_SAVE_SIZE : 0;
	if (loop == 0 || SAVE_FILE_SIZE + loop > size) return 1;
	return save_decode_vars(rest + loop, size - SAVE_FILE_SIZE - loop, save) >= 0;
}

/* ONScripter -> 3DVN: the newest saveN.dat here as the conversion's resume (here and on the
   server). 1 done; else 0 and why. */
static int obridge_to_3dvn(FtpConn *ftp, char *why, size_t why_size)
{
	char name[64], dir[300], slot[64], path[600], *script = NULL;
	size_t script_size = 0, size = 0;
	long long when = 0;
	if (!bridge_converted(name, sizeof(name), dir, sizeof(dir)) || !obridge_newest(slot, sizeof(slot), &when)) return 0;
	OnsMap *map = obridge_map(dir, &script, &script_size, why, why_size);
	if (map == NULL) return 0;
	esync_local_path(slot, path, sizeof(path));
	unsigned char *data = kirikiri_read_file(path, &size);
	esync_local_path("gloval.sav", path, sizeof(path));
	size_t globals_size = 0;
	unsigned char *globals_data = kirikiri_read_file(path, &globals_size);
	static int globals[ONSCRIPTER_GLOBALS];
	int count = nscripter_globals_read(globals_data, globals_size, ONSCRIPTER_GLOBAL_BORDER, globals, ONSCRIPTER_GLOBALS);
	if (count > ONSCRIPTER_GLOBALS) count = ONSCRIPTER_GLOBALS;
	NscripterSave ns;
	SaveData *save = calloc(1, sizeof(SaveData));
	NvlPage *page = malloc(sizeof(NvlPage));
	int ok = 0;
	if (save == NULL || page == NULL) {
		snprintf(why, why_size, "out of memory");
	} else if (!nscripter_save_read(data, size, &ns)) {
		snprintf(why, why_size, "%s can't be read", slot);
	} else if (ons_to_3dvn(map, &ns, script, script_size, obridge_part, dir, globals, count > 0 ? count : 0,
		obridge_script_hash(dir), when, save, page, why, why_size)) {
		size_t total = 0;
		unsigned char *encoded = ons_encode_3vsav(save, page, &total);
		snprintf(path, sizeof(path), SAVES_DIR "/%s_resume" SAVE_EXT, name);
		ok = encoded != NULL && write_local(path, encoded, total) == 0;
		if (ok && ftp != NULL) {
			snprintf(path, sizeof(path), "%s/saves", sync_folder);
			ftp_mkdir(ftp, path);
			snprintf(path, sizeof(path), "%s/saves/%s_resume" SAVE_EXT, sync_folder, name);
			ok = ftp_put(ftp, path, encoded, total) == 0;
		}
		if (!ok) snprintf(why, why_size, "could not write the 3DVN resume");
		vn_log("bridge: %s line %d -> %s pc %d \"%.40s\"", slot, ns.line + 1, gs_variable_text(&save->state, "_script"),
			save->state.pc, save->event.text);
		free(encoded);
	}
	free(page);
	free(save);
	free(globals_data);
	free(data);
	free(script);
	ons_map_free(map);
	return ok;
}

/* The game's save slots (NScripter's savenumber, default 9). */
static int obridge_slots(const char *script)
{
	const char *at = script != NULL ? strstr(script, "savenumber ") : NULL;
	int count = at != NULL ? atoi(at + 11) : 0;
	return count > 0 && count <= 99 ? count : 9;
}

/* 3DVN -> ONScripter: a saveN.dat from the conversion's resume (data), dated `when`, here;
   *slot its file name. 1 done; else 0 and why. */
static int obridge_from_3dvn(const unsigned char *data, size_t data_size, long long when, char *slot, size_t slot_size,
	char *why, size_t why_size)
{
	char name[64], dir[300], newest[64], path[600], *script = NULL;
	size_t script_size = 0, template_size = 0;
	if (!bridge_converted(name, sizeof(name), dir, sizeof(dir))) return 0;
	if (!obridge_newest(newest, sizeof(newest), NULL)) {
		snprintf(why, why_size, "no ONScripter save to start from yet (save once in the game)");
		return 0;
	}
	OnsMap *map = obridge_map(dir, &script, &script_size, why, why_size);
	if (map == NULL) return 0;
	esync_local_path(newest, path, sizeof(path));
	unsigned char *template_data = kirikiri_read_file(path, &template_size), *out = NULL;
	SaveData *save = calloc(1, sizeof(SaveData));
	size_t size = 0;
	int ok = 0;
	if (save == NULL || !decode_save_file(data, data_size, save)) {
		snprintf(why, why_size, "the 3DVN resume can't be read");
	} else if ((out = ons_from_3dvn(map, template_data, template_size, save, obridge_part, dir, script, script_size,
		&size, why, why_size)) != NULL) {
		/* the slot: the one it wrote the last time, else the first free one */
		int number = 0, slots = obridge_slots(script);
		esync_local_path("3dvn-slot.txt", path, sizeof(path));
		FILE *file = fopen(path, "rb");
		if (file != NULL) {
			if (fscanf(file, "%d", &number) != 1) number = 0;
			fclose(file);
		}
		for (int n = 1; number <= 0 && n <= slots; ++n) {
			char candidate[32];
			snprintf(candidate, sizeof(candidate), "save%d.dat", n);
			esync_local_path(candidate, path, sizeof(path));
			int taken = engine_file_time(path) > 0;
			for (int i = 0; i < sync_item_count && !taken; ++i) taken = !strcmp(sync_items[i].file, candidate);
			if (!taken) number = n;
		}
		if (number <= 0) {
			snprintf(why, why_size, "no free save slot (1-%d)", slots);
		} else {
			snprintf(slot, slot_size, "save%d.dat", number);
			esync_local_path(slot, path, sizeof(path));
			ok = kirikiri_write_file(path, out, size) == 0;
			if (ok) {
				engine_set_file_time(path, when);
				esync_local_path("3dvn-slot.txt", path, sizeof(path));
				file = fopen(path, "wb");
				if (file != NULL) {
					fprintf(file, "%d\n", number);   /* the bridge's slot, used again next time */
					fclose(file);
				}
				vn_log("bridge: 3DVN %s pc %d \"%.40s\" -> %s", gs_variable_text(&save->state, "_script"), save->state.pc,
					save->event.text, slot);
			} else {
				snprintf(why, why_size, "could not write %s", slot);
			}
		}
	}
	free(out);
	free(save);
	free(template_data);
	free(script);
	ons_map_free(map);
	return ok;
}

static void onscripter_sync_apply(int work, FtpConn *ftp)
{
	char path[600], remote_path[600], note[160];
	if (ftp == NULL) return;   /* Import saves copies directly (onscripter_import) */
	snprintf(note, sizeof(note), "%s", esync_note);
	esync_server_folders(ftp);
	EsyncCopied copied;
	esync_copy(work, ftp, &copied);
	int failed = copied.failed, merged = 0;
	/* the dates: kept on the files copied here, sent along with those copied there */
	for (int i = 0; i < copied.pulled; ++i) {
		const SyncItem *item = &sync_items[copied.pulled_items[i]];
		esync_local_path(item->file, path, sizeof(path));
		if (item->remote_time > 0) engine_set_file_time(path, item->remote_time);
	}
	char *times = osync_times != NULL ? strdup(osync_times) : NULL;
	for (int i = 0; i < copied.pushed; ++i) {
		const SyncItem *item = &sync_items[copied.pushed_items[i]];
		char *next = engine_times_set(times, item->file, item->local_time);
		if (next != NULL) {
			free(times);
			times = next;
		}
	}
	/* the 3DVN row: the newest save continued on the other side */
	int bridged = 0, times_changed = copied.pushed > 0;
	char why[160] = "";
	for (int i = 0; i < sync_item_count; ++i) {
		SyncItem *item = &sync_items[i];
		if (item->slot != ESYNC_BRIDGE || item->status == SYNC_SAME) continue;
		if (item->status == SYNC_LOCAL_NEWER && work != WORK_PULL) bridged = obridge_to_3dvn(ftp, why, sizeof(why)) ? 1 : -1;
		if (item->status == SYNC_REMOTE_NEWER && work != WORK_PUSH) {
			char slot[64];
			bridged = obridge_from_3dvn(item->remote, item->remote_size, item->remote_time, slot, sizeof(slot), why,
				sizeof(why)) ? 2 : -1;
			if (bridged == 2) {   /* the new slot on the server too */
				size_t size = 0;
				esync_local_path(slot, path, sizeof(path));
				unsigned char *data = read_local(path, &size);
				esync_remote_path(slot, remote_path, sizeof(remote_path));
				if (data == NULL || ftp_put(ftp, remote_path, data, size) != 0) ++failed;
				free(data);
				char *next = engine_times_set(times, slot, item->remote_time);
				if (next != NULL) {
					free(times);
					times = next;
					times_changed = 1;
				}
			}
		}
	}
	if (times_changed && times != NULL) {
		esync_remote_path("times.txt", remote_path, sizeof(remote_path));
		if (ftp_put(ftp, remote_path, (const unsigned char *)times, strlen(times)) != 0) ++failed;
	}
	free(times);
	/* the game's progress, both ways */
	merged += esync_merge(ftp, "gloval.sav", nscripter_merge_globals, &failed);
	merged += esync_merge(ftp, "kidoku.dat", nscripter_merge_kidoku, &failed);
	merged += esync_merge(ftp, "NScrflog.dat", nscripter_merge_log, &failed);
	int shared = onscripter_share_progress(ftp, &failed);   /* endings with the 3DVN conversion */
	ftp_close(ftp);
	ftp_net_exit();
	sync_free_items();
	free(osync_times);
	osync_times = NULL;
	onscripter_load_globals();
	if (failed) {
		snprintf(sync_message, sizeof(sync_message), "%d save(s) downloaded, %d uploaded, %d failed: %s",
			copied.pulled, copied.pushed, failed, ftp->error[0] ? ftp->error : "could not write");
	} else {
		snprintf(sync_message, sizeof(sync_message), "%s%d save(s) downloaded, %d uploaded%s.",
			copied.pulled + copied.pushed ? "Done: " : "", copied.pulled, copied.pushed,
			merged ? "; endings, read text and unlocks merged" : "");
	}
	if (shared > 0) {
		size_t length = strlen(sync_message);
		snprintf(sync_message + length, sizeof(sync_message) - length, " Endings shared with 3DVN.");
	}
	if (bridged != 0) {
		size_t length = strlen(sync_message);
		if (bridged > 0) {
			snprintf(sync_message + length, sizeof(sync_message) - length, "%s", bridged == 1
				? " The newest save continues in 3DVN (its resume)." : " The 3DVN resume is a save in ONScripter's Load.");
		} else {
			snprintf(sync_message + length, sizeof(sync_message) - length, " Not carried over to 3DVN / ONScripter: %.100s.", why);
		}
	} else if (note[0]) {   /* why the newest save is not carried over */
		size_t length = strlen(sync_message);
		snprintf(sync_message + length, sizeof(sync_message) - length, " Not carried over to 3DVN: %.100s.", note);
	}
	sync_step = SYNC_DONE;
}

static const EngineSaves onscripter_saves = {
	"onscripter", onscripter_sync_scan, onscripter_sync_apply, launch_onscripter, onscripter_auto_import,
	"Pull: the server's saves replace yours. Push: yours replace the server's. Endings, read "
	"text and unlocks are merged either way. Replaced files are kept as .bak.",
};

/* The sync around Play (then_play: before it; else after the engine exits). */
static void esync_begin(int then_play)
{
	char message[300];
	open_panel(PANEL_SYNC);
	esync_then_play = then_play;
	snprintf(message, sizeof(message), "%s%s%s", then_play && esync_imported[0] ? esync_imported : "",
		then_play && esync_imported[0] ? ".\n\n" : "",
		then_play ? "Syncing saves before playing..." : "Syncing the saves just made...");
	sync_start(WORK_SCAN, message);
}

/* The engine has exited: with auto sync on, the saves made meanwhile are synced. */
void esync_exited(void)
{
	if (sync_configured() && esync_engine()->scan != NULL) esync_begin(0);
}

/* Play, for a game in its own engine: with an empty save folder, the saves in the game's
   folder are imported first (said for a moment before the engine covers the screen); with
   auto sync on, the game's saves are synced (and again when the engine exits); then the
   engine. */
void play_engine(void)
{
	const EngineSaves *engine = esync_engine();
	esync_imported[0] = '\0';
	if (engine->auto_import != NULL && engine->auto_import(esync_imported, sizeof(esync_imported)) <= 0) {
		esync_imported[0] = '\0';
	} else if (engine->auto_import != NULL) {
		build_title_items();   /* Import saves may be gone */
	}
	if (sync_configured() && engine->scan != NULL) {
		esync_begin(1);
		return;
	}
	esync_launch();
}

/* The engine starts now, or after the import's notice has been seen. */
void esync_launch(void)
{
	if (esync_imported[0]) {
		snprintf(notice, sizeof(notice), "%.90s", esync_imported);
		esync_imported[0] = '\0';
		esync_launch_at = now_ms() + 2500;
		if (esync_launch_at == 0) esync_launch_at = 1;
		return;
	}
	esync_engine()->launch();
}

/* Each frame: the engine's delayed start (esync_launch). */
void esync_launch_poll(void)
{
	if (esync_launch_at == 0 || (int)(now_ms() - esync_launch_at) < 0) return;
	esync_launch_at = 0;
	if (esync_engine() != NULL) esync_engine()->launch();
}

/* Play with an empty save folder: the game's own saves (a Windows install's savedata/, or
   "saves FOLDER" in its .kirikiri.txt) imported first, as Import saves does. How many. */
static int kirikiri_import_source(const char *dir, char *prefix, size_t size);
static int kirikiri_auto_import(char *message, size_t size)
{
	static KirikiriFolder here;
	char own[400], places[2][400], prefix[64], why[200];
	kirikiri_datapath(own, sizeof(own));
	if (kirikiri_folder_scan(own, NULL, &here) > 0) return 0;   /* saves here: never */
	int count = 0;
	snprintf(places[count++], sizeof(places[0]), "%s/savedata", game_dir);
	if (kirikiri_setting(games_dir, game_name, "saves", places[count], sizeof(places[0]))) ++count;
	for (int i = 0; i < count; ++i) {
		if (!kirikiri_import_source(places[i], prefix, sizeof(prefix))) continue;
		int copied = kirikiri_import(places[i], own, prefix, why, sizeof(why));
		if (copied < 0) {
			snprintf(message, size, "%.150s", why);
		} else if (copied > 0) {
			snprintf(message, size, "Imported %d save%s from %.80s", copied, copied == 1 ? "" : "s", i == 0 ? "the game folder" : places[i]);
		} else {
			snprintf(message, size, "Imported the game's progress from %.80s", i == 0 ? "the game folder" : places[i]);
		}
		vn_log("kirikiri: %s", message);
		kirikiri_load_system_save();
		return copied != 0 ? (copied < 0 ? 1 : copied) : 1;
	}
	return 0;
}

/* Folders with this game's saves to import: the game's own savedata/ (a Windows install),
   one named in its .kirikiri.txt ("saves FOLDER"), Kirikiri SDL2's shared folder
   ($VN_KIRIKIRI_IMPORT instead, for tests). The save name in each: ksync_prefix. */
static int kirikiri_import_source(const char *dir, char *prefix, size_t size)
{
	char own[400], named[64];
	struct stat info;
	kirikiri_datapath(own, sizeof(own));
	size_t length = strlen(own);
	if (length > 1 && own[length - 1] == '/') own[length - 1] = '\0';
	if (stat(dir, &info) != 0 || !S_ISDIR(info.st_mode) || !strcmp(dir, own)) return 0;
	if (kirikiri_setting(games_dir, game_name, "savename", named, sizeof(named))) {
		snprintf(prefix, size, "%s", named);
	} else if (!kirikiri_pick_prefix(dir, game_dir, prefix, size)) {
		return 0;
	}
	static KirikiriFolder found;
	if (kirikiri_folder_scan(dir, prefix, &found) <= 0) return 0;
	return 1;
}

int kirikiri_import_sources(char folders[][400], int max)
{
	char places[3][400], prefix[64];
	int count = 0, found = 0;
	snprintf(places[count++], 400, "%s/savedata", game_dir);
	if (kirikiri_setting(games_dir, game_name, "saves", places[count], 400)) ++count;
#ifdef VN_KIRIKIRI
	const char *chosen = getenv("VN_KIRIKIRI_IMPORT"), *data = getenv("XDG_DATA_HOME"), *home = getenv("HOME");
	if (chosen != NULL && chosen[0]) snprintf(places[count++], 400, "%s", chosen);
#if defined(__ANDROID__)
	else if (kirikiri_default_datapath(places[count], 400)) ++count;
#elif defined(__APPLE__)
	else if (home != NULL) snprintf(places[count++], 400, "%s/Library/Application Support/krkrsdl2", home);
#else
	else if (data != NULL && data[0] == '/') snprintf(places[count++], 400, "%s/krkrsdl2", data);
	else if (home != NULL) snprintf(places[count++], 400, "%s/.local/share/krkrsdl2", home);
#endif
	(void)home;
	(void)data;
#endif
	for (int i = 0; i < count; ++i) {
		if (folders == NULL) {
			/* only whether to offer Import saves (each time the menu is built): a folder with
			   save-like files; which are this game's is found when it is picked */
			char own[400], found_prefix[1][64];
			struct stat info;
			kirikiri_datapath(own, sizeof(own));
			size_t length = strlen(own);
			if (length > 1 && own[length - 1] == '/') own[length - 1] = '\0';
			if (stat(places[i], &info) == 0 && S_ISDIR(info.st_mode) && strcmp(places[i], own) != 0
				&& kirikiri_folder_prefixes(places[i], found_prefix, 1) > 0) ++found;
			continue;
		}
		if (!kirikiri_import_source(places[i], prefix, sizeof(prefix))) continue;
		if (found < max) snprintf(folders[found], 400, "%s", places[i]);
		++found;
	}
	return found;
}

/* Import saves: the review of one source folder (the next one with `source`). */
void kirikiri_import_open(int source)
{
	char folders[3][400];
	int count = kirikiri_import_sources(folders, 3);
	if (count == 0) {
		snprintf(notice, sizeof(notice), "No saves of this game to import");
		return;
	}
	if (panel != PANEL_SYNC) open_panel(PANEL_SYNC);
	esync_import_count = count;
	esync_import = source % count;
	snprintf(esync_source, sizeof(esync_source), "%s", folders[esync_import]);
	kirikiri_import_source(esync_source, ksync_prefix, sizeof(ksync_prefix));
	kirikiri_sync_scan(NULL);
}
