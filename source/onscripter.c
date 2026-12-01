/* NScripter / ONScripter games next to 3DVN's own: see onscripter.h. */
#include "onscripter.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#if defined(VN_ONSCRIPTER) && defined(__ANDROID__)
#include <SDL.h>
#include <jni.h>
#include <unistd.h>
#elif defined(VN_ONSCRIPTER)
#include <errno.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

static int is_file(const char *path)
{
	struct stat info;
	return stat(path, &info) == 0 && S_ISREG(info.st_mode);
}

/* The script files ONScripter looks for, in its order (ScriptHandler::readScript). */
static const char *const script_names[] = {
	"0.txt", "00.txt", "nscr_sec.dat", "nscript.___", "nscript.dat", "onscript.nt", "onscript.nt2",
	"onscript.nt3", "0.utf", "00.utf",
};

int onscripter_game_target(const char *dir)
{
	char path[600];
	for (size_t i = 0; i < sizeof(script_names) / sizeof(script_names[0]); ++i) {
		snprintf(path, sizeof(path), "%s/%s", dir, script_names[i]);
		if (is_file(path)) return 1;
	}
	return 0;
}

int onscripter_is_english(const char *dir)
{
	char path[600];
	snprintf(path, sizeof(path), "%s/nscript.dat", dir);
	int key = 0x84;   /* nscript.dat: every byte XOR 0x84 */
	FILE *file = fopen(path, "rb");
	if (file == NULL) {
		snprintf(path, sizeof(path), "%s/0.txt", dir);
		file = fopen(path, "rb");
		key = 0;
	}
	if (file == NULL) {
		snprintf(path, sizeof(path), "%s/00.txt", dir);
		file = fopen(path, "rb");
	}
	if (file == NULL) return 0;
	/* the first 4 MB: lines of text in 1-byte mode start with '`' (Tsukihime: 65,127 of them) */
	static unsigned char block[65536];
	long english = 0, japanese = 0;
	int line_start = 1;
	size_t got;
	for (int blocks = 0; blocks < 64 && (got = fread(block, 1, sizeof(block), file)) > 0; ++blocks) {
		for (size_t i = 0; i < got; ++i) {
			unsigned char c = (unsigned char)(block[i] ^ key);
			if (line_start && c == '`') ++english;
			else if (line_start && c >= 0x81 && c != 0xa0 && (c < 0xa1 || c > 0xdf)) ++japanese;
			line_start = c == '\n';
		}
	}
	fclose(file);
	return english > 100 && english > japanese;
}

int onscripter_read_globals(const char *path, int border, int *values, int count)
{
	(void)border;   /* the file starts at the border; values[0] is variable `border` */
	FILE *file = fopen(path, "rb");
	if (file == NULL) return -1;
	int read = 0;
	for (int i = 0; i < count; ++i) values[i] = 0;
	while (read < count) {
		unsigned char number[4];
		if (fread(number, 1, 4, file) != 4) break;
		values[read++] = (int)((unsigned)number[0] | (unsigned)number[1] << 8 | (unsigned)number[2] << 16 | (unsigned)number[3] << 24);
		int c;
		while ((c = fgetc(file)) != EOF && c != 0) {
		}
		if (c == EOF) break;
	}
	fclose(file);
	return read;
}

#ifdef VN_ONSCRIPTER
#ifdef __ANDROID__
/* Android: the engine is libonsyuri.so in ONScripterActivity, a process of its own, started by
   the app's activity (ThreeDvnActivity.startONScripter / onscripterRunning, through JNI). Its
   "folder" (fonts/) is files/onscripter in the app's internal storage, where the activity puts
   the smooth font from the APK before starting the game. */
static int launched;

static int find_engine(char *out, size_t size, char *folder, size_t folder_size)
{
	const char *files = SDL_AndroidGetInternalStoragePath();
	if (files == NULL) return 0;
	snprintf(out, size, "libonsyuri.so");
	snprintf(folder, folder_size, "%s/onscripter", files);
	return 1;
}

