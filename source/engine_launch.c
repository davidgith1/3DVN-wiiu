/* Games played in their own engine (KiriKiri, ONScripter): their settings and save folders,
   starting them and waiting for them. */

#include "app.h"

/* ---------- KiriKiri games ---------- */

/* Where a game played in its own engine keeps its saves: <saves>/<engine>/<name>/ (KiriKiri,
   ONScripter: one place per game, synced; see "Engine saves" below). The game's own folder
   is only read (Import saves, and the import on the first Play). Absolute, ending with '/'. */
void engine_save_dir(const char *engine, char *out, size_t size)
{
	char path[400];
	mkdir(ROOT_DIR, 0777);
	mkdir(SAVES_DIR, 0777);
	snprintf(path, sizeof(path), SAVES_DIR "/%s", engine);
	mkdir(path, 0777);
	snprintf(path, sizeof(path), SAVES_DIR "/%s/%s", engine, game_name);
	mkdir(path, 0777);
	char here[300] = "";
	if (path[0] != '/' && getcwd(here, sizeof(here)) != NULL) {
		snprintf(out, size, "%s/%s/", here, path[0] == '.' && path[1] == '/' ? path + 2 : path);
	} else {
		snprintf(out, size, "%s/", path);
	}
}

/* The KiriKiri game's: <saves>/kirikiri/<name>/ (a Windows install's own savedata/ folder is
   not used in place: Import saves copies from it). */
void kirikiri_datapath(char *out, size_t size)
{
	engine_save_dir("kirikiri", out, size);
}

/* Reads the game's system save (<dataName>su.ksd: KAG's sflags) for the endings checklist.
   Its file name prefix is the game's own: the newest *su.ksd in the save folder. */
void kirikiri_load_system_save(void)
{
	free(kirikiri_system_save);
	kirikiri_system_save = NULL;
	char folder[400], best[700] = "";
	kirikiri_datapath(folder, sizeof(folder));
	DIR *dir = opendir(folder);
	if (dir == NULL) return;
	struct dirent *entry;
	time_t newest = 0;
	while ((entry = readdir(dir)) != NULL) {
		size_t length = strlen(entry->d_name);
		if (length < 6 || strcasecmp(entry->d_name + length - 6, "su.ksd") != 0) continue;
		char path[700];
		struct stat info;
		snprintf(path, sizeof(path), "%s%s", folder, entry->d_name);
		if (stat(path, &info) == 0 && (best[0] == '\0' || info.st_mtime > newest)) {
			newest = info.st_mtime;
			snprintf(best, sizeof(best), "%s", path);
		}
	}
	closedir(dir);
	if (best[0] != '\0') kirikiri_system_save = kirikiri_read_save(best);
}

/* The KiriKiri game's menu in 3DVN (the title screen's place): play, endings, guide. */
void start_kirikiri_menu(void)
{
	config_defaults(&config);
	set_game_font("");
	char title[48];
	if (kirikiri_setting(games_dir, game_name, "title", title, sizeof(title))) {
		snprintf(config.title, sizeof(config.title), "%s", title);
	}
	extras_available = 0;
	endings_load();
	kirikiri_load_system_save();
	guide_find();
	char guide[64];
	if (guide_file[0] == '\0' && kirikiri_setting(games_dir, game_name, "guide", guide, sizeof(guide))) {
		snprintf(guide_file, sizeof(guide_file), "%s/%s.txt", games_dir, guide);
		FILE *file = vn_open_file(guide_file, "rb");
		if (file != NULL) fclose(file);
		else guide_file[0] = '\0';
	}
	panel = panel_return = PANEL_NONE;
	ui_hidden = 0;
	waiting = PLAY_NONE;
	build_title_items();
	mode = MODE_TITLE;
}

/* Play (play_engine): the KiriKiri engine on the game, in its own window; 3DVN waits,
   hidden. */
void launch_kirikiri(void)
{
#ifdef VN_KIRIKIRI
	char target[400], datapath[400], args[256] = "", error[160];
	if (!kirikiri_game_target(game_dir, target, sizeof(target))) {
		snprintf(notice, sizeof(notice), "No KiriKiri game in %.60s", game_dir);
		return;
	}
	kirikiri_datapath(datapath, sizeof(datapath));
	kirikiri_setting(games_dir, game_name, "args", args, sizeof(args));
	if (!kirikiri_launch(target, datapath, args, error, sizeof(error))) {
		snprintf(notice, sizeof(notice), "%.90s", error);
		return;
	}
	audio_stop_music(0.0f);
	audio_stop_sfx();
	kirikiri_playing = 1;
#ifndef __ANDROID__   /* Android: the game's activity covers 3DVN's */
	vn_hide_windows(1);
#endif
#else
	snprintf(notice, sizeof(notice), "KiriKiri games play on PC and Android");
#endif
}

