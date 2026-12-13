/* Save sync with a game-sync FTP server: its settings, comparing and copying saves, its screens,
   auto sync while playing and Continue's check for a newer resume. */

#include "app.h"

static void sync_load_config(void);

/* ---- Save sync with a game-sync FTP server (sync-server/) ----
   Settings in SETTINGS_DIR/sync.cfg ("address 192.168.0.10:2121", optional "user ...",
   "password ...", "folder /3dvn"). For the game being played: each save slot is
   compared with the server's copy (the newer one by the time it was saved), then the
   player picks Pull (server -> here), Push (here -> server) or Newest of each. Endings
   and unlocks (.3vglobal) and read lines (.3vread) are merged both ways. Saves are
   stored in the shared byte order; older Wii U saves are converted on the way. Every
   replaced file keeps a .bak copy (here and on the server). */
static int autosync_enabled;   /* see Auto sync below */
#define SYNC_KEYS 15

int sync_step, sync_cursor, sync_work, sync_wait;
char sync_address[64], sync_user[48], sync_password[64], sync_folder[64] = "/3dvn";
char sync_message[220];
SyncItem sync_items[SYNC_ITEMS_MAX > SAVE_SLOTS + 1 ? SYNC_ITEMS_MAX : SAVE_SLOTS + 1];
int esync_import = -1, esync_import_count, esync_then_play;
char esync_imported[160];   /* what the import on Play did (play_engine) */
char esync_note[160];       /* the review's remark (why there is no 3DVN row) */
u32 esync_launch_at;        /* the engine's start, delayed for that notice (now_ms) */
char esync_source[400], ksync_prefix[64];
int sync_item_count, sync_differ;
static const char *const sync_keys[SYNC_KEYS] = {"1", "2", "3", "Delete", "4", "5", "6", ".", "7", "8", "9", ":",
	"Back", "0", "Connect"};

int sync_configured(void)
{
	sync_load_config();
	return autosync_enabled && sync_address[0] != '\0';
}

/* A server is set up (auto sync on or not): Continue asks it for its resume. */
int sync_server_set(void)
{
	sync_load_config();
	return sync_address[0] != '\0';
}

static void sync_config_path(char *path, size_t size)
{
	snprintf(path, size, SETTINGS_DIR "/sync.cfg");
}

static void sync_load_config(void)
{
	char path[200], line[160];
	sync_config_path(path, sizeof(path));
	FILE *file = fopen(path, "r");
	if (file == NULL) return;
	while (fgets(line, sizeof(line), file) != NULL) {
		char key[32], value[128];
		if (sscanf(line, "%31s %127s", key, value) != 2) continue;
		if (!strcmp(key, "address")) snprintf(sync_address, sizeof(sync_address), "%s", value);
		else if (!strcmp(key, "user")) snprintf(sync_user, sizeof(sync_user), "%s", value);
		else if (!strcmp(key, "password")) snprintf(sync_password, sizeof(sync_password), "%s", value);
		else if (!strcmp(key, "folder")) snprintf(sync_folder, sizeof(sync_folder), "%s", value);
		else if (!strcmp(key, "auto")) autosync_enabled = atoi(value) != 0;
	}
	fclose(file);
}

static void sync_save_config(void)
{
	char path[200];
	mkdir(ROOT_DIR, 0777);
	mkdir(SETTINGS_DIR, 0777);
	sync_config_path(path, sizeof(path));
	FILE *file = fopen(path, "w");
	if (file == NULL) return;
	fprintf(file, "address %s\n", sync_address);
	if (sync_user[0]) fprintf(file, "user %s\n", sync_user);
	if (sync_password[0]) fprintf(file, "password %s\n", sync_password);
	if (strcmp(sync_folder, "/3dvn")) fprintf(file, "folder %s\n", sync_folder);
	if (autosync_enabled) fprintf(file, "auto 1\n");
	fclose(file);
}

void sync_free_items(void)
{
	esync_note[0] = '\0';
	for (int i = 0; i < sync_item_count; ++i) free(sync_items[i].remote);
	memset(sync_items, 0, sizeof(sync_items));
	sync_item_count = 0;
}

void sync_open(void)
{
	resume_checkpoint(0);   /* so the sync has where the player is now */
	autosync_finish();   /* never two syncs at once */
	sync_free_items();
	sync_load_config();
	if (sync_address[0] == '\0') {   /* most home networks: only the last number to type */
		snprintf(sync_address, sizeof(sync_address), "192.168.0.");
	}
	sync_step = SYNC_ADDRESS;
	sync_cursor = 14;   /* Connect */
	sync_work = WORK_NONE;
	sync_message[0] = '\0';
	esync_import = -1;
	esync_then_play = 0;
}

/* Sync Saves closed: a sync before Play (an engine) is over, on to the game. */
void sync_close(void)
{
	if (!esync_then_play) return;
	esync_then_play = 0;
	if (sync_step == SYNC_DONE) snprintf(notice, sizeof(notice), "%.90s", sync_message);
	esync_launch();
}

unsigned char *read_local(const char *path, size_t *size)
{
	FILE *file = fopen(path, "rb");
	if (file == NULL) return NULL;
	fseek(file, 0, SEEK_END);
	long length = ftell(file);
	fseek(file, 0, SEEK_SET);
	unsigned char *data = length >= 0 && length < (4L << 20) ? malloc((size_t)length + 1) : NULL;
	if (data != NULL && fread(data, 1, (size_t)length, file) != (size_t)length) {
		free(data);
		data = NULL;
	}
	fclose(file);
	if (data != NULL) {
		data[length] = '\0';
		*size = (size_t)length;
	}
	return data;
}

/* Writes a file, keeping the old one as .bak. */
int write_local(const char *path, const unsigned char *data, size_t size)
{
	char temporary[230], backup[230];
	snprintf(temporary, sizeof(temporary), "%s.new", path);
	snprintf(backup, sizeof(backup), "%s.bak", path);
	mkdir(ROOT_DIR, 0777);   /* a console that never saved has no folders yet */
	mkdir(SAVES_DIR, 0777);
	mkdir(SETTINGS_DIR, 0777);
	FILE *file = fopen(temporary, "wb");
	if (file == NULL) return -1;
	int ok = fwrite(data, 1, size, file) == size;
	ok = fclose(file) == 0 && ok;
	if (!ok) {
		remove(temporary);
		return -1;
	}
	remove(backup);
	rename(path, backup);
	return rename(temporary, path) == 0 ? 0 : -1;
}

/* When a save was made, read in either byte order; 0 if the data is not a save. */
long long save_data_time(const unsigned char *data, size_t size)
{
	SaveHeader header;
	return data != NULL && save_peek(data, size, &header) ? header.saved_at : 0;
}

/* A save in the shared format (the byte order every console reads); other data as is. */
static unsigned char *portable_save(const unsigned char *data, size_t size)
{
	unsigned char *out = malloc(size ? size : 1);
	if (out == NULL) return NULL;
	memcpy(out, data, size);
	SaveData *save = size >= SAVE_FILE_SIZE ? malloc(sizeof(*save)) : NULL;
	if (save == NULL) return out;
	if (save_decode(data, size, save)) save_encode(save, out);   /* rest of the file unchanged */
	free(save);
	return out;
}

/* Endings and unlocks: every flag keeps its highest value from either side. */
char *merge_globals_text(const char *a, const char *b)
{
	enum { MAX_FLAGS = GS_MAX_VARS };
	static char names[MAX_FLAGS][GS_NAME_LEN];
	static long values[MAX_FLAGS];
	int count = 0;
	const char *texts[2] = {a, b};
	for (int t = 0; t < 2; ++t) {
		const char *p = texts[t];
		while (p != NULL && *p) {
			char name[GS_NAME_LEN];
			long value;
			if (sscanf(p, "%31s %ld", name, &value) == 2 && is_global_name(name)) {
				int found = -1;
				for (int i = 0; i < count && found < 0; ++i) if (!strcmp(names[i], name)) found = i;
				if (found >= 0) {
					if (value > values[found]) values[found] = value;
				} else if (count < MAX_FLAGS) {
					snprintf(names[count], GS_NAME_LEN, "%s", name);
					values[count++] = value;
				}
			}
			p = strchr(p, '\n');
			if (p) ++p;
		}
	}
	char *out = malloc((size_t)count * (GS_NAME_LEN + 24) + 1);
	if (out == NULL) return NULL;
	size_t used = 0;
	out[0] = '\0';
	for (int i = 0; i < count; ++i) used += (size_t)sprintf(out + used, "%s %ld\n", names[i], values[i]);
	return out;
}

