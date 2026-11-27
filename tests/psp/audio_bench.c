/*
 * PSP audio benchmark for 3DVN: can the PSP decode music and a voice at the same time?
 *
 * Part 1, decode speed: each format alone, from memory, as a share of one CPU in real time.
 *   Also checks that Tremor (source/vorbis_tremor.h) decodes the same samples as stb_vorbis.
 * Part 2, music + voice together in real time, the way source/audio.c does it: SDL2 audio at
 *   44.1 kHz pulls from a music stream (streamed from the file through 4 x 32 KB buffers) and a
 *   voice (2 x 16 KB buffers; Ogg decoded from memory, a WAV decoded whole when the line
 *   starts). The main loop runs at 60 frames a second and refills the buffers, as 3DVN's
 *   frame loop does; a new voice line starts every 4 seconds. Reported: decode time per
 *   frame (average, worst, frames that took longer than a whole 16.7 ms frame) and buffer
 *   underruns heard by the audio callback.
 * Both parts run at 222 MHz (the PSP default) and 333 MHz.
 *
 * Files, next to EBOOT.PBP (tools/psp_bench_assets.sh makes them from a game):
 *   music.ogg  music_adpcm.wav        (44.1 kHz stereo)
 *   v48_N.ogg                          (voices as Ever17 / Clannad ship them: 48 kHz mono)
 *   v22_N.ogg  v22_N.wav               (voices at 22.05 kHz mono, Ogg and MS-ADPCM), N = 0..5
 * Results: bench.txt next to EBOOT.PBP (and on screen).
 */
#include <pspkernel.h>
#include <pspdebug.h>
#include <psppower.h>
#include <SDL.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "dec.h"
#include "wav.h"

PSP_HEAP_SIZE_KB(-1024);   /* all memory but 1 MB, as ONScripter's PSP build does */

#define OUTPUT_RATE 44100
#define VOICES 6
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

static unsigned char *load(const char *path, long *size)
{
	FILE *f = fopen(path, "rb");
	if (f == NULL) return NULL;
	fseek(f, 0, SEEK_END);
	*size = ftell(f);
	fseek(f, 0, SEEK_SET);
	unsigned char *data = malloc((size_t)*size);
	if (data != NULL && fread(data, 1, (size_t)*size, f) != (size_t)*size) {
		free(data);
		data = NULL;
	}
	fclose(f);
	return data;
}

/* ------------------------------------------------------------------ streams */

enum { K_STB, K_TREMOR, K_ADPCM };
static const char *kind_name[] = {"stb_vorbis", "Tremor", "MS-ADPCM"};

typedef struct {
	int kind, channels, rate;
	void *dec;                       /* Ogg decoder */
	unsigned char *mem;              /* file in memory (NULL when streamed from `file`) */
	long mem_size;
	FILE *file;
	WavInfo info;                    /* ADPCM */
	long pos;                        /* ADPCM: byte offset of the next block in the data */
	unsigned char *block;
	short *decoded;
	int decoded_frames, decoded_used;
	short *whole;                    /* ADPCM voice: decoded whole at the start, as audio.c does */
	long whole_frames, whole_pos;
} Stream;

static int adpcm_next_block(Stream *s)
{
	if (s->pos >= s->info.data_size) return 0;
	long size = s->info.block_align;
	if (size > s->info.data_size - s->pos) size = s->info.data_size - s->pos;
	const unsigned char *block;
	if (s->mem != NULL) {
		block = s->mem + s->info.data_offset + s->pos;
	} else {
		fseek(s->file, s->info.data_offset + s->pos, SEEK_SET);
		if (fread(s->block, 1, (size_t)size, s->file) != (size_t)size) return 0;
		block = s->block;
	}
	s->pos += size;
	s->decoded_frames = wav_adpcm_block(&s->info, block, (size_t)size, s->decoded);
	s->decoded_used = 0;
	return s->decoded_frames > 0;
}

/* Up to `frames` frames into out; 0 at the end of the sound. */
static int stream_read(Stream *s, short *out, int frames)
{
	if (s->whole != NULL) {
		long n = s->whole_frames - s->whole_pos;
		if (n > frames) n = frames;
		memcpy(out, s->whole + s->whole_pos * s->channels, (size_t)n * 2 * s->channels);
		s->whole_pos += n;
		return (int)n;
	}
	if (s->kind == K_STB) return stbv_read(s->dec, s->channels, out, frames);
	if (s->kind == K_TREMOR) return tremor_read(s->dec, s->channels, out, frames);
	int got = 0;
	while (got < frames) {
		if (s->decoded_used >= s->decoded_frames && !adpcm_next_block(s)) break;
		int n = s->decoded_frames - s->decoded_used;
		if (n > frames - got) n = frames - got;
		memcpy(out + got * s->channels, s->decoded + s->decoded_used * s->channels, (size_t)n * 2 * s->channels);
		s->decoded_used += n;
		got += n;
	}
	return got;
}

