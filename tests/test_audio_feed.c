/* Checks source/audio.c's music streaming on a PC: the samples it queues must be exactly the
   file's samples, looping, with nothing dropped or repeated, both when audio_update() fills
   the buffers (3DS, Wii U, PC) and with the PSP's worker thread (-DVN_AUDIO_THREAD), which
   fills them a few KB at a time.
   The libctru calls audio.c makes are stubbed here: queued buffers are recorded, and
   "playback" hands them back one at a time.

     cc -O1 -Wall -DVN_SDL [-DVN_AUDIO_THREAD] -Iplatform/sdl/include -Isource \
        tests/test_audio_feed.c source/audio.c source/wav.c source/pack.c -lm -lpthread -o t
     ./t MUSIC_FILE REFERENCE.s16 TOLERANCE [LOOP_START LOOP_END RATE]
   REFERENCE.s16: one pass of the file as 16-bit little-endian samples (ffmpeg -f s16le);
   TOLERANCE: the largest sample difference allowed (0 for WAV; 2 for Ogg, whose decoders
   round differently). With loop points (frames, and the file's sample rate) the music must
   play to LOOP_END, then LOOP_START..LOOP_END over and over. tests/test_audio_feed.sh runs
   every case.
   Then, with the same file as a sound effect: it reports playing at once, it starts, a
   missing file is refused, and (with the worker) a sound stopped before it loaded never
   starts. */
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "audio.h"
#include "sdl_compat.h"

/* ---------------------------------------------------------------- libctru stubs */

static pthread_mutex_t queue_lock = PTHREAD_MUTEX_INITIALIZER;
static ndspWaveBuf *queue[64];
static int queued, frame_bytes = 4;
static volatile int sfx_adds;   /* buffers queued on the sound-effect channels */
static ndspWaveBuf *sfx_queue[64];
static int sfx_queued;
static unsigned char *recorded;
static size_t recorded_size, recorded_cap;

Result ndspInit(void) { return 0; }
void ndspExit(void) {}
void ndspSetOutputMode(int mode) { (void)mode; }
void ndspChnSetInterp(int channel, int type) { (void)channel; (void)type; }
void ndspChnSetRate(int channel, float rate) { (void)channel; (void)rate; }
static float last_mix[8];      /* each channel's last volume */
static int resets[8];          /* and how often it was reset */
void ndspChnSetMix(int channel, float mix[12]) { if (channel >= 0 && channel < 8) last_mix[channel] = mix[0]; }
bool ndspChnIsPlaying(int channel) { (void)channel; return queued > 0; }

void ndspChnSetFormat(int channel, u16 format)
{
	if (channel == 0) frame_bytes = format == NDSP_FORMAT_STEREO_PCM16 ? 4 : format == NDSP_FORMAT_MONO_PCM16 ? 2
		: format == NDSP_FORMAT_STEREO_PCM8 ? 2 : 1;
}

void ndspChnReset(int channel)
{
	pthread_mutex_lock(&queue_lock);
	if (channel >= 0 && channel < 8) ++resets[channel];
	if (channel != 0) {   /* a sound-effect channel: its buffers are done */
		for (int i = 0; i < sfx_queued; ++i) sfx_queue[i]->status = NDSP_WBUF_DONE;
		sfx_queued = 0;
		pthread_mutex_unlock(&queue_lock);
		return;
	}
	for (int i = 0; i < queued; ++i) queue[i]->status = NDSP_WBUF_DONE;
	queued = 0;
	pthread_mutex_unlock(&queue_lock);
}

void ndspChnWaveBufAdd(int channel, ndspWaveBuf *buf)
{
	if (channel != 0) {
		pthread_mutex_lock(&queue_lock);   /* sound effects: counted, played by play_one() */
		buf->status = NDSP_WBUF_QUEUED;
		if (sfx_queued < 64) sfx_queue[sfx_queued++] = buf;
		++sfx_adds;
		pthread_mutex_unlock(&queue_lock);
		return;
	}
	pthread_mutex_lock(&queue_lock);
	size_t bytes = (size_t)buf->nsamples * (size_t)frame_bytes;
	if (recorded_size + bytes > recorded_cap) {
		recorded_cap = (recorded_size + bytes) * 2;
		recorded = realloc(recorded, recorded_cap);
	}
	memcpy(recorded + recorded_size, buf->data_vaddr, bytes);
	recorded_size += bytes;
	buf->status = NDSP_WBUF_QUEUED;
	queue[queued++] = buf;
	pthread_mutex_unlock(&queue_lock);
}

/* The oldest queued buffer has played. */
static void play_one(void)
{
	pthread_mutex_lock(&queue_lock);
	if (queued > 0) {
		queue[0]->status = NDSP_WBUF_DONE;
		memmove(queue, queue + 1, sizeof(queue[0]) * (size_t)--queued);
	}
	for (int i = 0; i < sfx_queued; ++i) sfx_queue[i]->status = NDSP_WBUF_DONE;
	sfx_queued = 0;
	pthread_mutex_unlock(&queue_lock);
}