/* Read lines: records [length][name][u32 size, little-endian][bits]; bits OR-ed. */
static unsigned char *merge_read_marks(const unsigned char *a, size_t a_size, const unsigned char *b,
	size_t b_size, size_t *out_size)
{
	enum { MAX_MAPS = 512 };
	static const unsigned char *names[MAX_MAPS], *bits[MAX_MAPS][2];
	static unsigned name_len[MAX_MAPS], bit_len[MAX_MAPS][2];
	int count = 0;
	const unsigned char *data[2] = {a, b};
	size_t sizes[2] = {a_size, b_size};
	memset(bits, 0, sizeof(bits));
	memset(bit_len, 0, sizeof(bit_len));
	for (int side = 0; side < 2; ++side) {
		size_t pos = 0;
		while (data[side] != NULL && pos + 5 <= sizes[side]) {
			unsigned length = data[side][pos];
			if (pos + 1 + length + 4 > sizes[side]) break;
			const unsigned char *name = data[side] + pos + 1, *s = name + length;
			unsigned size = s[0] | s[1] << 8 | s[2] << 16 | (unsigned)s[3] << 24;
			if (pos + 5 + length + size > sizes[side]) break;
			int found = -1;
			for (int i = 0; i < count && found < 0; ++i) {
				if (name_len[i] == length && !memcmp(names[i], name, length)) found = i;
			}
			if (found < 0 && count < MAX_MAPS) {
				found = count++;
				names[found] = name;
				name_len[found] = length;
			}
			if (found >= 0) {
				bits[found][side] = s + 4;
				bit_len[found][side] = size;
			}
			pos += 5 + length + size;
		}
	}
	size_t total = 0;
	for (int i = 0; i < count; ++i) {
		unsigned size = bit_len[i][0] > bit_len[i][1] ? bit_len[i][0] : bit_len[i][1];
		total += 5 + name_len[i] + size;
	}
	unsigned char *out = malloc(total ? total : 1);
	if (out == NULL) return NULL;
	size_t used = 0;
	for (int i = 0; i < count; ++i) {
		unsigned size = bit_len[i][0] > bit_len[i][1] ? bit_len[i][0] : bit_len[i][1];
		out[used++] = (unsigned char)name_len[i];
		memcpy(out + used, names[i], name_len[i]);
		used += name_len[i];
		out[used++] = (unsigned char)size;
		out[used++] = (unsigned char)(size >> 8);
		out[used++] = (unsigned char)(size >> 16);
		out[used++] = (unsigned char)(size >> 24);
		for (unsigned k = 0; k < size; ++k) {
			unsigned char x = k < bit_len[i][0] ? bits[i][0][k] : 0, y = k < bit_len[i][1] ? bits[i][1][k] : 0;
			out[used++] = x | y;
		}
	}
	*out_size = used;
	return out;
}

static int sync_connect_to(FtpConn *ftp, const char *address, const char *user, const char *password,
	char *message, size_t message_size)
{
	char host[64];
	int port = 2121;
	snprintf(host, sizeof(host), "%s", address);
	char *colon = strchr(host, ':');
	if (colon != NULL) {
		*colon = '\0';
		port = atoi(colon + 1);
	}
	if (host[0] == '\0' || port <= 0) {
		snprintf(message, message_size, "Enter the server's address, e.g. 192.168.0.10:2121");
		return -1;
	}
	if (ftp_net_init() != 0) {
#ifdef __PSP__
		if (ftp_net_switch_off()) {
			snprintf(message, message_size, "The WLAN switch is off. Slide it on and try again.");
		} else {
			snprintf(message, message_size,
				"Couldn't join Wi-Fi. Is a connection saved in Network Settings, and in range?");
		}
#else
		snprintf(message, message_size, "Couldn't start the network. Is Wi-Fi on?");
#endif
		return -1;
	}
	if (ftp_connect(ftp, host, port, user, password) != 0) {
		snprintf(message, message_size, "%s: %s", address, ftp->error);
		ftp_net_exit();
		return -1;
	}
	return 0;
}

/* Connecting (Wi-Fi, then the server) runs on a worker so the player can cancel it: a
   network or server that does not answer takes up to half a minute to give up. The
   main thread polls it each frame (sync_connect_poll). A cancelled attempt is left to
   finish on its own and is then closed; no new one (manual or auto sync) starts before
   that, so two never start and stop the network at once. */
typedef struct {
	char address[64], user[48], password[64];
	char message[220];
	FtpConn ftp;
	int ok, work;
	volatile int finished, cancelled;
} SyncConnectJob;
static SyncConnectJob *connect_job;
static Thread connect_thread;

static void sync_connect_worker(void *arg)
{
	SyncConnectJob *job = arg;
	job->ok = sync_connect_to(&job->ftp, job->address, job->user, job->password, job->message,
		sizeof(job->message)) == 0;
	if (!job->ok) vn_log("sync: %s", job->message);
	__atomic_store_n(&job->finished, 1, __ATOMIC_RELEASE);
}

static int sync_connect_start(int work)
{
	if (connect_job != NULL) return 0;   /* a cancelled attempt is still giving up */
#ifdef __PSP__
	ftp_net_load_modules();   /* normally loaded at start-up already */
#endif
	SyncConnectJob *job = calloc(1, sizeof(*job));
	if (job == NULL) return 0;
	snprintf(job->address, sizeof(job->address), "%s", sync_address);
	snprintf(job->user, sizeof(job->user), "%s", sync_user);
	snprintf(job->password, sizeof(job->password), "%s", sync_password);
	job->work = work;
#ifdef __3DS__
	connect_thread = threadCreate(sync_connect_worker, job, 64 * 1024, 0x31, -2, false);
#else
	connect_thread = threadCreate(sync_connect_worker, job, 64 * 1024, 0, 0, false);
#endif
	if (connect_thread == NULL) {   /* said once, not retried every frame */
		free(job);
		vn_log("sync: no thread");
		snprintf(sync_message, sizeof(sync_message), "Couldn't start syncing (not enough memory?).");
		sync_step = work == WORK_SCAN ? SYNC_ADDRESS : SYNC_DONE;
		return 1;
	}
	connect_job = job;
	return 1;
}

static void sync_remote_path(char *path, size_t size, const char *folder, const char *name)
{
	snprintf(path, size, "%s/%s/%s", sync_folder, folder, name);
}

static void slot_file_name(int slot, char *name, size_t size)
{
	if (slot == RESUME_SLOT) snprintf(name, size, "%s_resume" SAVE_EXT, game_name);
	else snprintf(name, size, "%s_%d" SAVE_EXT, game_name, slot + 1);
}

/* Whether "NAME\n" is one of the lines of a listing. */
int in_listing(const char *listing, const char *line)
{
	size_t length = strlen(line);
	for (const char *p = listing; (p = strstr(p, line)) != NULL; p += length) {
		if (p == listing || p[-1] == '\n') return 1;
	}
	return 0;
}

/* The library's picture of where a resume save is (<game>_resume.jpg, source/thumb.c) goes
   with that save: pushed when the resume is pushed, pulled when it is pulled. A resume pulled
   without a picture drops the local one, so a card never shows another save's scene. */
static void resume_thumb_transfer(FtpConn *ftp, const char *folder, const char *game, int pull)
{
	char local_path[300], remote_path[300];
	snprintf(local_path, sizeof(local_path), SAVES_DIR "/%s_resume.jpg", game);
	snprintf(remote_path, sizeof(remote_path), "%s/saves/%s_resume.jpg", folder, game);
	if (pull) {
		unsigned char *data = NULL;
		size_t size = 0;
		if (ftp_get(ftp, remote_path, &data, &size) == 0 && data != NULL && size > 0) write_local(local_path, data, size);
		else remove(local_path);
		free(data);
		char old[300];   /* the BMP of older versions is replaced either way */
		snprintf(old, sizeof(old), SAVES_DIR "/%s_resume.bmp", game);
		remove(old);
	} else {
		size_t size = 0;
		unsigned char *data = read_local(local_path, &size);
		if (data != NULL) ftp_put(ftp, remote_path, data, size);
		free(data);
	}
}

/* Compares every slot with the server; fills sync_items. */
static void sync_scan(const FtpConn *connected)
{
	if (esync_engine() != NULL) {
		FtpConn ftp = *connected;
		esync_engine()->scan(&ftp);
		return;
	}
	FtpConn ftp = *connected;
	sync_free_items();
	char folder[128];
	snprintf(folder, sizeof(folder), "%s/saves", sync_folder);
	static char listing[16384];
	if (ftp_list(&ftp, folder, listing, sizeof(listing)) < 0) {
		snprintf(sync_message, sizeof(sync_message), "%s", ftp.error);
		ftp_close(&ftp);
		ftp_net_exit();
		sync_step = SYNC_ADDRESS;
		return;
	}
	sync_differ = 0;
	for (int slot = RESUME_SLOT; slot < SAVE_SLOTS; ++slot) {
		char name[160], local_path[200], remote_path[260], wanted[170];
		slot_file_name(slot, name, sizeof(name));
		save_path(slot, local_path, sizeof(local_path));
		snprintf(wanted, sizeof(wanted), "%s\n", name);
		size_t local_size = 0;
		unsigned char *local = read_local(local_path, &local_size);
		int on_server = in_listing(listing, wanted);
		SyncItem item = {slot, SYNC_SAME, save_data_time(local, local_size), 0, NULL, 0};
		if (on_server) {
			sync_remote_path(remote_path, sizeof(remote_path), "saves", name);
			if (ftp_get(&ftp, remote_path, &item.remote, &item.remote_size) == 0) {
				item.remote_time = save_data_time(item.remote, item.remote_size);
			}
		}
		if (local == NULL && item.remote == NULL) continue;
		if (local == NULL) item.status = SYNC_REMOTE_ONLY;
		else if (item.remote == NULL) item.status = SYNC_LOCAL_ONLY;
		else if (local_size == item.remote_size && !memcmp(local, item.remote, local_size)) item.status = SYNC_SAME;
		else if (item.local_time == item.remote_time) {
			/* the same save in the other byte order (an older Wii U save) */
			unsigned char *a = portable_save(local, local_size), *b = portable_save(item.remote, item.remote_size);
			item.status = a && b && local_size == item.remote_size && !memcmp(a, b, local_size)
				? SYNC_SAME : SYNC_LOCAL_NEWER;
			free(a);
			free(b);
		} else {
			item.status = item.local_time > item.remote_time ? SYNC_LOCAL_NEWER : SYNC_REMOTE_NEWER;
		}
		free(local);
		if (item.status != SYNC_SAME) ++sync_differ;
		sync_items[sync_item_count++] = item;
	}
	ftp_close(&ftp);
	ftp_net_exit();
	sync_step = SYNC_REVIEW;
	/* suggest the direction the differences point to */
	int remote = 0, local = 0;
	for (int i = 0; i < sync_item_count; ++i) {
		int s = sync_items[i].status;
		remote += s == SYNC_REMOTE_NEWER || s == SYNC_REMOTE_ONLY;
		local += s == SYNC_LOCAL_NEWER || s == SYNC_LOCAL_ONLY;
	}
	sync_cursor = remote && !local ? 0 : local && !remote ? 1 : 2;
	sync_message[0] = '\0';
}

