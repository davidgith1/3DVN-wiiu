/*
 * The engine's own audio on the PSP: source/audio.c (Tremor) on the SDL platform layer's
 * mixer, driven the way main.c drives it: music playing, a new line every 4 seconds
 * (sound effects stopped, the line's voice started), audio_update() and
 * audio_sfx_playing() every frame at 60 frames a second.
 * Built twice by tests/psp/CMakeLists.txt: engine_audio_thread (VN_AUDIO_THREAD, decoding on
 * a worker thread) and engine_audio_main (decoding inside audio_update(), as on 3DS / Wii U).
 * Reported per case: the main thread's time in audio calls per frame (average, worst, frames
 * over 16.7 ms), the worst line start, and music underruns heard by the mixer.
 * Uses the files of tools/psp_bench_assets.sh; results in engine_<mode>.txt.
 */
#include <pspkernel.h>
#include <pspdebug.h>
#include <psppower.h>
#include <SDL.h>
#include <stdarg.h>
#include <stdio.h>
#include "audio.h"
#include "sdl_compat.h"

PSP_HEAP_SIZE_KB(-1024);

#ifdef VN_AUDIO_THREAD
#define MODE "thread"
#else
#define MODE "main"
#endif
#define FRAME_US 16667
#define RUN_SECONDS 15
#define LINE_SECONDS 4

static FILE *log_file;

static void say(const char *format, ...)
{
	char line[256];
	va_list args;
	va_start(args, format);
	vsnprintf(line, sizeof(line), format, args);
	va_end(args);
	pspDebugScreenPrintf("%s", line);
	printf("%s", line);
	if (log_file != NULL) {
		fputs(line, log_file);
		fflush(log_file);
	}
}

static long long now_us(void)
{
	return (long long)sceKernelGetSystemTimeWide();
}

static void run(const char *music, const char *voice_fmt, const char *label)
{
	char err[64] = "", voice[64];
	int underruns = vn_audio_music_underruns();
	long long t0 = now_us();
	if (!audio_play_music(music, 0.0f, err, sizeof(err))) {
		say("  %-28s music: %s\n", label, err);
		return;
	}
	long long music_start = now_us() - t0;
	long long start = now_us(), next_line = start, busy = 0, worst = 0, worst_line = 0;
	int frames = 0, slow = 0, line = 0, playing = 0;
	while (now_us() - start < RUN_SECONDS * 1000000LL) {
		long long f0 = now_us();
		if (f0 >= next_line) {   /* the player pressed A: sounds stop, the next voice starts */
			audio_stop_sfx();
			snprintf(voice, sizeof(voice), voice_fmt, line++ % 6);
			if (!audio_play_sfx(voice, err, sizeof(err))) say("  %s: %s\n", voice, err);
			next_line += LINE_SECONDS * 1000000LL;
			long long spent = now_us() - f0;
			if (spent > worst_line) worst_line = spent;
		}
		audio_update(1.0f / 60.0f);
		playing += audio_sfx_playing();   /* auto mode asks this every frame */
		long long spent = now_us() - f0;
		busy += spent;
		if (spent > worst) worst = spent;
		if (spent > FRAME_US) ++slow;
		++frames;
		long long wait = f0 + FRAME_US - now_us();
		if (wait > 0) sceKernelDelayThread((SceUInt)wait);
	}
	audio_stop_music(0.0f);
	audio_stop_sfx();
	say("  %-28s main thread %4.1f%%, worst frame %5.1f ms, line start %5.1f ms, music start %5.1f ms, "
		"slow frames %d/%d, voice heard %d%%, underruns %d\n",
		label, 100.0 * (double)busy / (double)(now_us() - start), worst / 1000.0, worst_line / 1000.0,
		music_start / 1000.0, slow, frames, frames ? 100 * playing / frames : 0,
		vn_audio_music_underruns() - underruns);
}

int main(int argc, char **argv)
{
	(void)argc;
	(void)argv;
	pspDebugScreenInit();
	log_file = fopen("engine_" MODE ".txt", "w");
	say("3DVN engine audio on PSP, decoding on the %s thread\n", MODE);
	if (SDL_Init(SDL_INIT_AUDIO) != 0) say("SDL_Init: %s\n", SDL_GetError());
	audio_init();
	if (!audio_available()) {
		say("no audio\n");
	} else {
		audio_set_volumes(1.0f, 1.0f, 1.0f);
		static const int clocks[][3] = {{222, 222, 111}, {333, 333, 166}};
		for (int c = 0; c < 2; ++c) {
			scePowerSetClockFrequency(clocks[c][0], clocks[c][1], clocks[c][2]);
			say("=== CPU %d MHz\n", clocks[c][0]);
			run("music.ogg", "v48_%d.ogg", "Ogg music + Ogg voice 48k");
			run("music.ogg", "v22_%d.ogg", "Ogg music + Ogg voice 22k");
			run("music.ogg", "v22_%d.wav", "Ogg music + ADPCM voice");
			run("music_adpcm.wav", "v22_%d.wav", "ADPCM music + ADPCM voice");
		}
		audio_exit();
	}
	say("done\n");
	if (log_file) fclose(log_file);
	SDL_Quit();
	sceKernelExitGame();
	return 0;
}