void *linearAlloc(size_t size) { return malloc(size); }
void vn_log(const char *format, ...) { (void)format; }
void linearFree(void *mem) { free(mem); }

struct VnThread { pthread_t thread; ThreadFunc entry; void *arg; };
static void *thread_start(void *data)
{
	struct VnThread *t = data;
	t->entry(t->arg);
	return NULL;
}
Thread threadCreate(ThreadFunc entry, void *arg, size_t stack_size, int prio, int core_id, bool detached)
{
	(void)stack_size; (void)prio; (void)core_id; (void)detached;
	struct VnThread *t = calloc(1, sizeof(*t));
	t->entry = entry;
	t->arg = arg;
	pthread_create(&t->thread, NULL, thread_start, t);
	return t;
}
Result threadJoin(Thread thread, u64 timeout_ns) { (void)timeout_ns; pthread_join(thread->thread, NULL); return 0; }
void threadFree(Thread thread) { free(thread); }

void LightLock_Init(LightLock *lock)
{
	pthread_mutex_t *m = malloc(sizeof(*m));
	pthread_mutex_init(m, NULL);
	*lock = m;
}
void LightLock_Lock(LightLock *lock) { pthread_mutex_lock(*lock); }
void LightLock_Unlock(LightLock *lock) { pthread_mutex_unlock(*lock); }
void svcSleepThread(s64 nanoseconds)
{
	struct timespec t = {0, (long)nanoseconds};
	nanosleep(&t, NULL);
}

/* ---------------------------------------------------------------- test */

static unsigned char *read_file(const char *path, size_t *size)
{
	FILE *f = fopen(path, "rb");
	if (f == NULL) return NULL;
	fseek(f, 0, SEEK_END);
	*size = (size_t)ftell(f);
	fseek(f, 0, SEEK_SET);
	unsigned char *data = malloc(*size);
	if (fread(data, 1, *size, f) != *size) *size = 0;
	fclose(f);
	return data;
}