/* Merges a file that both sides add to (globals, read lines) and writes it both ways. */
void sync_merge_file(FtpConn *ftp, const char *local_path, const char *folder, const char *name,
	int is_text, int *changed)
{
	char remote_path[260];
	sync_remote_path(remote_path, sizeof(remote_path), folder, name);
	size_t local_size = 0, remote_size = 0, merged_size = 0;
	unsigned char *local = read_local(local_path, &local_size), *remote = NULL;
	if (ftp_get(ftp, remote_path, &remote, &remote_size) != 0) remote = NULL;
	if (local == NULL && remote == NULL) return;
	unsigned char *merged;
	if (is_text) {
		merged = (unsigned char *)merge_globals_text(local ? (char *)local : "", remote ? (char *)remote : "");
		merged_size = merged ? strlen((char *)merged) : 0;
	} else {
		merged = merge_read_marks(local, local_size, remote, remote_size, &merged_size);
	}
	if (merged != NULL) {
		if (local == NULL || local_size != merged_size || memcmp(local, merged, merged_size)) {
			if (write_local(local_path, merged, merged_size) == 0) ++*changed;
		}
		if (remote == NULL || remote_size != merged_size || memcmp(remote, merged, merged_size)) {
			if (ftp_put(ftp, remote_path, merged, merged_size) == 0) ++*changed;
		}
	}
	free(local);
	free(remote);
	free(merged);
}

static void sync_apply(int work, const FtpConn *connected)
{
	FtpConn ftp = *connected;
	if (esync_engine() != NULL) {
		esync_engine()->apply(work, &ftp);
		return;
	}
	char folder[128];
	ftp_mkdir(&ftp, sync_folder);
	snprintf(folder, sizeof(folder), "%s/saves", sync_folder);
	ftp_mkdir(&ftp, folder);
	snprintf(folder, sizeof(folder), "%s/settings", sync_folder);
	ftp_mkdir(&ftp, folder);
	int pulled = 0, pushed = 0, failed = 0, merged = 0;
	for (int i = 0; i < sync_item_count; ++i) {
		SyncItem *item = &sync_items[i];
		if (item->status == SYNC_SAME) continue;
		int remote_wins = item->status == SYNC_REMOTE_NEWER || item->status == SYNC_REMOTE_ONLY;
		int pull = work == WORK_PULL ? item->remote != NULL
			: work == WORK_PUSH ? 0 : remote_wins;
		int push = work == WORK_PUSH ? item->status != SYNC_REMOTE_ONLY
			: work == WORK_PULL ? 0 : !remote_wins;
		char name[160], local_path[200], remote_path[260];
		slot_file_name(item->slot, name, sizeof(name));
		save_path(item->slot, local_path, sizeof(local_path));
		sync_remote_path(remote_path, sizeof(remote_path), "saves", name);
		if (pull) {
			unsigned char *data = portable_save(item->remote, item->remote_size);
			if (data != NULL && write_local(local_path, data, item->remote_size) == 0) {
				++pulled;
				if (item->slot == RESUME_SLOT) resume_thumb_transfer(&ftp, sync_folder, game_name, 1);
			} else ++failed;
			free(data);
		} else if (push) {
			size_t size = 0;
			unsigned char *local = read_local(local_path, &size);
			unsigned char *data = local ? portable_save(local, size) : NULL;
			if (data != NULL && ftp_put(&ftp, remote_path, data, size) == 0) {
				++pushed;
				if (item->slot == RESUME_SLOT) resume_thumb_transfer(&ftp, sync_folder, game_name, 0);
			} else ++failed;
			free(local);
			free(data);
		}
	}
	/* endings / unlocks and read lines: merged both ways (flush ours first) */
	read_save();
	char local_path[220], name[160];
	globals_path(local_path, sizeof(local_path));
	snprintf(name, sizeof(name), "%s.3vglobal", game_name);
	sync_merge_file(&ftp, local_path, "saves", name, 1, &merged);
	read_path(local_path, sizeof(local_path));
	snprintf(name, sizeof(name), "%s.3vread", game_name);
	sync_merge_file(&ftp, local_path, "settings", name, 0, &merged);
	ftp_close(&ftp);
	ftp_net_exit();
	globals_load();
	read_load();
	refresh_slots();
	sync_free_items();
	if (failed) {
		snprintf(sync_message, sizeof(sync_message), "%d save(s) downloaded, %d uploaded, %d failed: %s",
			pulled, pushed, failed, ftp.error[0] ? ftp.error : "could not write");
	} else if (pulled + pushed == 0) {
		snprintf(sync_message, sizeof(sync_message), "Saves were already the same%s.",
			merged ? "; endings and read lines merged" : "");
	} else {
		snprintf(sync_message, sizeof(sync_message), "Done: %d save(s) downloaded, %d uploaded%s.",
			pulled, pushed, merged ? "; endings and read lines merged" : "");
	}
	sync_step = SYNC_DONE;
}

/* Each frame: a finished connection attempt goes on to its work (or shows why it failed);
   a cancelled one is closed. */
void sync_connect_poll(void)
{
	SyncConnectJob *job = connect_job;
	if (job == NULL || !__atomic_load_n(&job->finished, __ATOMIC_ACQUIRE)) return;
	threadJoin(connect_thread, UINT64_MAX);
	threadFree(connect_thread);
	connect_thread = NULL;
	connect_job = NULL;
	if (job->cancelled) {
		if (job->ok) {
			ftp_close(&job->ftp);
			ftp_net_exit();
		}
	} else if (!job->ok) {
		snprintf(sync_message, sizeof(sync_message), "%s", job->message);
		sync_step = job->work == WORK_SCAN ? SYNC_ADDRESS : SYNC_DONE;
	} else if (job->work == WORK_SCAN) {
		sync_scan(&job->ftp);
	} else {
		sync_apply(job->work, &job->ftp);
	}
	free(job);
}

void sync_start(int work, const char *message)
{
#if defined(__PSP__)
	const char *back = vn_psp_back_button();
#elif defined(VN_SDL) && !defined(__WIIU__) && !defined(__ANDROID__)
	const char *back = "Esc";
#else
	const char *back = "B";
#endif
	sync_work = work;
	sync_wait = 2;   /* draw the "working" screen before starting */
	snprintf(sync_message, sizeof(sync_message), "%s\n\n%s cancels until the server answers.", message, back);
	sync_step = SYNC_WORKING;
}

static int sync_review_labels(const char **labels, char text[4][48])
{
	int pull = 0, push = 0;
	for (int i = 0; i < sync_item_count; ++i) {
		int s = sync_items[i].status;
		if (sync_items[i].slot == ESYNC_BRIDGE) {   /* goes one way only */
			pull += s == SYNC_REMOTE_NEWER;
			push += s == SYNC_LOCAL_NEWER;
			continue;
		}
		pull += s != SYNC_SAME && sync_items[i].remote != NULL;
		push += s != SYNC_SAME && s != SYNC_REMOTE_ONLY;
	}
	if (esync_import >= 0) {
		int slots = 0;
		for (int i = 0; i < sync_item_count; ++i) slots += sync_items[i].remote != NULL;
		snprintf(text[0], 48, "Import %d save(s)", slots);
		snprintf(text[1], 48, "Another folder to import from");
		labels[0] = text[0];
		labels[1] = text[1];
		return esync_import_count > 1 ? 2 : 1;
	}
	snprintf(text[0], 48, "Pull from server (%d)", pull);
	snprintf(text[1], 48, "Push to server (%d)", push);
	snprintf(text[2], 48, "Newest of each");
	snprintf(text[3], 48, "Auto sync while playing: %s", autosync_enabled ? "On" : "Off");
	for (int i = 0; i < 4; ++i) labels[i] = text[i];
	return 4;
}