static void stream_rewind(Stream *s)
{
	if (s->whole != NULL) s->whole_pos = 0;
	else if (s->kind == K_STB) stbv_rewind(s->dec);
	else if (s->kind == K_TREMOR) tremor_rewind(s->dec);
	else s->pos = 0, s->decoded_frames = s->decoded_used = 0;
}

static void stream_close(Stream *s)
{
	if (s->kind == K_STB && s->dec) stbv_close(s->dec);
	if (s->kind == K_TREMOR && s->dec) tremor_close(s->dec);
	if (s->kind == K_ADPCM && s->file) fclose(s->file);
	free(s->mem);
	free(s->block);
	free(s->decoded);
	free(s->whole);
	memset(s, 0, sizeof(*s));
}

/* Opens `path` as `kind`. streamed: read from the file as it plays (music); otherwise the
   file is read into memory first (voices). whole: an ADPCM voice is decoded completely now. */
static int stream_open(Stream *s, int kind, const char *path, int streamed, int whole)
{
	memset(s, 0, sizeof(*s));
	s->kind = kind;
	if (streamed) {
		s->file = fopen(path, "rb");
		if (s->file == NULL) return 0;
	} else {
		s->mem = load(path, &s->mem_size);
		if (s->mem == NULL) return 0;
	}
	if (kind == K_STB || kind == K_TREMOR) {
		if (streamed) {
			s->dec = kind == K_STB ? stbv_open_file(s->file, &s->channels, &s->rate)
				: tremor_open_file(s->file, &s->channels, &s->rate);
			if (s->dec != NULL) s->file = NULL;   /* owned by the decoder now */
		} else {
			s->dec = kind == K_STB ? stbv_open_memory(s->mem, (int)s->mem_size, &s->channels, &s->rate)
				: tremor_open_memory(s->mem, (int)s->mem_size, &s->channels, &s->rate);
		}
		if (s->dec == NULL) {
			stream_close(s);
			return 0;
		}
		return 1;
	}
	FILE *header = streamed ? s->file : fmemopen(s->mem, (size_t)s->mem_size, "rb");
	char err[64];
	int ok = header != NULL && wav_open_info(header, &s->info, err, sizeof(err)) && s->info.adpcm;
	if (!streamed && header != NULL) fclose(header);
	if (!ok) {
		stream_close(s);
		return 0;
	}
	s->channels = s->info.channels;
	s->rate = (int)s->info.rate;
	s->block = malloc((size_t)s->info.block_align);
	s->decoded = malloc((size_t)s->info.samples_per_block * 2 * (size_t)s->channels);
	if (whole) {
		s->whole = malloc((size_t)s->info.frames * 2 * (size_t)s->channels + 4096);
		long frames = 0;
		while (adpcm_next_block(s)) {
			memcpy(s->whole + frames * s->channels, s->decoded, (size_t)s->decoded_frames * 2 * s->channels);
			frames += s->decoded_frames;
		}
		s->whole_frames = frames;
	}
	return 1;
}

/* ------------------------------------------------------------------ part 1 */

static void bench_decode(int kind, const char *path, double seconds)
{
	Stream s;
	if (!stream_open(&s, kind, path, 0, 0)) {
		say("  %-10s %-18s missing or unreadable\n", kind_name[kind], path);
		return;
	}
	static short buf[2304 * 2];
	long target = (long)(seconds * s.rate), done = 0;
	long long t0 = now_us();
	while (done < target) {
		int n = stream_read(&s, buf, 2304);
		if (n <= 0) {
			stream_rewind(&s);
			continue;
		}
		done += n;
	}
	double used = (double)(now_us() - t0) / 1e6;
	say("  %-10s %-18s %5d Hz %s: %5.1f%% CPU (%.2f s for %.0f s)\n", kind_name[kind], path, s.rate,
		s.channels == 1 ? "mono  " : "stereo", 100.0 * used / seconds, used, seconds);
	stream_close(&s);
}

/* Does Tremor give the same samples as stb_vorbis? (Both are exact Vorbis decoders; Tremor
   uses integers, so expect differences of a few least significant bits.) */