/* Hands the engine's arguments (one per line) to ThreeDvnActivity.startONScripter. */
static int start_engine(const char *root, char *const *argv, char *error, size_t error_size)
{
	static char lines[8192];
	size_t used = 0;
	lines[0] = '\0';
	for (int i = 1; argv[i] != NULL; ++i) {   /* argv[0]: the engine */
		int n = snprintf(lines + used, sizeof(lines) - used, "%s%s", i > 1 ? "\n" : "", argv[i]);
		if (n < 0 || (size_t)n >= sizeof(lines) - used) break;
		used += (size_t)n;
	}
	JNIEnv *env = (JNIEnv *)SDL_AndroidGetJNIEnv();
	jobject activity = (jobject)SDL_AndroidGetActivity();
	if (env == NULL || activity == NULL) {
		snprintf(error, error_size, "cannot start the ONScripter engine here");
		return 0;
	}
	jclass type = (*env)->GetObjectClass(env, activity);
	jmethodID start = (*env)->GetMethodID(env, type, "startONScripter",
		"(Ljava/lang/String;Ljava/lang/String;)Ljava/lang/String;");
	jstring failed = NULL;
	if (start != NULL) {
		jstring g = (*env)->NewStringUTF(env, root), a = (*env)->NewStringUTF(env, lines);
		failed = (jstring)(*env)->CallObjectMethod(env, activity, start, g, a);
		(*env)->DeleteLocalRef(env, g);
		(*env)->DeleteLocalRef(env, a);
	}
	int ok = start != NULL && !(*env)->ExceptionCheck(env) && failed == NULL;
	(*env)->ExceptionClear(env);
	if (!ok) {
		const char *why = failed != NULL ? (*env)->GetStringUTFChars(env, failed, NULL) : NULL;
		snprintf(error, error_size, "%s", why != NULL ? why : "cannot start the ONScripter engine");
		if (why != NULL) (*env)->ReleaseStringUTFChars(env, failed, why);
	}
	if (failed != NULL) (*env)->DeleteLocalRef(env, failed);
	(*env)->DeleteLocalRef(env, type);
	(*env)->DeleteLocalRef(env, activity);
	launched = ok;
	return ok;
}

int onscripter_running(int *status)
{
	if (!launched) return 0;
	JNIEnv *env = (JNIEnv *)SDL_AndroidGetJNIEnv();
	jobject activity = (jobject)SDL_AndroidGetActivity();
	int running = 0;
	if (env != NULL && activity != NULL) {
		jclass type = (*env)->GetObjectClass(env, activity);
		jmethodID check = (*env)->GetMethodID(env, type, "onscripterRunning", "()Z");
		running = check != NULL && (*env)->CallBooleanMethod(env, activity, check);
		(*env)->ExceptionClear(env);
		(*env)->DeleteLocalRef(env, type);
		(*env)->DeleteLocalRef(env, activity);
	}
	if (running) return 1;
	launched = 0;
	if (status != NULL) *status = 0;
	return 0;
}
#else
static pid_t child = -1;

/* The engine: $VN_ONSCRIPTER, else onsyuri next to this program or in its onscripter/ folder.
   `folder` gets the engine's folder (for a default font beside it). */
static int find_engine(char *out, size_t size, char *folder, size_t folder_size)
{
	const char *chosen = getenv("VN_ONSCRIPTER");
	if (chosen != NULL && chosen[0] != '\0') {
		snprintf(out, size, "%s", chosen);
	} else {
		char self[512];
		ssize_t length = readlink("/proc/self/exe", self, sizeof(self) - 1);
		if (length <= 0) return 0;
		self[length] = '\0';
		char *slash = strrchr(self, '/');
		if (slash == NULL) return 0;
		*slash = '\0';
		snprintf(out, size, "%s/onsyuri", self);
		if (access(out, X_OK) != 0) snprintf(out, size, "%s/onscripter/onsyuri", self);
	}
	snprintf(folder, folder_size, "%s", out);
	char *slash = strrchr(folder, '/');
	if (slash != NULL) *slash = '\0';
	else snprintf(folder, folder_size, ".");
	return access(out, X_OK) == 0;
}

/* Starts the engine as a child process in the game's folder. */
static int start_engine(const char *root, char *const *argv, char *error, size_t error_size)
{
	fflush(NULL);
	pid_t pid = fork();
	if (pid < 0) {
		snprintf(error, error_size, "could not start the ONScripter engine: %s", strerror(errno));
		return 0;
	}
	if (pid == 0) {
		if (chdir(root) != 0) _exit(126);   /* the game's own default.ttf, as on Windows */
		execv(argv[0], argv);
		_exit(127);
	}
	child = pid;
	return 1;
}