static void sync_keypad_buttons(Button *buttons)
{
	const float gap = 6.0f, top = 64.0f, h = 32.0f;
	const float w = (BOTTOM_W - 28.0f - 3 * gap) / 4.0f;
	for (int i = 0; i < SYNC_KEYS; ++i) {
		int row = i / 4, col = i % 4;
		buttons[i] = (Button){14.0f + col * (w + gap), top + row * (h + gap), i == 14 ? 2 * w + gap : w, h, sync_keys[i]};
	}
}

static void sync_key(int key)
{
	size_t length = strlen(sync_address);
	if (key == 3) {
		if (length > 0) sync_address[length - 1] = '\0';
	} else if (key == 12) {
		close_panel();
	} else if (key == 14) {
		sync_save_config();
#ifdef __PSP__
		sync_start(WORK_SCAN, "Joining Wi-Fi and connecting to the server...");
#else
		sync_start(WORK_SCAN, "Connecting to the server...");
#endif
	} else if (length + 1 < sizeof(sync_address) && length < 21) {
		sync_address[length] = sync_keys[key][0];
		sync_address[length + 1] = '\0';
	}
}

void sync_input(u32 down, u32 repeat)
{
	touchPosition touch;
	if (sync_step == SYNC_WORKING) {
		int connecting = connect_job != NULL && !connect_job->cancelled;
		if (down & KEY_B) {   /* cancel: only while connecting (never halfway through writing saves) */
			if (connecting) {
				connect_job->cancelled = 1;
			} else if (sync_work == WORK_NONE) {
				return;   /* already connected and working */
			}
			sync_work = WORK_NONE;
			snprintf(sync_message, sizeof(sync_message), "Cancelled.");
			sync_step = SYNC_ADDRESS;
			return;
		}
		if (sync_wait > 0) --sync_wait;   /* draw the "working" screen first */
		if (sync_wait == 0 && sync_work != WORK_NONE && esync_import >= 0) {   /* Import saves: no network */
			int work = sync_work;
			sync_work = WORK_NONE;
			esync_engine()->apply(work, NULL);
			return;
		}
		if (sync_wait == 0 && sync_work != WORK_NONE && sync_connect_start(sync_work)) {
			sync_work = WORK_NONE;
		}
		return;
	}
	if (sync_step == SYNC_ADDRESS) {
		Button buttons[SYNC_KEYS];
		sync_keypad_buttons(buttons);
		if (down & KEY_B) {
			if (sync_address[0]) sync_key(3);
			else close_panel();
			return;
		}
		if (down & KEY_START) return;
		if (repeat & KEY_DRIGHT) sync_cursor = sync_cursor == 13 ? 14 : (sync_cursor + 1) % SYNC_KEYS;
		if (repeat & KEY_DLEFT) sync_cursor = sync_cursor == 0 ? 14 : sync_cursor - 1;
		if (repeat & KEY_DDOWN) sync_cursor = sync_cursor + 4 < SYNC_KEYS ? sync_cursor + 4 : sync_cursor % 4;
		if (repeat & KEY_DUP) sync_cursor = sync_cursor >= 4 ? sync_cursor - 4 : (sync_cursor + 12 < SYNC_KEYS ? sync_cursor + 12 : 14);
		if (down & KEY_Y) sync_key(3);
		if (down & KEY_A) sync_key(sync_cursor);
		if (down & KEY_TOUCH) {
			hidTouchRead(&touch);
			int hit = hit_button(buttons, SYNC_KEYS, &touch);
			if (hit >= 0) {
				sync_cursor = hit;
				sync_key(hit);
			}
		}
		return;
	}
	if (sync_step == SYNC_REVIEW) {
		const char *labels[4];
		char text[4][48];
		int count = sync_review_labels(labels, text);
		if (down & KEY_B) {
			sync_free_items();
			close_panel();
			return;
		}
		if (repeat & KEY_DDOWN) sync_cursor = (sync_cursor + 1) % (count + 1);
		if (repeat & KEY_DUP) sync_cursor = (sync_cursor + count) % (count + 1);
		int chosen = -1;
		if (down & KEY_A) chosen = sync_cursor;
		if (down & KEY_TOUCH) {
			hidTouchRead(&touch);
			Button buttons[LABEL_COUNT + 2];
			chosen = hit_button(buttons, touch_list_buttons(buttons, labels, count, "Cancel"), &touch);
		}
		if (esync_import >= 0) {   /* Import saves: import, the next folder, cancel */
			if (chosen == 0) {
				sync_start(WORK_PULL, "Importing...");
			} else if (chosen == 1 && count == 2) {
				sync_cursor = 0;
				kirikiri_import_open(esync_import + 1);
			} else if (chosen == count) {
				sync_free_items();
				close_panel();
			}
			return;
		}
		if (chosen == 0) sync_start(WORK_PULL, "Downloading from the server...");
		else if (chosen == 1) sync_start(WORK_PUSH, "Uploading to the server...");
		else if (chosen == 2) sync_start(WORK_NEWEST, "Syncing...");
		else if (chosen == 3) {   /* Auto sync on / off; stays on this screen */
			autosync_enabled = !autosync_enabled;
			sync_save_config();
		} else if (chosen == 4) {
			sync_free_items();
			close_panel();
		}
		return;
	}
	if (esync_then_play && !strstr(sync_message, "failed") && !strstr(sync_message, "Not carried")) {
		close_panel();   /* synced before Play: on to the game (a problem waits to be read) */
		return;
	}
	if (down & (KEY_A | KEY_B | KEY_TOUCH)) close_panel();   /* SYNC_DONE */
}

static const char *sync_status_text(int status)
{
	if (esync_import >= 0) {   /* Import saves: what importing does to each slot here */
		switch (status) {
		case SYNC_LOCAL_NEWER: return "replaces a newer one";
		case SYNC_REMOTE_NEWER: return "replaces an older one";
		case SYNC_REMOTE_ONLY: return "new";
		default: return "same";
		}
	}
	switch (status) {
	case SYNC_LOCAL_NEWER: return "newer here";
	case SYNC_REMOTE_NEWER: return "newer on server";
	case SYNC_LOCAL_ONLY: return "only here";
	case SYNC_REMOTE_ONLY: return "only on server";
	default: return "same";
	}
}

static void format_time(long long when, char *out, size_t size)
{
	time_t t = (time_t)when;
	struct tm *parts = when ? localtime(&t) : NULL;
	if (parts == NULL) snprintf(out, size, "-");
	else strftime(out, size, "%Y-%m-%d %H:%M", parts);
}

/* A row's first cell: the slot (KiriKiri: the game's own slot number; the bridge row). */
static void sync_slot_cell(const SyncItem *item, char *out, size_t size)
{
	if (item->slot == ESYNC_BRIDGE) snprintf(out, size, "3DVN");
	else if (esync_engine() != NULL) snprintf(out, size, "%d", item->slot);
	else if (item->slot == RESUME_SLOT) snprintf(out, size, "Res.");
	else snprintf(out, size, "%d", item->slot + 1);
}

/* Sync Saves on one picture (TV, the PC's window, PSP), laid out with Clay: the step's text at
   the left, its controls at the right (the address keypad, or Pull / Push / Newest / Auto sync /
   Cancel beside the table of slots). The D-pad and A work as before (sync_cursor); the mouse
   moves the cursor and clicks (the targets, hot_add). */