static void compare_decoders(const char *path)
{
	Stream a, b;
	if (!stream_open(&a, K_STB, path, 0, 0) || !stream_open(&b, K_TREMOR, path, 0, 0)) {
		say("  compare %s: cannot open\n", path);
		return;
	}
	static short x[4096], y[4096];
	long count = 0, frames_a = 0, frames_b = 0;
	double sum = 0;
	int worst = 0;
	for (;;) {
		int na = stream_read(&a, x, 2048 / a.channels), nb = 0;
		while (nb < na) {
			int n = stream_read(&b, y + nb * b.channels, na - nb);
			if (n <= 0) break;
			nb += n;
		}
		if (frames_a <= 44100 && frames_a + na > 44100 && nb >= 8) {   /* show samples 1 s in */
			say("    stb:   ");
			for (int i = 0; i < 8; ++i) say(" %6d", x[i]);
			say("\n    tremor:");
			for (int i = 0; i < 8; ++i) say(" %6d", y[i]);
			say("\n");
		}
		frames_a += na;
		frames_b += nb;
		for (int i = 0; i < nb * a.channels; ++i) {
			int d = abs(x[i] - y[i]);
			if (d > worst) worst = d;
			sum += (double)d * d;
			++count;
		}
		if (na <= 0 || nb < na) break;
	}
	/* the length must match exactly; a shorter Tremor stream would cut voices short */
	int n;
	while ((n = stream_read(&b, y, 2048 / b.channels)) > 0) frames_b += n;
	say("  %s: %ld vs %ld frames, max diff %d, rms %.2f (of 32768)\n", path, frames_a, frames_b, worst,
		count ? sqrt(sum / count) : 0.0);
	stream_close(&a);
	stream_close(&b);
}

/* ------------------------------------------------------------------ part 2 */

typedef struct {
	Stream s;
	short *ring;
	unsigned cap;                        /* frames */
	unsigned chunk;                      /* frames refilled at a time (one audio.c buffer) */
	volatile unsigned written, read;     /* frame counters (written by the main loop) */
	double frac, step;
	volatile int active;
	int loops;
} Track;

static Track tracks[2];
static volatile int underruns;

static void callback(void *user, Uint8 *stream, int bytes)
{
	(void)user;
	int frames = bytes / 4;
	static float mix[4096 * 2];
	memset(mix, 0, sizeof(float) * frames * 2);
	for (int t = 0; t < 2; ++t) {
		Track *k = &tracks[t];
		if (!k->active) continue;
		unsigned written = k->written;
		for (int f = 0; f < frames; ++f) {
			unsigned index = k->read + (unsigned)k->frac;
			if (index >= written) {
				if (k->loops) ++underruns;   /* a one-shot voice simply ended */
				break;
			}
			const short *at = k->ring + (index % k->cap) * k->s.channels;
			mix[f * 2] += at[0];
			mix[f * 2 + 1] += at[k->s.channels - 1];
			k->frac += k->step;
		}
		unsigned whole = (unsigned)k->frac;
		k->read += whole;
		k->frac -= whole;
	}
	short *out = (short *)stream;
	for (int i = 0; i < frames * 2; ++i) {
		float v = mix[i] * 0.7f;
		out[i] = (short)(v > 32767.0f ? 32767 : v < -32768.0f ? -32768 : v);
	}
}

/* Refills the track's ring a chunk at a time, like audio.c's feed_music / feed_sfx. */
static void feed(Track *k)
{
	while (k->written - k->read + k->chunk <= k->cap) {
		unsigned start = k->written % k->cap, n = k->chunk;
		if (start + n > k->cap) n = k->cap - start;
		int got = stream_read(&k->s, k->ring + start * k->s.channels, (int)n);
		if (got <= 0) {
			if (!k->loops) return;
			stream_rewind(&k->s);
			continue;
		}
		k->written += (unsigned)got;
	}
}

static int track_open(Track *k, int kind, const char *path, int music)
{
	SDL_LockAudio();
	k->active = 0;
	SDL_UnlockAudio();
	stream_close(&k->s);
	free(k->ring);
	k->ring = NULL;
	if (!stream_open(&k->s, kind, path, music, !music && kind == K_ADPCM)) return 0;
	unsigned frame_bytes = 2 * (unsigned)k->s.channels;
	k->chunk = (music ? 32768 : 16384) / frame_bytes;     /* STREAM_BYTES / SFX_STREAM_BYTES */
	k->cap = k->chunk * (music ? 4 : 2);                  /* STREAM_BUFFERS / SFX_STREAM_BUFFERS */
	k->ring = malloc((size_t)k->cap * frame_bytes);
	k->written = k->read = 0;
	k->frac = 0;
	k->step = (double)k->s.rate / OUTPUT_RATE;
	k->loops = music;
	feed(k);
	SDL_LockAudio();
	k->active = 1;
	SDL_UnlockAudio();
	return 1;
}