/* Each frame while the engine runs: 1 (nothing else to do). Once it exits: back to the menu. */
int kirikiri_wait(void)
{
	if (!kirikiri_playing) return 0;
	int status = 0;
	if (kirikiri_running(&status)) {
		svcSleepThread(100 * 1000000LL);
		return 1;
	}
	kirikiri_playing = 0;
#if defined(VN_KIRIKIRI) && !defined(__ANDROID__)
	vn_hide_windows(0);
#endif
	kirikiri_load_system_save();   /* endings seen meanwhile */
	kirikiri_start_request_done();
	if (status != 0) snprintf(notice, sizeof(notice), "The KiriKiri engine stopped (%d)", status);
	esync_exited();   /* the saves made meanwhile */
	return 0;
}

/* ---------- ONScripter games ---------- */

/* The ONScripter game's saves: <saves>/onscripter/<name> (engine_save_dir), without the
   final '/'. */
void onscripter_savedir(char *out, size_t size)
{
	engine_save_dir("onscripter", out, size);
	size_t length = strlen(out);
	if (length > 1 && out[length - 1] == '/') out[length - 1] = '\0';
}

/* gloval.sav (NScripter's global variables, 200 and up) for the endings checklist. */
void onscripter_load_globals(void)
{
	char folder[400], path[460];
	onscripter_savedir(folder, sizeof(folder));
	snprintf(path, sizeof(path), "%s/gloval.sav", folder);
	if (onscripter_read_globals(path, ONSCRIPTER_GLOBAL_BORDER, onscripter_globals, ONSCRIPTER_GLOBALS) < 0) {
		memset(onscripter_globals, 0, sizeof(onscripter_globals));
	}
}

/* The endings list: games/<name>.endings.txt, else the 3DVN conversion's ("converted <name>":
   games/<converted>.endings.txt, its folder's or its pack's endings.txt). Its names are the
   conversion's globals (g_v216), the same variables in gloval.sav. */
static void onscripter_endings_load(void)
{
	endings_load();
	char converted[64];
	if (ending_count > 0 || !onscripter_setting(games_dir, game_name, "converted", converted, sizeof(converted))) return;
	static char text[16384];
	char path[400];
	int length = -1;
	snprintf(path, sizeof(path), "%s/%s.endings.txt", games_dir, converted);
	FILE *file = vn_open_file(path, "rb");
	if (file == NULL) {
		snprintf(path, sizeof(path), "%s/%s/endings.txt", games_dir, converted);
		file = vn_open_file(path, "rb");
	}
	if (file != NULL) {
		length = (int)fread(text, 1, sizeof(text) - 1, file);
		fclose(file);
	} else {
		snprintf(path, sizeof(path), "%s/%s" PACK_SUFFIX, games_dir, converted);
		length = pack_peek_member(path, "endings.txt", text, sizeof(text));
	}
	if (length <= 0) return;
	text[length < (int)sizeof(text) ? length : (int)sizeof(text) - 1] = '\0';
	endings_parse(text);
}

/* Import saves: the files an NScripter game keeps (saveN.dat, gloval.sav, envdata,
   kidoku.dat, NScrflog.dat) in the game folder (Windows NScripter, ONScripter run there)
   or the folder named by "saves" in <name>.onscripter.txt, that are not here or older here.
   The source is only read; a replaced file is kept as NAME.bak; dates are kept (the
   engine's save list shows them, and the sync compares them). Returns how many there are
   (copy = 1: copies them; *slots: how many of them are saveN.dat). */
static int onscripter_import_from(char *from, size_t from_size)
{
	if (!onscripter_setting(games_dir, game_name, "saves", from, from_size)) {
		snprintf(from, from_size, "%s", game_dir);
		return 0;
	}
	return 1;
}

int onscripter_import(int copy, char *message, size_t message_size, int *slots)
{
	char from[400], to[400];
	onscripter_import_from(from, sizeof(from));
	onscripter_savedir(to, sizeof(to));
	if (slots != NULL) *slots = 0;
	DIR *dir = opendir(from);
	if (dir == NULL) return 0;
	int count = 0, failed = 0;
	struct dirent *entry;
	while ((entry = readdir(dir)) != NULL) {
		if (!nscripter_is_save_file(entry->d_name)) continue;
		char source[700], target[700];
		struct stat theirs, ours;
		snprintf(source, sizeof(source), "%s/%s", from, entry->d_name);
		snprintf(target, sizeof(target), "%s/%s", to, entry->d_name);
		if (stat(source, &theirs) != 0 || !S_ISREG(theirs.st_mode)) continue;
		if (stat(target, &ours) == 0 && ours.st_mtime >= theirs.st_mtime) continue;
		++count;
		if (!copy) continue;
		size_t size = 0;
		unsigned char *data = kirikiri_read_file(source, &size);
		if (data == NULL || kirikiri_write_file(target, data, size) != 0) {
			++failed;
		} else {
			engine_set_file_time(target, (long long)theirs.st_mtime);
			if (slots != NULL && nscripter_slot_number(entry->d_name) >= 0) ++*slots;
		}
		free(data);
	}
	closedir(dir);
	if (copy && message != NULL) {
		if (failed > 0) snprintf(message, message_size, "Import saves: %d of %d files failed", failed, count);
		else snprintf(message, message_size, "Imported %d save files from %.60s", count, from);
	}
	return count;
}