#define SYNC_WARN C2D_Color32(255, 170, 140, 255)
static void draw_sync_clay(void)
{
	const float W = TOP_W, H = TOP_H;
	const Clay_Color fg = CC(LIB_TEXT), dim = CC(LIB_DIM), accent = CC(LIB_ACCENT), on_accent = CC(LIB_ON_ACCENT), card = CC(LIB_CARD);
	rect(0, 0, W, H, LIB_BG, Z_SPRITE + 0.05f);
	clay_setup(W, H);
	if (!clay_ready) return;
	static char address[96], subtitle[160], help[400], cells[8][4][32];
	const char *labels[5];
	char text[4][48];
	int count = sync_step == SYNC_REVIEW ? sync_review_labels(labels, text) : 0;
	if (sync_step == SYNC_REVIEW) labels[count] = "Cancel";
	snprintf(address, sizeof(address), "%s_", sync_address);
	int rows = 0;
	if (sync_step == SYNC_REVIEW) {
		snprintf(subtitle, sizeof(subtitle), "%.60s \xc2\xb7 %d slot(s) differ%s%.60s", esync_import >= 0 ? esync_source : sync_address,
			sync_differ, esync_note[0] ? ". 3DVN: " : "", esync_note);
		snprintf(help, sizeof(help), "%s", esync_import >= 0 ? "Import: these saves replace the same slots here (kept as .bak); "
			"endings and read marks are merged."
			: esync_engine() != NULL ? esync_engine()->review_help
			: "Pull: the server's saves replace yours. Push: yours replace the server's. Endings and read lines "
			"are merged either way. Replaced files are kept as .bak.");
		for (int i = 0; i < sync_item_count && rows < 8; ++i, ++rows) {
			sync_slot_cell(&sync_items[i], cells[rows][0], sizeof(cells[rows][0]));
			format_time(sync_items[i].local_time, cells[rows][1], sizeof(cells[rows][1]));
			format_time(sync_items[i].remote_time, cells[rows][2], sizeof(cells[rows][2]));
			snprintf(cells[rows][3], sizeof(cells[rows][3]), "%s", sync_status_text(sync_items[i].status));
		}
	}
	Clay_BeginLayout();
	CLAY({.layout = {.sizing = {CLAY_SIZING_FIXED(W), CLAY_SIZING_FIXED(H)}, .padding = CLAY_PADDING_ALL(LIB_PAD), .childGap = 14}}) {
		CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)}, .childGap = 6, .layoutDirection = CLAY_TOP_TO_BOTTOM}}) {
			ui_heading("Sync saves", 18);
			if (sync_step == SYNC_ADDRESS) {
				ui_text("Server address", 11, LIB_DIM);
				CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(28)}, .padding = {10, 10, 0, 0},
					.childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}, .backgroundColor = card, .cornerRadius = CLAY_CORNER_RADIUS(9)}) {
					ui_text_line(address, 15, LIB_TEXT);
				}
				ui_text("The game-sync FTP server on your network (sync-server/README.md). The port is 2121 unless you changed it.", 11, LIB_DIM);
				if (sync_message[0]) ui_text(sync_message, 11, SYNC_WARN);
				CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)}}}) {}
				ui_text("D-pad + A   Y delete   B back", 10, LIB_DIM);
			} else if (sync_step == SYNC_REVIEW) {
				ui_text(subtitle, 10, LIB_DIM);
				CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .padding = CLAY_PADDING_ALL(6), .layoutDirection = CLAY_TOP_TO_BOTTOM},
					.backgroundColor = card, .cornerRadius = CLAY_CORNER_RADIUS(10)}) {
					static const char *heads[4] = {"Slot", "Here", "Server", ""};
					for (int r = -1; r < rows; ++r) {
						CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(13)}, .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
							static const float widths[3] = {30, 62, 62};
							for (int c = 0; c < 4; ++c) {
								const char *cell = r < 0 ? (c == 2 && esync_import >= 0 ? "Import" : heads[c]) : cells[r][c];
								Clay_Color color = r < 0 ? accent : sync_items[r].status == SYNC_SAME ? dim : fg;
								CLAY({.layout = {.sizing = {c < 3 ? CLAY_SIZING_FIXED(widths[c]) : CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}}}) {
									CLAY_TEXT(clay_str(cell), CLAY_TEXT_CONFIG({.textColor = color, .fontSize = 9, .wrapMode = CLAY_TEXT_WRAP_NONE}));
								}
							}
						}
					}
					if (rows == 0) ui_text("No saves here or on the server yet.", 11, LIB_TEXT);
				}
				ui_text(help, 9, LIB_DIM);
			} else {
				ui_text(sync_message, 13, LIB_TEXT);
				CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)}}}) {}
				ui_text(sync_step == SYNC_DONE ? "A / B close" : "B cancel (while connecting)", 10, LIB_DIM);
			}
		}
		if (sync_step == SYNC_ADDRESS) {   /* the keypad: rows of four, Connect two wide */
			CLAY({.layout = {.sizing = {CLAY_SIZING_FIXED(170), CLAY_SIZING_FIT(0)}, .childGap = 5, .layoutDirection = CLAY_TOP_TO_BOTTOM,
				.padding = {0, 0, 30, 0}}}) {
				for (int row = 0; row * 4 < SYNC_KEYS; ++row) {
					CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(30)}, .childGap = 5}}) {
						for (int k = row * 4; k < SYNC_KEYS && k < row * 4 + 4; ++k) {
							int on = k == sync_cursor;
							CLAY({.id = CLAY_IDI("skey", k), .layout = {.sizing = {k == 14 ? CLAY_SIZING_GROW(0) : CLAY_SIZING_FIXED(38.75f), CLAY_SIZING_GROW(0)},
								.childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER}},
								.backgroundColor = on ? accent : card, .cornerRadius = CLAY_CORNER_RADIUS(9)}) {
								CLAY_TEXT(clay_str(sync_keys[k]), CLAY_TEXT_CONFIG({.textColor = on ? on_accent : fg, .fontSize = k == 3 || k >= 12 ? 11 : 14,
									.wrapMode = CLAY_TEXT_WRAP_NONE}));
							}
						}
					}
				}
			}
		} else if (sync_step == SYNC_REVIEW) {
			CLAY({.layout = {.sizing = {CLAY_SIZING_FIXED(150), CLAY_SIZING_FIT(0)}, .childGap = 5, .layoutDirection = CLAY_TOP_TO_BOTTOM,
				.padding = {0, 0, 30, 0}}}) {
				for (int k = 0; k <= count; ++k) {
					int on = k == sync_cursor;
					ui_button((UiButton){.id = CLAY_IDI("schoice", k), .label = labels[k], .height = 26, .pad_x = 10, .left = 1,
						.fill = on ? LIB_ACCENT : LIB_CARD, .ink = on ? LIB_ON_ACCENT : LIB_TEXT, .font = 11, .wrap = CLAY_TEXT_WRAP_NONE});
				}
			}
		}
	}
	Clay_RenderCommandArray commands = Clay_EndLayout();
	clay_draw(commands, Z_OVERLAY, Z_OVERLAY_TEXT);
	int targets = sync_step == SYNC_ADDRESS ? SYNC_KEYS : sync_step == SYNC_REVIEW ? count + 1 : 0;
	for (int k = 0; k < targets; ++k) {
		Clay_ElementData data = Clay_GetElementData(sync_step == SYNC_ADDRESS ? CLAY_IDI("skey", k) : CLAY_IDI("schoice", k));
		if (data.found) hot_add(data.boundingBox.x, data.boundingBox.y, data.boundingBox.width, data.boundingBox.height, &sync_cursor, k);
	}
}

void draw_sync_top(void)
{
	if (ui_one_picture()) {   /* one picture: the Clay layout, keypad and all */
		draw_sync_clay();
		return;
	}
	const u32 dim = C2D_Color32(150, 170, 165, 255);
	draw_backdrop(IMG_MENU_BG, 235);
	float x = SCENE_X + 24.0f;
	draw_line("Sync saves", x, 8, 0.6f, theme_accent(), Z_OVERLAY_TEXT, 0.0f);
	if (sync_step == SYNC_ADDRESS) {
		char line[96];
		snprintf(line, sizeof(line), "Server: %s_", sync_address);
		draw_line(line, x, 44, 0.55f, theme_text(), Z_OVERLAY_TEXT, 352.0f);
		draw_wrapped("The game-sync FTP server on your network (see sync-server/README.md). "
			"Type its address on the touch screen; the port is 2121 unless you changed it.",
			x, 76, 352.0f, 0.42f, dim, Z_OVERLAY_TEXT);
		if (sync_message[0]) draw_wrapped(sync_message, x, 150, 352.0f, 0.44f, C2D_Color32(255, 170, 140, 255), Z_OVERLAY_TEXT);
		draw_line(HINT("D-pad + A or touch   Y delete   B back"), x, 222, 0.4f, dim, Z_OVERLAY_TEXT, 0.0f);
		return;
	}
#ifdef VN_NO_TOUCH
	if (sync_step == SYNC_REVIEW) {   /* no lower screen: the table and the choices together */
		char line[128];
		snprintf(line, sizeof(line), "%.60s - %d slot(s) differ%s%.60s", esync_import >= 0 ? esync_source : sync_address,
			sync_differ, esync_note[0] ? ". 3DVN: " : "", esync_note);
		draw_line(line, x, 30, 0.42f, dim, Z_OVERLAY_TEXT, 352.0f);
		const float columns[4] = {0.0f, 40.0f, 130.0f, 220.0f};
		const char *heads[3] = {"Slot", "Here", esync_import >= 0 ? "Import" : "Server"};
		for (int c = 0; c < 3; ++c) draw_line(heads[c], x + columns[c], 46, 0.42f, theme_accent(), Z_OVERLAY_TEXT, 0.0f);
		enum { ROWS = 5 };
		int order[64], shown = 0;   /* slots that differ first */
		for (int pass = 0; pass < 2; ++pass) {
			for (int i = 0; i < sync_item_count && shown < 64; ++i) {
				if ((sync_items[i].status != SYNC_SAME) == (pass == 0)) order[shown++] = i;
			}
		}
		for (int row = 0; row < shown && row < ROWS; ++row) {
			const SyncItem *item = &sync_items[order[row]];
			char cells[4][32];
			sync_slot_cell(item, cells[0], sizeof(cells[0]));
			format_time(item->local_time, cells[1], sizeof(cells[1]));
			format_time(item->remote_time, cells[2], sizeof(cells[2]));
			snprintf(cells[3], sizeof(cells[3]), "%s", sync_status_text(item->status));
			u32 color = item->status == SYNC_SAME ? dim : theme_text();
			for (int c = 0; c < 4; ++c) draw_line(cells[c], x + columns[c], 61 + row * 14, 0.42f, color, Z_OVERLAY_TEXT, 0.0f);
		}
		if (shown > ROWS) {
			char more[32];
			snprintf(more, sizeof(more), "+%d more", shown - ROWS);
			draw_line(more, x, 61 + ROWS * 14, 0.38f, dim, Z_OVERLAY_TEXT, 0.0f);
		}
		if (sync_item_count == 0) draw_line("No saves here or on the server yet.", x, 64, 0.45f, theme_text(), Z_OVERLAY_TEXT, 0.0f);
		const char *labels[4];
		char text[4][48];
		int count = sync_review_labels(labels, text);
		for (int i = 0; i <= count; ++i) {
			float y = 142.0f + (float)i * 15.5f;
			int selected = i == sync_cursor;
			if (selected) rect(x - 6, y - 1, 300, 15, theme_accent(), Z_OVERLAY);
			draw_line(i < count ? labels[i] : "Cancel", x, y, 0.44f, selected ? theme_dark_text() : theme_text(),
				Z_OVERLAY_TEXT, 290.0f);
		}
		draw_line(HINT("D-pad choose   A confirm   B back"), x, 224, 0.4f, dim, Z_OVERLAY_TEXT, 0.0f);
		return;
	}
#endif
	if (sync_step == SYNC_REVIEW) {
		char line[128];
		snprintf(line, sizeof(line), "%.60s - %d slot(s) differ%s%.60s", esync_import >= 0 ? esync_source : sync_address,
			sync_differ, esync_note[0] ? ". 3DVN: " : "", esync_note);
		draw_line(line, x, 32, 0.42f, dim, Z_OVERLAY_TEXT, 352.0f);
		const float columns[4] = {0.0f, 40.0f, 130.0f, 220.0f};
		const char *heads[4] = {"Slot", "Here", esync_import >= 0 ? "Import" : "Server", ""};
		for (int c = 0; c < 3; ++c) draw_line(heads[c], x + columns[c], 50, 0.42f, theme_accent(), Z_OVERLAY_TEXT, 0.0f);
		int row = 0;
		for (int i = 0; i < sync_item_count && row < 9; ++i, ++row) {
			char cells[4][32];
			sync_slot_cell(&sync_items[i], cells[0], sizeof(cells[0]));
			format_time(sync_items[i].local_time, cells[1], sizeof(cells[1]));
			format_time(sync_items[i].remote_time, cells[2], sizeof(cells[2]));
			snprintf(cells[3], sizeof(cells[3]), "%s", sync_status_text(sync_items[i].status));
			u32 color = sync_items[i].status == SYNC_SAME ? dim : theme_text();
			for (int c = 0; c < 4; ++c) draw_line(cells[c], x + columns[c], 66 + row * 15, 0.42f, color, Z_OVERLAY_TEXT, 0.0f);
		}
		if (sync_item_count == 0) draw_line("No saves here or on the server yet.", x, 70, 0.45f, theme_text(), Z_OVERLAY_TEXT, 0.0f);
		char help[400];
		snprintf(help, sizeof(help), "%s%s%s", esync_import >= 0 ? "Import: these saves replace the same slots here (kept as .bak); "
			"endings and read marks are merged. The folder they come from is not changed."
			: esync_engine() != NULL ? esync_engine()->review_help
			: "Pull: the server's saves replace yours. Push: yours replace the server's. Endings and "
			"read lines are merged either way. Replaced files are kept as .bak.",
			esync_note[0] ? " No 3DVN row: " : "", esync_note);
		draw_wrapped(help, x, 204, 352.0f, 0.36f, dim, Z_OVERLAY_TEXT);
		return;
	}
	draw_wrapped(sync_message, x, 60, 352.0f, 0.5f, theme_text(), Z_OVERLAY_TEXT);
	if (sync_step == SYNC_DONE) draw_line(HINT("A / B close"), x, 222, 0.4f, dim, Z_OVERLAY_TEXT, 0.0f);
}