int onscripter_running(int *status)
{
	if (child <= 0) return 0;
	int result = 0;
	pid_t done = waitpid(child, &result, WNOHANG);
	if (done == 0) return 1;
	child = -1;
	if (status != NULL) *status = WIFEXITED(result) ? WEXITSTATUS(result) : -1;
	return 0;
}
#endif

int onscripter_launch(const char *dir, const char *savedir, const char *args, const char *font_choice,
                      char *error, size_t error_size)
{
	char engine[600], engine_dir[600];
	if (onscripter_running(NULL)) {
		snprintf(error, error_size, "the ONScripter engine is already running");
		return 0;
	}
	if (!find_engine(engine, sizeof(engine), engine_dir, sizeof(engine_dir))) {
		snprintf(error, error_size, "ONScripter engine (onsyuri) not found next to 3DVN; set VN_ONSCRIPTER");
		return 0;
	}
	char root[4096], saves[4096];   /* absolute: the engine runs in the game's folder */
	if (realpath(dir, root) == NULL) snprintf(root, sizeof(root), "%s", dir);
	if (realpath(savedir, saves) == NULL) snprintf(saves, sizeof(saves), "%s", savedir);
	char words[512];
	snprintf(words, sizeof(words), "%s", args != NULL ? args : "");
	int has_encoding = strstr(words, "--enc:") != NULL, has_font = strstr(words, "--font") != NULL;
	int has_english = strstr(words, "--english") != NULL;
	int has_scale = strstr(words, "--render-scale") != NULL;
	char font[4096] = "", path[700], own[4200];
	snprintf(own, sizeof(own), "%s/default.ttf", root);
	if (has_font) {
	} else if (font_choice != NULL && strcmp(font_choice, "smooth") == 0) {
		snprintf(path, sizeof(path), "%s/fonts/" ONSCRIPTER_SMOOTH_FONT, engine_dir);
#ifdef __ANDROID__   /* put there by ThreeDvnActivity.startONScripter (it checks) */
		snprintf(font, sizeof(font), "%s", path);
#else
		if (realpath(path, font) == NULL || !is_file(font)) {   /* absolute: the engine runs in the game's folder */
			snprintf(error, error_size, "font smooth: %.100s not found", path);
			return 0;
		}
#endif
	} else if (font_choice != NULL && font_choice[0] != '\0' && strcmp(font_choice, "game") != 0) {
		if (realpath(font_choice, font) == NULL || !is_file(font)) {
			snprintf(error, error_size, "font %.100s not found", font_choice);
			return 0;
		}
	} else if (!is_file(own)) {   /* the game has no font of its own: the engine's */
		snprintf(font, sizeof(font), "%s/default.ttf", engine_dir);
		if (!is_file(font)) font[0] = '\0';
#ifdef __ANDROID__
	} else {   /* the engine looks for default.ttf in the current folder, not the game's */
		snprintf(font, sizeof(font), "%s", own);
#endif
	}
	char *argv[32];
	int argc = 0;
	argv[argc++] = engine;
	argv[argc++] = "--root";
	argv[argc++] = root;
	argv[argc++] = "--save-dir";
	argv[argc++] = saves;
	if (!has_encoding) argv[argc++] = "--enc:sjis";   /* NScripter's; ONScripter-Yuri's default is GBK */
	if (!has_english && onscripter_is_english(root)) argv[argc++] = "--english";
	if (font[0] != '\0') {
		argv[argc++] = "--font";
		argv[argc++] = font;
	}
	if (!has_scale) {   /* drawn at the screen's size: 1080p 2 (a 1280x960 window), 4K 4 */
		argv[argc++] = "--render-scale";
		argv[argc++] = "auto";
	}
	for (char *word = strtok(words, " \t\r\n"); word != NULL && argc < 31; word = strtok(NULL, " \t\r\n")) {
		argv[argc++] = word;
	}
	argv[argc] = NULL;
	return start_engine(root, argv, error, error_size);
}
#else
int onscripter_launch(const char *dir, const char *savedir, const char *args, const char *font_choice,
                      char *error, size_t error_size)
{
	(void)dir; (void)savedir; (void)args; (void)font_choice;
	snprintf(error, error_size, "ONScripter games play on PC and Android");
	return 0;
}

int onscripter_running(int *status)
{
	(void)status;
	return 0;
}
#endif