int main(int argc, char **argv)
{
	if (argc != 4 && argc != 7) {
		fprintf(stderr, "usage: %s MUSIC REFERENCE.s16 TOLERANCE [LOOP_START LOOP_END RATE]\n", argv[0]);
		return 2;
	}
	long loop_start = argc == 7 ? atol(argv[4]) : 0, loop_end = argc == 7 ? atol(argv[5]) : 0;
	double rate = argc == 7 ? atof(argv[6]) : 1.0;
	size_t ref_size;
	const short *ref = (const short *)read_file(argv[2], &ref_size);
	int tolerance = atoi(argv[3]);
	if (ref == NULL || ref_size == 0) {
		fprintf(stderr, "cannot read %s\n", argv[2]);
		return 2;
	}
	audio_init();
	char err[64] = "";
	if (!audio_play_music_loop(argv[1], 0.0f, (double)loop_start / rate, (double)loop_end / rate, err, sizeof(err))) {
		fprintf(stderr, "play: %s\n", err);
		return 1;
	}
	size_t target = ref_size * 3 + 12345;   /* three loops and some */
	for (int turn = 0; recorded_size < target && turn < 2000000; ++turn) {
		play_one();
#ifdef VN_AUDIO_THREAD
		svcSleepThread(200000);
#else
		audio_update(1.0f / 60.0f);
#endif
	}
	audio_stop_music(0.0f);

	int sfx_ok = 1;
	size_t name_length = strlen(argv[1]);
	int music_only = name_length > 5 && !strcmp(argv[1] + name_length - 5, ".flac");   /* FLAC: music only */
	if (music_only) goto compare;
	if (!audio_play_sfx(argv[1], err, sizeof(err)) || !audio_sfx_playing()) {
		printf("FAIL sound: not playing straight after audio_play_sfx (%s)\n", err);
		sfx_ok = 0;
	}
	/* voice_folder: only sounds whose path holds the folder count (auto mode's voice wait) */
	if (audio_sfx_playing_from("/no-such-folder/") || !audio_sfx_playing_from(argv[1] + name_length / 2)) {
		printf("FAIL sound: audio_sfx_playing_from does not tell sounds apart by path\n");
		sfx_ok = 0;
	}
	for (int wait = 0; sfx_adds == 0 && wait < 2000; ++wait) {
		svcSleepThread(1000000);
#ifndef VN_AUDIO_THREAD
		audio_update(1.0f / 60.0f);
#endif
	}
	if (sfx_adds == 0) {
		printf("FAIL sound: never started\n");
		sfx_ok = 0;
	}
	/* effects_across_lines: the next line stops only the voice (sounds from its folder) */
	audio_stop_sfx_oneshots_from("/no-such-folder/");
	if (!audio_sfx_playing()) {
		printf("FAIL sound: stopped by audio_stop_sfx_oneshots_from for another folder\n");
		sfx_ok = 0;
	}
	audio_stop_sfx_oneshots_from(argv[1] + name_length / 2);
	if (audio_sfx_playing()) {
		printf("FAIL sound: audio_stop_sfx_oneshots_from did not stop a sound from its folder\n");
		sfx_ok = 0;
	}
	err[0] = '\0';
	if (audio_play_sfx("no/such/file.ogg", err, sizeof(err)) || strcmp(err, "audio file not found") != 0) {
		printf("FAIL sound: missing file not refused (%s)\n", err);
		sfx_ok = 0;
	}
#ifdef VN_AUDIO_THREAD
	audio_stop_sfx();
	svcSleepThread(50000000);
	int before = sfx_adds;
	audio_play_sfx(argv[1], err, sizeof(err));
	audio_stop_sfx();   /* the next line, before the voice loaded */
	svcSleepThread(300000000);
	if (sfx_adds != before || audio_sfx_playing()) {
		printf("FAIL sound: stopped before it loaded, but started anyway\n");
		sfx_ok = 0;
	}
#endif
	/* a damaged Ogg file: refused, closed once (built with AddressSanitizer, a second fclose
	   of the same FILE is reported) */
	FILE *damaged = fopen("damaged-test.ogg", "wb");
	fputs("OggS this is not really an Ogg Vorbis stream", damaged);
	fclose(damaged);
	err[0] = '\0';
	if (audio_play_music("damaged-test.ogg", 0.0f, err, sizeof(err)) || strcmp(err, "bad Ogg Vorbis file") != 0) {
		printf("FAIL damaged Ogg as music: %s\n", err);
		sfx_ok = 0;
	}
	audio_stop_sfx();
	audio_play_sfx("damaged-test.ogg", err, sizeof(err));   /* the worker refuses it later */
	for (int wait = 0; audio_sfx_playing() && wait < 2000; ++wait) svcSleepThread(1000000);
	if (audio_sfx_playing()) {
		printf("FAIL damaged Ogg as a sound: still \"playing\"\n");
		sfx_ok = 0;
	}
	remove("damaged-test.ogg");

	/* two looping sounds; one stopped by name with a fade-out: it fades and ends, the other
	   plays on at full volume (sfx stop NAME fade SECONDS) */
	audio_stop_sfx();
	const char *dot = strrchr(argv[1], '.');
	char other[64];
	snprintf(other, sizeof(other), "fade-test%s", dot ? dot : "");
	FILE *in = fopen(argv[1], "rb"), *out = fopen(other, "wb");
	for (int c; in && out && (c = fgetc(in)) != EOF;) fputc(c, out);
	if (in) fclose(in);
	if (out) fclose(out);
	audio_play_sfx_loop(argv[1], 1, 0.0f, 0.0f, err, sizeof(err));   /* slot 0: channel 1 */
	audio_play_sfx_loop(other, 1, 0.0f, 0.0f, err, sizeof(err));     /* slot 1: channel 2 */
	for (int wait = 0; wait < 300; ++wait) {   /* both loaded and started */
		svcSleepThread(1000000);
		audio_update(1.0f / 60.0f);
	}
	int a_resets = resets[1], b_resets = resets[2];
	audio_stop_sfx_fade(argv[1], 0.5f);
	for (int frame = 0; frame < 15; ++frame) audio_update(1.0f / 60.0f);   /* 0.25 s */
	if (resets[1] != a_resets || last_mix[1] < 0.4f || last_mix[1] > 0.6f || last_mix[2] < 0.99f) {
		printf("FAIL fade-out halfway: volume %.2f (want 0.5), other %.2f, stopped %d\n",
			last_mix[1], last_mix[2], resets[1] - a_resets);
		sfx_ok = 0;
	}
	for (int frame = 0; frame < 30; ++frame) audio_update(1.0f / 60.0f);   /* past 0.5 s */
	if (resets[1] == a_resets || resets[2] != b_resets || last_mix[2] < 0.99f) {
		printf("FAIL fade-out end: faded sound stopped %d, other stopped %d (volume %.2f)\n",
			resets[1] - a_resets, resets[2] - b_resets, last_mix[2]);
		sfx_ok = 0;
	}
	remove(other);

	audio_stop_sfx();
compare:
	audio_exit();

	size_t samples = recorded_size / 2, ref_samples = ref_size / 2, bad = 0, first_bad = 0;
	int worst = 0;
	const short *got = (const short *)recorded;
	int channels = frame_bytes / 2 > 0 ? frame_bytes / 2 : 1;
	long ref_frames = (long)(ref_samples / (size_t)channels);
	for (size_t i = 0; i < samples; ++i) {
		long f = (long)(i / (size_t)channels), c = (long)(i % (size_t)channels);
		long want = loop_end > 0 ? (f < loop_end ? f : loop_start + (f - loop_end) % (loop_end - loop_start))
			: f % ref_frames;
		int d = abs(got[i] - ref[(size_t)(want * channels + c)]);
		if (d > worst) worst = d;
		if (d > tolerance && bad++ == 0) first_bad = i;
	}
	int ok = samples >= ref_samples * 3 && bad == 0 && sfx_ok;
	printf("%s %s: %zu samples (%.2f loops), worst difference %d%s",
		ok ? "PASS" : "FAIL", argv[1], samples, (double)samples / (double)ref_samples, worst,
		bad ? "" : "\n");
	if (bad) printf(", %zu over %d, first at sample %zu\n", bad, tolerance, first_bad);
	return ok ? 0 : 1;
}