void draw_sync_bottom(void)
{
	const u32 dim = C2D_Color32(150, 170, 165, 255);
	if (sync_step == SYNC_ADDRESS) {
#ifdef __PSP__
		/* the top screen's text is under this panel on a PSP: the error goes in the header */
		if (sync_message[0]) {
			draw_wrapped(sync_message, 14, 2, BOTTOM_W - 28, 0.36f, C2D_Color32(255, 170, 140, 255), Z_TEXT);
		} else {
			draw_line(HINT("Server address   (D-pad + A, \xE2\x96\xA1 delete)"), 14, 6, 0.5f, theme_accent(), Z_TEXT, BOTTOM_W - 28);
		}
#else
		draw_line("Server address", 14, 6, 0.55f, theme_accent(), Z_TEXT, 0.0f);
#endif
		rect(14, 30, BOTTOM_W - 28, 26, theme_item(), Z_BOX);
		char shown[80];
		snprintf(shown, sizeof(shown), "%s_", sync_address);
		draw_line(shown, 22, 34, 0.55f, theme_text(), Z_TEXT, BOTTOM_W - 44);
		Button buttons[SYNC_KEYS];
		sync_keypad_buttons(buttons);
		for (int i = 0; i < SYNC_KEYS; ++i) draw_button_box(&buttons[i], i == sync_cursor);
		return;
	}
	if (sync_step == SYNC_REVIEW) {
		const char *labels[4];
		char text[4][48];
		int count = sync_review_labels(labels, text);
		draw_touch_list("Sync saves", labels, count, sync_cursor, "Cancel");
		return;
	}
	draw_line("Sync saves", 14, 6, 0.55f, theme_accent(), Z_TEXT, 0.0f);
	draw_wrapped(sync_message, 14, 40, BOTTOM_W - 28, 0.45f, sync_step == SYNC_DONE ? theme_text() : dim, Z_TEXT);
	if (sync_step == SYNC_DONE) draw_line(HINT("Tap or press A to close"), 14, 216, 0.42f, dim, Z_TEXT, 0.0f);
}

/* ---- Auto sync: in the background while playing ----
   With a server set up and "Auto sync" on (settings/sync.cfg "auto 1"), the game's saves
   are synced newest-of-each when the player saves (only then: no other network traffic), on
   a worker thread; endings / read lines go along with it.
   The worker does only network work and works out what changes; the main thread then writes
   the downloaded saves (only into slots not saved over in the meantime) and merges the
   endings / read lines with what the game holds right now (autosync_poll). */
typedef struct {
	char game[128];
	char address[64], user[48], password[64], folder[64];
	struct { int slot; long long expected; unsigned char *data; size_t size; } pulls[SAVE_SLOTS];
	int pull_count, pushed;
	int resume_written;          /* the resume was just written here: upload it */
	int resume_ended;            /* the story ended here: retire the server's resume */
	char *globals;               /* merged endings / unlocks, or NULL */
	unsigned char *reads;        /* merged read lines, or NULL */
	size_t reads_size;
	char error[160];
} AutoSyncJob;

static AutoSyncJob *autosync_job;
static Thread autosync_thread;
static volatile int autosync_running, autosync_finished, autosync_again;