/* Play with an empty save folder (never played here, or the saves only in the game's
   folder): its saves imported first, as Import saves does. How many saves (slots). */
int onscripter_auto_import(char *message, size_t size)
{
	char folder[400], from[400];
	onscripter_savedir(folder, sizeof(folder));
	DIR *dir = opendir(folder);
	struct dirent *entry;
	int any = 0;
	while (dir != NULL && !any && (entry = readdir(dir)) != NULL) any = nscripter_is_save_file(entry->d_name);
	if (dir != NULL) closedir(dir);
	if (any) return 0;
	int named = onscripter_import_from(from, sizeof(from)), slots = 0;
	char why[160];
	int files = onscripter_import(1, why, sizeof(why), &slots);
	if (files <= 0) return 0;
	if (strstr(why, "failed")) snprintf(message, size, "%s", why);
	else if (slots > 0) snprintf(message, size, "Imported %d save%s from %.80s", slots, slots == 1 ? "" : "s", named ? from : "the game folder");
	else snprintf(message, size, "Imported the game's progress from %.80s", named ? from : "the game folder");
	vn_log("onscripter: %s (%d files)", message, files);
	return files;
}

/* The ONScripter game's menu in 3DVN (the title screen's place): play, endings, guide. */
void start_onscripter_menu(void)
{
	config_defaults(&config);
	set_game_font("");
	char title[48], converted[64] = "";
	if (onscripter_setting(games_dir, game_name, "title", title, sizeof(title))) {
		snprintf(config.title, sizeof(config.title), "%s", title);
	}
	extras_available = 0;
	onscripter_endings_load();
	onscripter_load_globals();
	guide_find();
	char guide[64];
	onscripter_setting(games_dir, game_name, "converted", converted, sizeof(converted));
	if (guide_file[0] == '\0' && (onscripter_setting(games_dir, game_name, "guide", guide, sizeof(guide))
		|| (converted[0] != '\0' && snprintf(guide, sizeof(guide), "%s", converted) > 0))) {
		snprintf(guide_file, sizeof(guide_file), "%s/%s.txt", games_dir, guide);
		FILE *file = vn_open_file(guide_file, "rb");
		if (file != NULL) fclose(file);
		else guide_file[0] = '\0';
	}
	panel = panel_return = PANEL_NONE;
	ui_hidden = 0;
	waiting = PLAY_NONE;
	build_title_items();
	mode = MODE_TITLE;
}

/* Play (play_engine): the ONScripter engine on the game, in its own window; 3DVN waits,
   hidden. The endings seen in the 3DVN conversion are put into gloval.sav first. */
void launch_onscripter(void)
{
#ifdef VN_ONSCRIPTER
	char savedir[400], args[256] = "", font[400] = "", error[160];
	int failed = 0;
	onscripter_share_progress(NULL, &failed);
	if (!onscripter_game_target(game_dir)) {
		snprintf(notice, sizeof(notice), "No NScripter game in %.60s", game_dir);
		return;
	}
	onscripter_savedir(savedir, sizeof(savedir));
	onscripter_setting(games_dir, game_name, "args", args, sizeof(args));
	char choice[300] = "";
	if (onscripter_setting(games_dir, game_name, "font", choice, sizeof(choice))) {
		if (choice[0] == '/' || strcmp(choice, "smooth") == 0 || strcmp(choice, "game") == 0)
			snprintf(font, sizeof(font), "%s", choice);
		else   /* a font file, relative to the games folder */
			snprintf(font, sizeof(font), "%s/%s", games_dir, choice);
	}
	if (!onscripter_launch(game_dir, savedir, args, font, error, sizeof(error))) {
		fprintf(stderr, "ONScripter: %s\n", error);
		snprintf(notice, sizeof(notice), "%.90s", error);
		return;
	}
	audio_stop_music(0.0f);
	audio_stop_sfx();
	onscripter_playing = 1;
#ifndef __ANDROID__   /* Android: the game's activity covers 3DVN's */
	vn_hide_windows(1);
#endif
#else
	snprintf(notice, sizeof(notice), "ONScripter games play on PC and Android");
#endif
}

/* Each frame while the engine runs: 1 (nothing else to do). Once it exits: back to the menu. */
int onscripter_wait(void)
{
	if (!onscripter_playing) return 0;
	int status = 0;
	if (onscripter_running(&status)) {
		svcSleepThread(100 * 1000000LL);
		return 1;
	}
	onscripter_playing = 0;
#if defined(VN_ONSCRIPTER) && !defined(__ANDROID__)
	vn_hide_windows(0);
#endif
	int failed = 0;
	onscripter_share_progress(NULL, &failed);   /* endings seen meanwhile: to the conversion too */
	onscripter_load_globals();   /* endings seen meanwhile */
	build_title_items();         /* Import saves may be gone */
	if (status != 0) snprintf(notice, sizeof(notice), "The ONScripter engine stopped (%d)", status);
	esync_exited();   /* the saves made meanwhile */
	return 0;
}