static void bench_together(int music_kind, const char *music_path, int voice_kind, const char *voice_fmt)
{
	char voice_path[64];
	underruns = 0;
	snprintf(voice_path, sizeof(voice_path), voice_fmt, 0);
	if (!track_open(&tracks[0], music_kind, music_path, 1)) {
		say("    %s: missing\n", music_path);
		return;
	}
	long long start = now_us(), next_line = start + LINE_SECONDS * 1000000LL;
	long long busy = 0, worst = 0, worst_line = 0;
	int frames = 0, slow = 0, line = 0;
	if (!track_open(&tracks[1], voice_kind, voice_path, 0)) {
		say("    %s: missing\n", voice_path);
		return;
	}
	while (now_us() - start < RUN_SECONDS * 1000000LL) {
		long long t0 = now_us();
		if (t0 >= next_line) {   /* the player pressed A: the next line's voice starts */
			snprintf(voice_path, sizeof(voice_path), voice_fmt, ++line % VOICES);
			track_open(&tracks[1], voice_kind, voice_path, 0);
			next_line += LINE_SECONDS * 1000000LL;
			long long spent = now_us() - t0;
			if (spent > worst_line) worst_line = spent;
		}
		feed(&tracks[0]);
		feed(&tracks[1]);
		long long spent = now_us() - t0;
		busy += spent;
		if (spent > worst) worst = spent;
		if (spent > FRAME_US) ++slow;
		++frames;
		long long wait = t0 + FRAME_US - now_us();
		if (wait > 0) sceKernelDelayThread((SceUInt)wait);
	}
	SDL_LockAudio();
	tracks[0].active = tracks[1].active = 0;
	SDL_UnlockAudio();
	say("    music %-8s + voice %-8s %-9s: %4.1f%% CPU, worst frame %5.1f ms, line start %5.1f ms, slow frames %d/%d, underruns %d\n",
		kind_name[music_kind], kind_name[voice_kind], voice_fmt[1] == '4' ? "(48k)" : "(22k)",
		100.0 * (double)busy / (double)(now_us() - start), worst / 1000.0, worst_line / 1000.0,
		slow, frames, underruns);
}

int main(int argc, char **argv)
{
	(void)argc;
	(void)argv;
	pspDebugScreenInit();
	log_file = fopen("bench.txt", "w");
	say("3DVN PSP audio benchmark\n");
	if (SDL_Init(SDL_INIT_AUDIO) != 0) {
		say("SDL_Init: %s\n", SDL_GetError());
	}
	SDL_AudioSpec want = {0}, have;
	want.freq = OUTPUT_RATE;
	want.format = AUDIO_S16SYS;
	want.channels = 2;
	want.samples = 1024;
	want.callback = callback;
	int audio_ok = SDL_OpenAudio(&want, &have) == 0;
	say("audio: %s, %d Hz, %d samples\n", audio_ok ? "open" : SDL_GetError(), have.freq, have.samples);
	if (audio_ok) SDL_PauseAudio(0);

	say("\nTremor vs stb_vorbis, same files:\n");
	compare_decoders("music.ogg");
	compare_decoders("v48_0.ogg");
	compare_decoders("v22_0.ogg");

	static const int clocks[][3] = {{222, 222, 111}, {333, 333, 166}};
	for (int c = 0; c < 2; ++c) {
		scePowerSetClockFrequency(clocks[c][0], clocks[c][1], clocks[c][2]);
		say("\n=== CPU %d MHz (reported %d)\n", clocks[c][0], scePowerGetCpuClockFrequency());
		say("Part 1: decode speed, one stream alone (100%% = the whole CPU)\n");
		bench_decode(K_STB, "music.ogg", 20);
		bench_decode(K_TREMOR, "music.ogg", 20);
		bench_decode(K_ADPCM, "music_adpcm.wav", 20);
		bench_decode(K_STB, "v48_0.ogg", 10);
		bench_decode(K_TREMOR, "v48_0.ogg", 10);
		bench_decode(K_STB, "v22_0.ogg", 10);
		bench_decode(K_TREMOR, "v22_0.ogg", 10);
		bench_decode(K_ADPCM, "v22_0.wav", 10);
		if (!audio_ok) continue;
		say("Part 2: music and voice together, %d s each, new line every %d s\n", RUN_SECONDS, LINE_SECONDS);
		bench_together(K_STB, "music.ogg", K_STB, "v48_%d.ogg");
		bench_together(K_TREMOR, "music.ogg", K_TREMOR, "v48_%d.ogg");
		bench_together(K_TREMOR, "music.ogg", K_TREMOR, "v22_%d.ogg");
		bench_together(K_TREMOR, "music.ogg", K_ADPCM, "v22_%d.wav");
		bench_together(K_ADPCM, "music_adpcm.wav", K_ADPCM, "v22_%d.wav");
	}
	say("\ndone\n");
	if (log_file) fclose(log_file);
	SDL_CloseAudio();
	SDL_Quit();
	sceKernelExitGame();
	return 0;
}