static void autosync_worker(void *arg)
{
	AutoSyncJob *job = arg;
	char host[64];
	int port = 2121;
	snprintf(host, sizeof(host), "%s", job->address);
	char *colon = strchr(host, ':');
	if (colon != NULL) {
		*colon = '\0';
		port = atoi(colon + 1);
	}
	FtpConn ftp;
	if (ftp_net_init() != 0) {
		snprintf(job->error, sizeof(job->error), "no network");
		__atomic_store_n(&autosync_finished, 1, __ATOMIC_RELEASE);
		return;
	}
	if (ftp_connect(&ftp, host, port, job->user, job->password) != 0) {
		snprintf(job->error, sizeof(job->error), "%s", ftp.error);
		ftp_net_exit();
		__atomic_store_n(&autosync_finished, 1, __ATOMIC_RELEASE);
		return;
	}
	char path[300];
	ftp_mkdir(&ftp, job->folder);
	snprintf(path, sizeof(path), "%s/saves", job->folder);
	ftp_mkdir(&ftp, path);
	snprintf(path, sizeof(path), "%s/settings", job->folder);
	ftp_mkdir(&ftp, path);
	static char listing[16384];
	snprintf(path, sizeof(path), "%s/saves", job->folder);
	if (ftp_list(&ftp, path, listing, sizeof(listing)) < 0) listing[0] = '\0';
	for (int slot = RESUME_SLOT; slot < SAVE_SLOTS; ++slot) {
		char name[160], local_path[300], wanted[170];
		if (slot == RESUME_SLOT) snprintf(name, sizeof(name), "%s_resume" SAVE_EXT, job->game);
		else snprintf(name, sizeof(name), "%s_%d" SAVE_EXT, job->game, slot + 1);
		snprintf(local_path, sizeof(local_path), SAVES_DIR "/%s", name);
		snprintf(wanted, sizeof(wanted), "%s\n", name);
		size_t local_size = 0, remote_size = 0;
		unsigned char *local = read_local(local_path, &local_size), *remote = NULL;
		snprintf(path, sizeof(path), "%s/saves/%s", job->folder, name);
		if (in_listing(listing, wanted) && ftp_get(&ftp, path, &remote, &remote_size) != 0) remote = NULL;
		long long here = save_data_time(local, local_size), there = save_data_time(remote, remote_size);
		if (slot == RESUME_SLOT && job->resume_ended && local == NULL) {
			if (remote != NULL) {
				ftp_retire(&ftp, path);   /* kept as .bak on the server */
				char thumb[320];
				snprintf(thumb, sizeof(thumb), "%s_resume.jpg\n", job->game);
				if (in_listing(listing, thumb)) {
					snprintf(thumb, sizeof(thumb), "%s/saves/%s_resume.jpg", job->folder, job->game);
					ftp_retire(&ftp, thumb);
				}
			}
			free(remote);
			continue;
		}
		if (slot == RESUME_SLOT) {
			/* uploaded when just written here (where the player really was last, whatever the
			   clocks say) or newer; never downloaded by itself: Continue asks */
			if (local != NULL && here > 0 && (remote == NULL || job->resume_written || here > there)
				&& !(remote != NULL && remote_size == local_size && !memcmp(remote, local, local_size))) {
				unsigned char *data = portable_save(local, local_size);
				if (data != NULL && ftp_put(&ftp, path, data, local_size) == 0) {
					job->pushed++;
					resume_thumb_transfer(&ftp, job->folder, job->game, 0);
				}
				free(data);
			}
			free(local);
			free(remote);
			continue;
		}
		if (local != NULL && here > 0 && (remote == NULL || here > there)) {
			unsigned char *data = portable_save(local, local_size);
			if (data != NULL && ftp_put(&ftp, path, data, local_size) == 0) job->pushed++;
			free(data);
		} else if (remote != NULL && there > 0 && (local == NULL || there > here)) {
			unsigned char *data = portable_save(remote, remote_size);
			if (data != NULL) {
				int n = job->pull_count++;
				job->pulls[n].slot = slot;
				job->pulls[n].expected = here;   /* only if the slot is still as it was */
				job->pulls[n].data = data;
				job->pulls[n].size = remote_size;
			}
		}
		free(local);
		free(remote);
	}
	/* endings / unlocks and read lines: merged; uploaded here, applied by the main thread */
	for (int kind = 0; kind < 2; ++kind) {
		char name[160], local_path[300];
		snprintf(name, sizeof(name), kind == 0 ? "%s.3vglobal" : "%s.3vread", job->game);
		snprintf(local_path, sizeof(local_path), kind == 0 ? SAVES_DIR "/%s" : SETTINGS_DIR "/%s", name);
		snprintf(path, sizeof(path), "%s/%s/%s", job->folder, kind == 0 ? "saves" : "settings", name);
		size_t local_size = 0, remote_size = 0, merged_size = 0;
		unsigned char *local = read_local(local_path, &local_size), *remote = NULL;
		if (ftp_get(&ftp, path, &remote, &remote_size) != 0) remote = NULL;
		if (local != NULL || remote != NULL) {
			unsigned char *merged = kind == 0
				? (unsigned char *)merge_globals_text(local ? (char *)local : "", remote ? (char *)remote : "")
				: merge_read_marks(local, local_size, remote, remote_size, &merged_size);
			if (merged != NULL && kind == 0) merged_size = strlen((char *)merged);
			if (merged != NULL && (remote == NULL || remote_size != merged_size || memcmp(remote, merged, merged_size))) {
				ftp_put(&ftp, path, merged, merged_size);
			}
			if (kind == 0) job->globals = (char *)merged;
			else {
				job->reads = merged;
				job->reads_size = merged_size;
			}
		}
		free(local);
		free(remote);
	}
	ftp_close(&ftp);
	ftp_net_exit();
	__atomic_store_n(&autosync_finished, 1, __ATOMIC_RELEASE);
}

/* ---- Continue: the resume here, or a newer one from the server ----
   With auto sync on, Continue first fetches the server's resume (one request, in the
   background). If it differs from the one here, the player picks which to continue from:
   the times are shown rather than the newest taken, as console clocks are often off. */
typedef struct {
	char game[128], address[64], user[48], password[64], folder[64];
	unsigned char *remote, *thumb;   /* the server's resume, and its picture (or NULL) */
	size_t remote_size, thumb_size;
} ResumeCheck;

static ResumeCheck *resume_check;
static Thread resume_thread;
static volatile int resume_check_done;
static unsigned char *continue_remote;   /* the server's resume, while the player chooses */
static size_t continue_remote_size;
static unsigned char *continue_thumb;    /* and its picture for the library (or NULL) */
static size_t continue_thumb_size;
static int continue_from_list;   /* opened from the game list: nothing anywhere = the title menu */

/* A save's time for the question: "today 21:03", "yesterday 08:15", "3 Dec 21:03". */
static void format_when(long long when, char *out, size_t size)
{
	time_t t = (time_t)when, now = time(NULL);
	struct tm then_parts, now_parts;
	struct tm *p = localtime(&t);
	if (p == NULL) { snprintf(out, size, "-"); return; }
	then_parts = *p;
	p = localtime(&now);
	if (p == NULL) { strftime(out, size, "%d %b %H:%M", &then_parts); return; }
	now_parts = *p;
	long days = (long)(now_parts.tm_year - then_parts.tm_year) * 366 + (now_parts.tm_yday - then_parts.tm_yday);
	if (days == 0) strftime(out, size, "today %H:%M", &then_parts);
	else if (days == 1) strftime(out, size, "yesterday %H:%M", &then_parts);
	else strftime(out, size, "%e %b %H:%M", &then_parts);
	if (out[0] == ' ') memmove(out, out + 1, strlen(out));
}

static void resume_check_worker(void *arg)
{
	ResumeCheck *job = arg;
	char host[64], path[300];
	int port = 2121;
	snprintf(host, sizeof(host), "%s", job->address);
	char *colon = strchr(host, ':');
	if (colon != NULL) {
		*colon = '\0';
		port = atoi(colon + 1);
	}
	FtpConn ftp;
	if (ftp_net_init() == 0) {
		if (ftp_connect(&ftp, host, port, job->user, job->password) == 0) {
			snprintf(path, sizeof(path), "%s/saves/%s_resume" SAVE_EXT, job->folder, job->game);
			if (ftp_get(&ftp, path, &job->remote, &job->remote_size) != 0) job->remote = NULL;
			snprintf(path, sizeof(path), "%s/saves/%s_resume.jpg", job->folder, job->game);
			if (job->remote != NULL && ftp_get(&ftp, path, &job->thumb, &job->thumb_size) != 0) job->thumb = NULL;
			ftp_close(&ftp);
		}
		ftp_net_exit();
	}
	__atomic_store_n(&resume_check_done, 1, __ATOMIC_RELEASE);
}

void continue_local(void)
{
	free(continue_remote);
	continue_remote = NULL;
	free(continue_thumb);
	continue_thumb = NULL;
	notice[0] = '\0';
	if (resume_exists() && load_slot(RESUME_SLOT)) {
		mode = MODE_PLAY;
		return;
	}
	if (notice[0] == '\0')   /* load_slot says why when it can */
		snprintf(notice, sizeof(notice), resume_exists() ? "Could not continue" : "Nothing to continue yet");
	build_title_items();
}

void continue_server(void)
{
	char path[200];
	save_path(RESUME_SLOT, path, sizeof(path));
	unsigned char *data = continue_remote ? portable_save(continue_remote, continue_remote_size) : NULL;
	if (data == NULL || write_local(path, data, continue_remote_size) != 0) {
		snprintf(notice, sizeof(notice), "Could not use the server's resume");
	} else {   /* its picture with it (resume_thumb_transfer): or none rather than this one's */
		char thumb[200], old[200];
		snprintf(thumb, sizeof(thumb), SAVES_DIR "/%s_resume.jpg", game_name);
		if (continue_thumb == NULL || write_local(thumb, continue_thumb, continue_thumb_size) != 0) remove(thumb);
		snprintf(old, sizeof(old), SAVES_DIR "/%s_resume.bmp", game_name);
		remove(old);
	}
	free(data);
	continue_local();
}

/* "Continue here (today 21:32)" ("Continue (...)" with no server to tell it from). */
static void here_label(const char *word)
{
	char path[200], when[32];
	save_path(RESUME_SLOT, path, sizeof(path));
	size_t size = 0;
	unsigned char *local = read_local(path, &size);
	format_when(save_data_time(local, size), when, sizeof(when));
	free(local);
	snprintf(continue_here_label, sizeof(continue_here_label), "%s (%s)", word, when);
}

/* Opened from the game list: a short choice rather than straight in, Continue first (A, A
   goes on reading), the server's resume when it differs, and Load for a save of one's own. */
void continue_start_from_list(void)
{
	if (!sync_server_set() || resume_check != NULL) {
		if (!resume_exists()) return;   /* the title menu, as opened */
		here_label("Continue");
		title_count = 0;
		title_items[title_count++] = TITLE_HERE;
		title_items[title_count++] = TITLE_START;   /* or from the beginning (touch has no B) */
		title_items[title_count++] = TITLE_LOAD;
		title_cursor = 0;
		return;
	}
	continue_from_list = 1;
	continue_start();
}

void continue_start(void)
{
	if (!sync_server_set() || resume_check != NULL) {
		if (continue_from_list && !resume_exists()) {
			continue_from_list = 0;
			return;   /* the title menu, as opened */
		}
		continue_from_list = 0;
		continue_local();
		return;
	}
	ResumeCheck *job = calloc(1, sizeof(*job));
	if (job == NULL) {
		continue_local();
		return;
	}
	snprintf(job->game, sizeof(job->game), "%s", game_name);
	snprintf(job->address, sizeof(job->address), "%s", sync_address);
	snprintf(job->user, sizeof(job->user), "%s", sync_user);
	snprintf(job->password, sizeof(job->password), "%s", sync_password);
	snprintf(job->folder, sizeof(job->folder), "%s", sync_folder);
	resume_check_done = 0;
#ifdef __3DS__
	resume_thread = threadCreate(resume_check_worker, job, 32 * 1024, 0x31, -2, false);
#else
	resume_thread = threadCreate(resume_check_worker, job, 32 * 1024, 0, 0, false);
#endif
	if (resume_thread == NULL) {
		free(job);
		continue_local();
		return;
	}
	resume_check = job;
	title_count = 1;
	title_items[0] = TITLE_WAIT;
	title_cursor = 0;
	if (resume_exists()) {   /* no need to wait for the server (it may be off: 8 s) */
		here_label("Continue here");
		title_items[title_count++] = TITLE_HERE;
	}
	if (continue_from_list) title_items[title_count++] = TITLE_START;
	if (continue_from_list) title_items[title_count++] = TITLE_LOAD;
}

/* Each frame: when the server's answer is in, continue or ask. */
void continue_poll(void)
{
	if (resume_check == NULL || !__atomic_load_n(&resume_check_done, __ATOMIC_ACQUIRE)) return;
	threadJoin(resume_thread, UINT64_MAX);
	threadFree(resume_thread);
	resume_thread = NULL;
	ResumeCheck *job = resume_check;
	resume_check = NULL;
	int from_list = continue_from_list;
	continue_from_list = 0;
	int waiting_here = mode == MODE_TITLE && title_items[0] == TITLE_WAIT;
	if (!waiting_here) {   /* the player went back meanwhile */
		free(job->remote);
		free(job->thumb);
		free(job);
		return;
	}
	char path[200];
	save_path(RESUME_SLOT, path, sizeof(path));
	size_t local_size = 0;
	unsigned char *local = read_local(path, &local_size);
	long long here = save_data_time(local, local_size);
	long long there = save_data_time(job->remote, job->remote_size);
	continue_thumb = job->thumb;   /* kept only while the server's resume may be taken */
	continue_thumb_size = job->thumb_size;
	char when[32];
	int same = job->remote != NULL && there != 0 && local != NULL && here != 0
		&& (here == there || (local_size == job->remote_size && !memcmp(local, job->remote, local_size)));
	if (from_list && (job->remote == NULL || there == 0 || same)) {   /* nothing new there */
		free(job->remote);
		job->remote = NULL;
		if (local == NULL || here == 0) {
			build_title_items();   /* nothing anywhere: the title menu */
		} else {
			here_label("Continue");
			if (same) {   /* "Continue (as on the server, today 21:32)" */
				format_when(here, when, sizeof(when));
				snprintf(continue_here_label, sizeof(continue_here_label), "Continue (as on the server, %s)", when);
			}
			title_count = 0;
			title_items[title_count++] = TITLE_HERE;
			title_items[title_count++] = TITLE_START;   /* or from the beginning (touch has no B) */
			title_items[title_count++] = TITLE_LOAD;
			title_cursor = 0;
		}
	} else if (job->remote == NULL || there == 0) {     /* none there (or no server) */
		free(job->remote);
		continue_local();
	} else if (local == NULL || here == 0) {            /* only there: continue from it, or start */
		format_when(there, when, sizeof(when));
		snprintf(continue_server_label, sizeof(continue_server_label), "Continue from the server (%s)", when);
		continue_remote = job->remote;
		continue_remote_size = job->remote_size;
		title_count = 0;
		title_items[title_count++] = TITLE_SERVER;
		title_items[title_count++] = TITLE_START;
		if (from_list) title_items[title_count++] = TITLE_LOAD;
		title_cursor = 0;
	} else if (here == there || (local_size == job->remote_size && !memcmp(local, job->remote, local_size))) {
		free(job->remote);
		continue_local();
	} else {                                            /* both, different: ask */
		format_when(here, when, sizeof(when));
		snprintf(continue_here_label, sizeof(continue_here_label), "Continue here (%s)", when);
		format_when(there, when, sizeof(when));
		snprintf(continue_server_label, sizeof(continue_server_label), "Continue from the server (%s)", when);
		continue_remote = job->remote;
		continue_remote_size = job->remote_size;
		title_count = 0;
		title_items[title_count++] = there > here ? TITLE_SERVER : TITLE_HERE;
		title_items[title_count++] = there > here ? TITLE_HERE : TITLE_SERVER;
		if (from_list) title_items[title_count++] = TITLE_START;
		if (from_list) title_items[title_count++] = TITLE_LOAD;
		title_cursor = 0;
	}
	free(local);
	free(job);
}

/* Starts a background sync of the current game (or queues one if one is running). */
void autosync_request(void)
{
	if (game_name[0] == '\0' || panel == PANEL_SYNC) return;
	sync_load_config();
	if (!autosync_enabled || sync_address[0] == '\0') return;
	if (connect_job != NULL) return;   /* a cancelled manual sync is still giving up */
	if (autosync_running) {
		autosync_again = 1;
		return;
	}
	AutoSyncJob *job = calloc(1, sizeof(*job));
	if (job == NULL) return;
	snprintf(job->game, sizeof(job->game), "%s", game_name);
	snprintf(job->address, sizeof(job->address), "%s", sync_address);
	snprintf(job->user, sizeof(job->user), "%s", sync_user);
	snprintf(job->password, sizeof(job->password), "%s", sync_password);
	snprintf(job->folder, sizeof(job->folder), "%s", sync_folder);
	job->resume_written = autosync_resume_written;
	job->resume_ended = autosync_resume_ended;
	autosync_resume_written = 0;
	autosync_resume_ended = 0;
	read_save();   /* the worker reads the files: put the latest read lines there */
	autosync_job = job;
	autosync_finished = 0;
	autosync_running = 1;
	autosync_again = 0;
#ifdef __3DS__
	autosync_thread = threadCreate(autosync_worker, job, 64 * 1024, 0x31, -2, false);
#else
	autosync_thread = threadCreate(autosync_worker, job, 64 * 1024, 0, 0, false);
#endif
	if (autosync_thread == NULL) {
		autosync_running = 0;
		autosync_job = NULL;
		free(job);
	}
}

static void autosync_free(AutoSyncJob *job)
{
	for (int i = 0; i < job->pull_count; ++i) free(job->pulls[i].data);
	free(job->globals);
	free(job->reads);
	free(job);
}

/* Each frame: when the worker is done, apply what it brought back. */
void autosync_poll(void)
{
	if (!autosync_running || !__atomic_load_n(&autosync_finished, __ATOMIC_ACQUIRE)) return;
	threadJoin(autosync_thread, UINT64_MAX);
	threadFree(autosync_thread);
	autosync_thread = NULL;
	autosync_running = 0;
	AutoSyncJob *job = autosync_job;
	autosync_job = NULL;
	int pulled = 0;
	if (job->error[0] == '\0' && strcmp(job->game, game_name) == 0) {
		for (int i = 0; i < job->pull_count; ++i) {
			char path[200];
			save_path(job->pulls[i].slot, path, sizeof(path));
			size_t size = 0;
			unsigned char *now = read_local(path, &size);
			long long current = save_data_time(now, size);
			free(now);
			if (current == job->pulls[i].expected && write_local(path, job->pulls[i].data, job->pulls[i].size) == 0) {
				++pulled;
			}
		}
		if (job->globals != NULL) {
			char path[220];
			globals_path(path, sizeof(path));
			size_t size = 0;
			unsigned char *now = read_local(path, &size);
			char *merged = merge_globals_text(now ? (char *)now : "", job->globals);
			if (merged != NULL && (now == NULL || strcmp((char *)now, merged) != 0)) {
				write_local(path, (unsigned char *)merged, strlen(merged));
				globals_load();
				if (program != NULL) globals_apply();
			}
			free(now);
			free(merged);
		}
		if (job->reads != NULL) {
			char path[220];
			read_save();
			read_path(path, sizeof(path));
			size_t size = 0, merged_size = 0;
			unsigned char *now = read_local(path, &size);
			unsigned char *merged = merge_read_marks(now, size, job->reads, job->reads_size, &merged_size);
			if (merged != NULL && (now == NULL || size != merged_size || memcmp(now, merged, merged_size))) {
				write_local(path, merged, merged_size);
				read_load();
			}
			free(now);
			free(merged);
		}
		refresh_slots();
		if (pulled + job->pushed > 0) {
			snprintf(notice, sizeof(notice), "Auto sync: %d save(s) downloaded, %d uploaded", pulled, job->pushed);
		}
	} else if (job->error[0] != '\0') {
		snprintf(notice, sizeof(notice), "Auto sync: %.80s", job->error);
	}
	autosync_free(job);
	if (autosync_again) autosync_request();
}

/* Leaving a game or the app: wait for a running sync to finish (it has timeouts). */
void autosync_finish(void)
{
	if (!autosync_running) return;
	threadJoin(autosync_thread, UINT64_MAX);
	__atomic_store_n(&autosync_finished, 1, __ATOMIC_RELEASE);
	autosync_again = 0;
	autosync_poll();
}
