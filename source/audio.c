#include "audio.h"

#include <3ds.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "pack.h"
#include "wav.h"

/* Ogg Vorbis: music and voices can be .ogg (much smaller than .wav); decoded while
   streaming with stb_vorbis (public domain, pull API on a FILE*). */
#ifdef VN_TREMOR   /* PSP: the integer-only Tremor decoder behind the same calls */
#include "vorbis_tremor.h"
#else
#define STB_VORBIS_NO_PUSHDATA_API
#define STB_VORBIS_MAX_CHANNELS 2
#include "stb_vorbis.h"
#endif

#ifdef VN_FLAC   /* dr_flac (public domain / MIT-0), third_party/dr_libs */
#define DR_FLAC_IMPLEMENTATION
#define DR_FLAC_NO_STDIO
#define DR_FLAC_NO_OGG
#define DR_FLAC_NO_WCHAR
#include "../third_party/dr_libs/dr_flac.h"
#endif

#define MUSIC_CHANNEL 0
#define SFX_FIRST 1
#define SFX_SLOTS 4
#define STREAM_BUFFERS 4
#define STREAM_BYTES (32 * 1024)
#define MAX_SFX_BYTES (4 * 1024 * 1024)   /* decoded size */
#define SFX_STREAM_BUFFERS 2
#define SFX_STREAM_BYTES (16 * 1024)

/* VN_AUDIO_THREAD (PSP): decoding runs on a low-priority worker thread instead of in
   audio_update(), so it never delays a frame. Refilling a 32 KB music buffer in one go took
   longer than a frame on the PSP (tests/psp/audio_bench.c), so the worker refills sounds and
   music in DECODE_STEP_BYTES pieces and lets the main thread in between. Every public function holds
   audio_lock; the worker holds it for one step at a time. */
#ifdef VN_AUDIO_THREAD
#define DECODE_STEP_BYTES (4 * 1024)
static LightLock audio_lock;
static Thread audio_thread;
static volatile int audio_thread_run;
#define AUDIO_LOCK() LightLock_Lock(&audio_lock)
#define AUDIO_UNLOCK() LightLock_Unlock(&audio_lock)
/* Starting a sound means reading its file and opening its decoder (40-80 ms on the PSP, a
   visible hitch at every line). With the worker, audio_play_sfx() only checks that the file
   exists and leaves a request; the worker loads it without the lock and starts it.
   audio_stop_sfx() drops waiting requests and any load still under way (sfx_generation). */
typedef struct {
	char path[512];
	int loop;
	float loop_start, loop_end;
} SfxRequest;
static SfxRequest requests[4];
static int request_count;
static int sfx_generation;
static int loading, loading_loop;   /* the worker is loading a request */
static char loading_path[512];
#else
#define AUDIO_LOCK() ((void)0)
#define AUDIO_UNLOCK() ((void)0)
#endif

typedef struct {
	int active;
	FILE *file;
	stb_vorbis *vorbis;   /* set for .ogg music (then file is owned by the decoder) */
#ifdef VN_FLAC
	drflac *flac;         /* set for .flac music (file stays ours) */
#endif
	long loop_start, loop_end;   /* frames: at loop_end (0 = end of file) go on from loop_start */
	long frame_pos;              /* the next frame the decoder gives */
	WavInfo info;
	void *memory;
	ndspWaveBuf buffers[STREAM_BUFFERS];
	long position;
	unsigned char *block;          /* ADPCM: one compressed block ... */
	short *decoded;                /* ... and its decoded frames */
	int decoded_frames, decoded_used;
	int adpcm_skip;                /* frames of the next block before the loop start */
	float volume, target, rate;
	int stopping;
	int filling;                   /* 1 + the buffer being filled across calls, 0 for none */
	size_t fill_bytes;             /* bytes already in it */
} Music;

typedef struct {
	void *memory;
	ndspWaveBuf buffer;            /* WAV: the whole sound in one buffer */
	stb_vorbis *vorbis;            /* Ogg: streamed through two small buffers */
	ndspWaveBuf buffers[SFX_STREAM_BUFFERS];
	int channels, finished;
	int voice;                     /* from audio/v/: follows the voice volume */
	unsigned char *ogg_data;       /* Ogg file decoded from memory */
	/* Looping: plays to loop_end (0 = end of file), then continues at loop_start (frames).
	   Ogg loops seek the decoder; WAV loops stream from the decoded pcm. */
	int loop;
	long loop_start, loop_end, position;
	u8 *pcm;                       /* decoded WAV (linear memory) for a looping WAV */
	long pcm_frames;
	int frame_bytes;
	int filling;                   /* 1 + the buffer being filled across calls, 0 for none */
	int fill_frames;               /* frames already in it */
	char path[256];                /* the file it plays (audio_stop_sfx_fade by name) */
	float gain, fade_rate;         /* fading out: gain falls by fade_rate a second to 0 */
} Sfx;
static const Sfx *voice_owner;     /* the slot of the voice whose loudness is recorded */

static int ready;
static float master_gain = 1.0f, music_gain = 1.0f, voice_gain = 1.0f;
static Music music;
static Sfx sfx[SFX_SLOTS];
static int next_sfx;

/* WAV PCM data is little-endian; the mixer reads native samples (big-endian on Wii U). */
static void pcm16_to_native(void *data, size_t bytes)
{
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
	unsigned char *p = data;
	for (size_t i = 0; i + 1 < bytes; i += 2) {
		unsigned char t = p[i];
		p[i] = p[i + 1];
		p[i + 1] = t;
	}
#else
	(void)data;
	(void)bytes;
#endif
}

static u16 ndsp_format(const WavInfo *info)
{
	if (info->channels == 1) {
		return info->bits == 8 ? NDSP_FORMAT_MONO_PCM8 : NDSP_FORMAT_MONO_PCM16;
	}
	return info->bits == 8 ? NDSP_FORMAT_STEREO_PCM8 : NDSP_FORMAT_STEREO_PCM16;
}

static void set_volume(int channel, float volume)
{
	float mix[12] = {0};
	mix[0] = volume;
	mix[1] = volume;
	ndspChnSetMix(channel, mix);
}

static float music_level(void)
{
	return music.volume * master_gain * music_gain;
}

static float sfx_level(int voice)
{
	return master_gain * (voice ? voice_gain : 1.0f);
}

static float sfx_slot_level(const Sfx *slot);

void audio_set_volumes(float master, float music_volume, float voice)
{
	AUDIO_LOCK();
	master_gain = master;
	music_gain = music_volume;
	voice_gain = voice;
	if (ready) {
		if (music.active) set_volume(MUSIC_CHANNEL, music_level());
		for (int index = 0; index < SFX_SLOTS; ++index) {
			set_volume(SFX_FIRST + index, sfx_slot_level(&sfx[index]));
		}
	}
	AUDIO_UNLOCK();
}

static int is_voice_path(const char *path)
{
	return strstr(path, "/audio/v/") != NULL || strncmp(path, "audio/v/", 8) == 0;
}

#ifdef VN_AUDIO_THREAD
static void audio_worker(void *arg);
#endif

void audio_init(void)
{
	ready = R_SUCCEEDED(ndspInit());
	if (ready) {
		ndspSetOutputMode(NDSP_OUTPUT_STEREO);
	}
#ifdef VN_AUDIO_THREAD
	if (ready) {
		LightLock_Init(&audio_lock);
		audio_thread_run = 1;
		audio_thread = threadCreate(audio_worker, NULL, 64 * 1024, 0x31, -2, false);
		if (audio_thread == NULL) audio_thread_run = 0;   /* then audio_update() decodes */
	}
#endif
}

int audio_available(void)
{
	return ready;
}

static void close_music(void)
{
	if (!music.active) {
		return;
	}
	ndspChnReset(MUSIC_CHANNEL);
#ifdef VN_FLAC
	if (music.flac != NULL) drflac_close(music.flac);
#endif
	if (music.vorbis != NULL) {
		stb_vorbis_close(music.vorbis);
	} else if (music.file != NULL) {
		fclose(music.file);
	}
	linearFree(music.memory);
	free(music.block);
	free(music.decoded);
	memset(&music, 0, sizeof(music));
}

static void sfx_release(Sfx *slot)
{
	if (slot == voice_owner) voice_owner = NULL;   /* its voice is over: the mouths close */
	if (slot->vorbis != NULL) {
		stb_vorbis_close(slot->vorbis);
	}
	free(slot->ogg_data);
	if (slot->pcm != NULL) {
		linearFree(slot->pcm);
	}
	if (slot->memory != NULL) {
		linearFree(slot->memory);
	}
	memset(slot, 0, sizeof(*slot));
}

static void stop_sfx(void)
{
#ifdef VN_AUDIO_THREAD
	request_count = 0;
	++sfx_generation;
	loading = 0;
#endif
	for (int index = 0; index < SFX_SLOTS; ++index) {
		ndspChnReset(SFX_FIRST + index);
		sfx_release(&sfx[index]);
	}
	next_sfx = 0;
}

/* Stops the sounds that are not loops (a line's voice, one-shot effects); looping ambience
   (cicadas, rain: "sfx NAME loop") keeps playing until "sfx stop". */
void audio_stop_sfx_oneshots(void)
{
	audio_stop_sfx_oneshots_from(NULL);
}

/* The same, only those whose file path contains `part` (NULL: all): a line's voice, its
   effects playing on (a game's effects_across_lines). */
void audio_stop_sfx_oneshots_from(const char *part)
{
	if (!ready) {
		return;
	}
	AUDIO_LOCK();
#ifdef VN_AUDIO_THREAD
	int kept = 0;
	for (int r = 0; r < request_count; ++r) {
		if (requests[r].loop || (part != NULL && !strstr(requests[r].path, part))) requests[kept++] = requests[r];
	}
	request_count = kept;
	if (loading && !loading_loop && (part == NULL || strstr(loading_path, part))) {
		++sfx_generation;   /* the voice being loaded is dropped when it arrives */
		loading = 0;
	}
#endif
	for (int index = 0; index < SFX_SLOTS; ++index) {
		if (sfx[index].loop || sfx[index].memory == NULL) continue;
		if (part != NULL && !strstr(sfx[index].path, part)) continue;
		ndspChnReset(SFX_FIRST + index);
		sfx_release(&sfx[index]);
	}
	AUDIO_UNLOCK();
}

void audio_stop_sfx(void)
{
	if (!ready) {
		return;
	}
	AUDIO_LOCK();
	stop_sfx();
	AUDIO_UNLOCK();
}

/* Stops the sounds playing `path` (NULL: every sound), fading them out over `seconds` (0: at
   once); the others play on undisturbed. */
void audio_stop_sfx_fade(const char *path, float seconds)
{
	if (!ready) {
		return;
	}
	if (path == NULL && seconds <= 0.0f) {
		audio_stop_sfx();
		return;
	}
	AUDIO_LOCK();
#ifdef VN_AUDIO_THREAD
	int kept = 0;
	for (int r = 0; r < request_count; ++r) {
		if (path != NULL && strcmp(requests[r].path, path) != 0) requests[kept++] = requests[r];
	}
	request_count = kept;
	if (path == NULL && loading) {
		++sfx_generation;
		loading = 0;
	}
#endif
	for (int index = 0; index < SFX_SLOTS; ++index) {
		Sfx *slot = &sfx[index];
		if (slot->memory == NULL || (path != NULL && strcmp(slot->path, path) != 0)) continue;
		if (seconds <= 0.0f) {
			ndspChnReset(SFX_FIRST + index);
			sfx_release(slot);
		} else {
			if (slot->fade_rate <= 0.0f) slot->gain = 1.0f;
			slot->fade_rate = 1.0f / seconds;
		}
	}
	AUDIO_UNLOCK();
}

/* a sound's level: the volumes, and its fade-out */
static float sfx_slot_level(const Sfx *slot)
{
	return sfx_level(slot->voice) * (slot->fade_rate > 0.0f ? slot->gain : 1.0f);
}

static void fade_sfx(float dt)
{
	for (int index = 0; index < SFX_SLOTS; ++index) {
		Sfx *slot = &sfx[index];
		if (slot->memory == NULL || slot->fade_rate <= 0.0f) continue;
		slot->gain -= slot->fade_rate * dt;
		if (slot->gain <= 0.0f) {
			ndspChnReset(SFX_FIRST + index);
			sfx_release(slot);
		} else {
			set_volume(SFX_FIRST + index, sfx_slot_level(slot));
		}
	}
}

/* A one-shot sound playing (or about to); `part`: only those whose file path contains it. */
static int sfx_playing(const char *part)
{
#ifdef VN_AUDIO_THREAD
	if (loading && !loading_loop && (part == NULL || strstr(loading_path, part))) return 1;   /* about to start */
	for (int r = 0; r < request_count; ++r) {
		if (!requests[r].loop && (part == NULL || strstr(requests[r].path, part))) return 1;
	}
#endif
	for (int index = 0; index < SFX_SLOTS; ++index) {
		/* The buffer is QUEUED as soon as it is added, before the DSP reports the channel as playing. */
		const Sfx *slot = &sfx[index];
		if (slot->memory == NULL || slot->loop) continue;   /* loops (ambience) never "end" */
		if (part != NULL && !strstr(slot->path, part)) continue;
		if (slot->vorbis != NULL) {
			if (!slot->finished) return 1;
			for (int b = 0; b < SFX_STREAM_BUFFERS; ++b) {
				u8 status = slot->buffers[b].status;
				if (status == NDSP_WBUF_QUEUED || status == NDSP_WBUF_PLAYING) return 1;
			}
			continue;
		}
		u8 status = slot->buffer.status;
		if (status == NDSP_WBUF_QUEUED || status == NDSP_WBUF_PLAYING) {
			return 1;
		}
	}
	return 0;
}

/* A voice's loudness every `step_ms` (0-255, the loudest step 255), for moving mouths.
   Ogg Vorbis only; returns how many steps were measured (0: none). */
int audio_envelope(const char *path, unsigned char *levels, int max, int step_ms)
{
	int error = 0;
	stb_vorbis *vorbis = stb_vorbis_open_filename(path, &error, NULL);
	if (vorbis == NULL) return 0;
	stb_vorbis_info info = stb_vorbis_get_info(vorbis);
	int step = (int)((long)info.sample_rate * step_ms / 1000);
	if (step < 1) step = 1;
	static short buffer[2 * 4096];
	int count = 0, in_step = 0, peak = 0, loudest = 1;
	int raw[1024];
	if (max > 1024) max = 1024;
	for (;;) {
		int frames = stb_vorbis_get_samples_short_interleaved(vorbis, 2, buffer, 2 * 4096);
		if (frames <= 0) break;
		for (int i = 0; i < frames && count < max; ++i) {
			int v = abs(buffer[2 * i]) + abs(buffer[2 * i + 1]);
			if (v > peak) peak = v;
			if (++in_step >= step) {
				raw[count++] = peak;
				if (peak > loudest) loudest = peak;
				peak = in_step = 0;
			}
		}
		if (count >= max) break;
	}
	stb_vorbis_close(vorbis);
	for (int i = 0; i < count; ++i) levels[i] = (unsigned char)(raw[i] * 255 / loudest);
	return count;
}

int audio_sfx_playing(void)
{
	if (!ready) {
		return 0;
	}
	AUDIO_LOCK();
	int playing = sfx_playing(NULL);
	AUDIO_UNLOCK();
	return playing;
}

int audio_sfx_playing_from(const char *part)
{
	if (!ready) {
		return 0;
	}
	AUDIO_LOCK();
	int playing = sfx_playing(part);
	AUDIO_UNLOCK();
	return playing;
}

void audio_exit(void)
{
	if (!ready) {
		return;
	}
#ifdef VN_AUDIO_THREAD
	if (audio_thread != NULL) {
		audio_thread_run = 0;
		threadJoin(audio_thread, (u64)-1);
		threadFree(audio_thread);
		audio_thread = NULL;
	}
#endif
	close_music();
	stop_sfx();
	ndspExit();
	ready = 0;
}

static void say(char *err, int size, const char *text)
{
	if (err != NULL && size > 0) {
		snprintf(err, (size_t)size, "%s", text);
	}
}

/* Decodes up to `frames` frames of music into `out` (16-bit native, or 8-bit made signed);
   returns how many, 0 at the end of the file. */
static long music_decode(u8 *out, long frames)
{
	size_t frame = (size_t)music.info.frame_size;
#ifdef VN_FLAC
	if (music.flac != NULL) return (long)drflac_read_pcm_frames_s16(music.flac, (drflac_uint64)frames, (drflac_int16 *)out);
#endif
	if (music.vorbis != NULL) {
		int got = stb_vorbis_get_samples_short_interleaved(music.vorbis, music.info.channels, (short *)out,
			(int)(frames * music.info.channels));
		return got > 0 ? got : 0;
	}
	if (music.info.adpcm) {
		long done = 0;
		while (done < frames) {
			if (music.decoded_used >= music.decoded_frames) {
				if (music.position >= music.info.data_size) break;   /* the end */
				long left = music.info.data_size - music.position;
				size_t size = left < music.info.block_align ? (size_t)left : (size_t)music.info.block_align;
				fseek(music.file, music.info.data_offset + music.position, SEEK_SET);
				size_t got = fread(music.block, 1, size, music.file);
				music.position += (long)size;
				music.decoded_frames = wav_adpcm_block(&music.info, music.block, got, music.decoded);
				music.decoded_used = music.adpcm_skip < music.decoded_frames ? music.adpcm_skip : 0;
				music.adpcm_skip = 0;
				if (music.decoded_frames <= 0) break;   /* undecodable: treated as the end */
			}
			long have = music.decoded_frames - music.decoded_used;
			long take = frames - done < have ? frames - done : have;
			memcpy(out + (size_t)done * frame, music.decoded + (size_t)music.decoded_used * music.info.channels,
				(size_t)take * frame);
			music.decoded_used += (int)take;
			done += take;
		}
		return done;
	}
	long left = (music.info.data_size - music.position) / (long)frame;   /* plain PCM */
	if (left <= 0) return 0;
	if (frames > left) frames = left;
	fseek(music.file, music.info.data_offset + music.position, SEEK_SET);
	size_t got = fread(out, frame, (size_t)frames, music.file);
	music.position += (long)(got * frame);
	if (music.info.bits == 8) {
		for (size_t byte = 0; byte < got * frame; ++byte) out[byte] = (u8)(out[byte] - 128);
	} else {
		pcm16_to_native(out, got * frame);
	}
	return (long)got;
}

/* Puts the music decoder at frame `at` (the loop start, or 0). */
static int music_seek(long at)
{
	music.frame_pos = at;
#ifdef VN_FLAC
	if (music.flac != NULL) return drflac_seek_to_pcm_frame(music.flac, (drflac_uint64)at) ? 1 : 0;
#endif
	if (music.vorbis != NULL) {
		if (at == 0) return stb_vorbis_seek_start(music.vorbis) ? 1 : 0;
		return stb_vorbis_seek(music.vorbis, (unsigned)at) ? 1 : 0;
	}
	if (music.info.adpcm) {
		long per_block = music.info.samples_per_block > 0 ? music.info.samples_per_block : 1;
		music.position = (at / per_block) * music.info.block_align;
		music.adpcm_skip = (int)(at % per_block);
		music.decoded_used = music.decoded_frames = 0;
		return 1;
	}
	music.position = at * music.info.frame_size;
	return 1;
}

/* Fills finished buffers, wrapping to the start of the data to loop, decoding at most about
   `budget` bytes (a buffer left part-filled is continued by the next call). Returns the
   bytes decoded. */
static size_t feed_music_some(size_t budget)
{
	size_t total = 0;
	int queued = 0;   /* at most every buffer once a call, as before */
	while (total < budget && queued < STREAM_BUFFERS) {
		int index = music.filling - 1;
		if (index < 0) {
			for (int i = 0; i < STREAM_BUFFERS; ++i) {
				u8 status = music.buffers[i].status;
				if (status == NDSP_WBUF_DONE || status == NDSP_WBUF_FREE) {
					index = i;
					break;
				}
			}
			if (index < 0) break;   /* every buffer is queued */
			music.filling = index + 1;
			music.fill_bytes = 0;
		}
		ndspWaveBuf *buffer = &music.buffers[index];
		u8 *target = (u8 *)music.memory + (size_t)index * STREAM_BYTES;
		size_t frame = (size_t)music.info.frame_size;
		size_t want = STREAM_BYTES - STREAM_BYTES % frame;
		size_t start = music.fill_bytes, filled = start;
		size_t limit = want;   /* this call stops at limit; the buffer is queued at want */
		if (budget - total < want - start) {
			limit = start + (budget - total) - (budget - total) % frame;
			if (limit == start) break;
		}
		int empty = 0;   /* passes without a frame: an empty or broken file gives up */
		while (filled < limit && empty < 2) {
			if (music.loop_end > 0 && music.frame_pos >= music.loop_end) {
				if (!music_seek(music.loop_start)) break;   /* the loop point */
				continue;
			}
			long room = (long)((limit - filled) / frame);
			if (music.loop_end > 0 && room > music.loop_end - music.frame_pos) room = music.loop_end - music.frame_pos;
			long got = music_decode(target + filled, room);
			if (got <= 0) {   /* the end of the file: on from loop_start (0 without loop points) */
				++empty;
				if (!music_seek(music.loop_start)) break;
				continue;
			}
			empty = 0;
			music.frame_pos += got;
			filled += (size_t)got * frame;
		}
		total += filled - start;
		music.fill_bytes = filled;
		if (filled == limit && filled < want) {
			continue;   /* the budget ran out mid-buffer: the next call continues it */
		}
		music.filling = 0;   /* full, or the data gave out (an empty or broken file) */
		if (filled == 0) {
			break;
		}
		memset(buffer, 0, sizeof(*buffer));
		buffer->data_vaddr = target;
		buffer->nsamples = (u32)(filled / (size_t)music.info.frame_size);
		DSP_FlushDataCache(target, filled);
		ndspChnWaveBufAdd(MUSIC_CHANNEL, buffer);
		++queued;
	}
	return total;
}

/* Fills every finished buffer completely (all platforms but VN_AUDIO_THREAD's worker). */
static void feed_music(void)
{
	feed_music_some((size_t)-1);
}

/* If `file` is Ogg Vorbis, opens a decoder (which then owns the file) and fills `info` as
   16-bit PCM. Returns 1 for Ogg, 0 for not Ogg (file rewound), -1 on a broken Ogg file. */
static void ogg_info(stb_vorbis *vorbis, WavInfo *info)
{
	stb_vorbis_info v = stb_vorbis_get_info(vorbis);
	memset(info, 0, sizeof(*info));
	info->channels = v.channels > 2 ? 2 : v.channels;
	info->bits = 16;
	info->rate = (int)v.sample_rate;
	info->frame_size = 2 * info->channels;
}

static int open_ogg(FILE *file, stb_vorbis **out, WavInfo *info, char *err, int err_size)
{
	char magic[4];
	*out = NULL;
	if (fread(magic, 1, 4, file) != 4 || memcmp(magic, "OggS", 4) != 0) {
		fseek(file, 0, SEEK_SET);
		return 0;
	}
	fseek(file, 0, SEEK_SET);
	int error = 0;
	stb_vorbis *vorbis = stb_vorbis_open_file(file, 1, &error, NULL);
	if (vorbis == NULL) {   /* the decoder has closed the file (close_on_free) */
		say(err, err_size, "bad Ogg Vorbis file");
		return -1;
	}
	ogg_info(vorbis, info);
	*out = vorbis;
	return 1;
}

#ifdef VN_FLAC
static size_t flac_read(void *file, void *out, size_t bytes) { return fread(out, 1, bytes, (FILE *)file); }
static drflac_bool32 flac_seek(void *file, int offset, drflac_seek_origin origin)
{
	int whence = origin == DRFLAC_SEEK_CUR ? SEEK_CUR : origin == DRFLAC_SEEK_END ? SEEK_END : SEEK_SET;
	return fseek((FILE *)file, offset, whence) == 0;
}
static drflac_bool32 flac_tell(void *file, drflac_int64 *at)
{
	long where = ftell((FILE *)file);
	*at = where;
	return where >= 0;
}

/* If `file` is FLAC, opens a decoder (the file stays ours) and fills `info` as 16-bit PCM.
   Returns 1 for FLAC, 0 for not FLAC (file rewound), -1 on a FLAC file it cannot play. */
static int open_flac(FILE *file, drflac **out, WavInfo *info, char *err, int err_size)
{
	char magic[4];
	*out = NULL;
	if (fread(magic, 1, 4, file) != 4 || memcmp(magic, "fLaC", 4) != 0) {
		fseek(file, 0, SEEK_SET);
		return 0;
	}
	fseek(file, 0, SEEK_SET);
	drflac *flac = drflac_open(flac_read, flac_seek, flac_tell, file, NULL);
	if (flac == NULL || flac->channels < 1 || flac->channels > 2) {
		if (flac != NULL) drflac_close(flac);
		say(err, err_size, flac == NULL ? "bad FLAC file" : "FLAC: only mono or stereo");
		return -1;
	}
	memset(info, 0, sizeof(*info));
	info->channels = flac->channels;
	info->bits = 16;
	info->rate = (int)flac->sampleRate;
	info->frame_size = 2 * info->channels;
	*out = flac;
	return 1;
}
#endif

static int play_music(const char *path, float fade_seconds, double loop_start, double loop_end,
	char *err, int err_size)
{
	if (!ready) {
		say(err, err_size, "no audio (dspfirm.cdc missing?)");
		return 0;
	}
	FILE *file = vn_fopen(path, "rb");
	if (file == NULL) {
		say(err, err_size, "audio file not found");
		return 0;
	}
	WavInfo info;
	stb_vorbis *vorbis = NULL;
	int is_flac = 0;
#ifdef VN_FLAC
	drflac *flac = NULL;
	is_flac = open_flac(file, &flac, &info, err, err_size);
	if (is_flac < 0) {
		fclose(file);
		return 0;
	}
#endif
	if (!is_flac && open_ogg(file, &vorbis, &info, err, err_size) < 0) {
		return 0;
	}
	char reason[64];
	if (!is_flac && vorbis == NULL && !wav_open_info(file, &info, reason, sizeof(reason))) {
		fclose(file);
		say(err, err_size, reason);
		return 0;
	}
	void *memory = linearAlloc((size_t)STREAM_BUFFERS * STREAM_BYTES);
	unsigned char *block = NULL;
	short *decoded = NULL;
	if (memory != NULL && vorbis == NULL && info.adpcm) {
		block = malloc((size_t)info.block_align);
		decoded = malloc((size_t)info.samples_per_block * (size_t)info.frame_size);
	}
	if (memory == NULL || (vorbis == NULL && info.adpcm && (block == NULL || decoded == NULL))) {
		if (memory != NULL) linearFree(memory);
		free(block);
		free(decoded);
#ifdef VN_FLAC
		if (flac != NULL) drflac_close(flac);
#endif
		if (vorbis != NULL) stb_vorbis_close(vorbis); else fclose(file);
		say(err, err_size, "out of audio memory");
		return 0;
	}

	close_music();
	music.block = block;
	music.decoded = decoded;
	music.decoded_frames = music.decoded_used = 0;
	music.active = 1;
	music.file = file;
	music.vorbis = vorbis;
#ifdef VN_FLAC
	music.flac = flac;
#endif
	music.info = info;
	/* loop points, in frames; an end past the file is the file's end */
	music.loop_start = loop_start > 0.0 ? (long)(loop_start * info.rate + 0.5) : 0;
	music.loop_end = loop_end > 0.0 ? (long)(loop_end * info.rate + 0.5) : 0;
	if (music.loop_end > 0 && music.loop_end <= music.loop_start) music.loop_end = music.loop_start = 0;
	music.frame_pos = 0;
	music.memory = memory;
	music.target = 1.0f;
	music.volume = fade_seconds > 0.0f ? 0.0f : 1.0f;
	music.rate = fade_seconds > 0.0f ? 1.0f / fade_seconds : 0.0f;

	ndspChnReset(MUSIC_CHANNEL);
	ndspChnSetInterp(MUSIC_CHANNEL, NDSP_INTERP_LINEAR);
	ndspChnSetRate(MUSIC_CHANNEL, (float)info.rate);
	ndspChnSetFormat(MUSIC_CHANNEL, ndsp_format(&info));
	set_volume(MUSIC_CHANNEL, music_level());
#ifdef VN_AUDIO_THREAD
	if (!audio_thread_run)   /* otherwise the worker fills the buffers, a piece at a time */
#endif
	feed_music();
	return 1;
}

int audio_play_music(const char *path, float fade_seconds, char *err, int err_size)
{
	return audio_play_music_loop(path, fade_seconds, 0.0, 0.0, err, err_size);
}

int audio_play_music_loop(const char *path, float fade_seconds, double loop_start, double loop_end,
	char *err, int err_size)
{
	AUDIO_LOCK();
	int ok = play_music(path, fade_seconds, loop_start, loop_end, err, err_size);
	AUDIO_UNLOCK();
	return ok;
}

void audio_stop_music(float fade_seconds)
{
	AUDIO_LOCK();
	if (!music.active) {
		/* nothing playing */
	} else if (fade_seconds <= 0.0f) {
		close_music();
	} else {
		music.target = 0.0f;
		music.stopping = 1;
		music.rate = music.volume > 0.0f ? music.volume / fade_seconds : 1.0f;
	}
	AUDIO_UNLOCK();
}

/* Refills an Ogg sound effect's finished buffers; marks it finished at the end of the file. */
/* The newest voice's loudness every 50 ms (its peak sample), recorded as its Ogg is decoded
   (ahead of playback) for the mouths: audio_voice_level. Decoding the whole file up front
   took seconds on the Wii U. */
#define VOICE_STEPS 1024
static unsigned short voice_peaks[VOICE_STEPS];
static int voice_steps, voice_step_frames = 1, voice_acc, voice_acc_frames, voice_max = 1;

static void voice_record(const short *samples, int frames, int channels)
{
	for (int f = 0; f < frames; ++f) {
		for (int c = 0; c < channels; ++c) {
			int v = samples[f * channels + c];
			if (v < 0) v = -v;
			if (v > voice_acc) voice_acc = v;
		}
		if (++voice_acc_frames >= voice_step_frames) {
			if (voice_steps < VOICE_STEPS) voice_peaks[voice_steps++] = (unsigned short)voice_acc;
			if (voice_acc > voice_max) voice_max = voice_acc;
			voice_acc = voice_acc_frames = 0;
		}
	}
}

int audio_voice_level(unsigned ms)
{
	if (!ready) return -1;
	AUDIO_LOCK();
	unsigned step = ms / 50u;
	int level = voice_owner != NULL && step < (unsigned)voice_steps ? voice_peaks[step] * 255 / voice_max : -1;
	AUDIO_UNLOCK();
	return level;
}

/* Fills `target` with up to `max_frames` frames of a streamed sound, wrapping at the loop end. */
static int sfx_frames(Sfx *slot, u8 *target, int max_frames)
{
	int filled = 0, restarts = 0;
	while (filled < max_frames) {
		int want = max_frames - filled;
		long end = slot->loop && slot->loop_end > slot->loop_start ? slot->loop_end
			: slot->pcm != NULL ? slot->pcm_frames : -1;
		if (end >= 0 && slot->position >= end) want = 0;
		else if (end >= 0 && want > end - slot->position) want = (int)(end - slot->position);
		int got = 0;
		if (want > 0 && slot->pcm != NULL) {
			memcpy(target + (size_t)filled * slot->frame_bytes, slot->pcm + (size_t)slot->position * slot->frame_bytes,
				(size_t)want * slot->frame_bytes);
			got = want;
		} else if (want > 0) {
			got = stb_vorbis_get_samples_short_interleaved(slot->vorbis, slot->channels,
				(short *)(target + (size_t)filled * slot->frame_bytes), want * slot->channels);
		}
		if (got > 0) {
			if (slot == voice_owner && slot->pcm == NULL)
				voice_record((const short *)(target + (size_t)filled * slot->frame_bytes), got, slot->channels);
			filled += got;
			slot->position += got;
			restarts = 0;
			continue;
		}
		if (!slot->loop || ++restarts > 2) break;   /* end of a one-shot sound (or nothing to loop) */
		long start = slot->loop_end > slot->loop_start ? slot->loop_start : 0;
		if (slot->vorbis != NULL && !stb_vorbis_seek(slot->vorbis, (unsigned)start)) {
			stb_vorbis_seek_start(slot->vorbis);
			start = 0;
		}
		slot->position = start;
	}
	return filled;
}

/* Refills a streamed sound's finished buffers, decoding at most about `budget` bytes (a
   buffer left part-filled is continued by the next call); marks it finished at the end of
   the sound. Returns the bytes decoded. */
static size_t feed_sfx_some(Sfx *slot, int channel, size_t budget)
{
	size_t total = 0;
	int queued = 0;
	while (!slot->finished && total < budget && queued < SFX_STREAM_BUFFERS) {
		int index = slot->filling - 1;
		if (index < 0) {
			for (int i = 0; i < SFX_STREAM_BUFFERS; ++i) {
				u8 status = slot->buffers[i].status;
				if (status == NDSP_WBUF_DONE || status == NDSP_WBUF_FREE) {
					index = i;
					break;
				}
			}
			if (index < 0) break;
			slot->filling = index + 1;
			slot->fill_frames = 0;
		}
		ndspWaveBuf *buffer = &slot->buffers[index];
		u8 *target = (u8 *)slot->memory + (size_t)index * SFX_STREAM_BYTES;
		int want = SFX_STREAM_BYTES / slot->frame_bytes, start = slot->fill_frames, limit = want;
		if (budget - total < (size_t)(want - start) * (size_t)slot->frame_bytes) {
			limit = start + (int)((budget - total) / (size_t)slot->frame_bytes);
			if (limit == start) break;
		}
		int got = sfx_frames(slot, target + (size_t)start * slot->frame_bytes, limit - start);
		total += (size_t)got * (size_t)slot->frame_bytes;
		slot->fill_frames = start + got;
		if (got == limit - start && limit < want) {
			continue;   /* the budget ran out mid-buffer */
		}
		slot->filling = 0;
		int frames = slot->fill_frames;
		if (frames <= 0) {
			slot->finished = 1;
			break;
		}
		memset(buffer, 0, sizeof(*buffer));
		buffer->data_vaddr = target;
		buffer->nsamples = (u32)frames;
		DSP_FlushDataCache(target, (u32)frames * (u32)slot->frame_bytes);
		ndspChnWaveBufAdd(channel, buffer);
		++queued;
	}
	return total;
}

static void feed_sfx(Sfx *slot, int channel)
{
	feed_sfx_some(slot, channel, (size_t)-1);
}

/* A new sound's first buffers: filled now, or by the worker thread when there is one. */
static void feed_sfx_now(Sfx *slot, int channel)
{
#ifdef VN_AUDIO_THREAD
	if (audio_thread_run) return;
#endif
	feed_sfx(slot, channel);
}

/* The next sound-effect slot, skipping slots held by a running loop (ambience keeps
   playing while voices and other sounds come and go), unless every slot loops. */
static int take_sfx_slot(void)
{
	for (int i = 0; i < SFX_SLOTS; ++i) {
		int index = (next_sfx + i) % SFX_SLOTS;
		if (!(sfx[index].loop && sfx[index].memory != NULL)) {
			next_sfx = (index + 1) % SFX_SLOTS;
			return index;
		}
	}
	int index = next_sfx;
	next_sfx = (next_sfx + 1) % SFX_SLOTS;
	return index;
}

int audio_play_sfx(const char *path, char *err, int err_size)
{
	return audio_play_sfx_loop(path, 0, 0.0f, 0.0f, err, err_size);
}

/* A sound read and ready to start: everything a slot needs, made without touching the
   playing sounds, so the VN_AUDIO_THREAD worker can do the slow part (reading the file,
   opening the decoder, decoding a WAV) without holding audio_lock. */
typedef struct {
	Sfx sfx;
	WavInfo info;
	int queue_whole;   /* a one-shot WAV: sfx.buffer is queued as it is */
} SfxLoad;

static int load_sfx(const char *path, int loop, float loop_start, float loop_end, SfxLoad *out,
	char *err, int err_size)
{
	memset(out, 0, sizeof(*out));
	Sfx *slot = &out->sfx;
	snprintf(slot->path, sizeof(slot->path), "%s", path);
	/* Read the whole file at once (one read from the archive; streaming it took many small
	   SD reads on Wii U): Ogg is decoded from memory, WAV is parsed through fmemopen. */
	size_t whole_size = 0;
	int handled = 0;
	unsigned char *whole = vn_read_whole(path, &whole_size, &handled);
	if (handled && whole == NULL) {
		say(err, err_size, "audio file not found");
		return 0;
	}
	WavInfo info;
	stb_vorbis *vorbis = NULL;
	int ogg;
	FILE *file = NULL;
	if (whole != NULL && whole_size >= 4 && memcmp(whole, "OggS", 4) == 0) {
		int error = 0;
		vorbis = stb_vorbis_open_memory(whole, (int)whole_size, &error, NULL);
		if (vorbis == NULL) {
			free(whole);
			say(err, err_size, "bad Ogg Vorbis file");
			return 0;
		}
		ogg_info(vorbis, &info);
		ogg = 1;
	} else {
		file = whole != NULL ? fmemopen(whole, whole_size, "rb") : vn_fopen(path, "rb");
		if (file == NULL) {
			free(whole);
			say(err, err_size, "audio file not found");
			return 0;
		}
		ogg = open_ogg(file, &vorbis, &info, err, err_size);
		if (ogg < 0) {
			free(whole);
			return 0;
		}
	}
	out->info = info;
	slot->voice = is_voice_path(path);
	if (ogg) {
		void *buffers = linearAlloc((size_t)SFX_STREAM_BUFFERS * SFX_STREAM_BYTES);
		if (buffers == NULL) {
			stb_vorbis_close(vorbis);
			free(whole);
			say(err, err_size, "out of audio memory");
			return 0;
		}
		slot->memory = buffers;
		slot->vorbis = vorbis;
		slot->ogg_data = whole;   /* decoded from memory: keep it until the sound is released */
		slot->channels = info.channels;
		slot->frame_bytes = info.frame_size;
		slot->loop = loop;
		slot->loop_start = (long)(loop_start * (float)info.rate);
		slot->loop_end = (long)(loop_end * (float)info.rate);
		return 1;
	}
	char reason[64];
	if (!wav_open_info(file, &info, reason, sizeof(reason))) {
		fclose(file);
		free(whole);
		say(err, err_size, reason);
		return 0;
	}
	long bytes = info.frames * info.frame_size;   /* decoded size */
	if (bytes > MAX_SFX_BYTES) {
		fclose(file);
		free(whole);
		say(err, err_size, "sound effect too long (4 MB max)");
		return 0;
	}
	u8 *memory = linearAlloc((size_t)bytes);
	u8 *packed = info.adpcm ? malloc((size_t)info.data_size) : memory;
	if (memory == NULL || packed == NULL) {
		if (memory != NULL) linearFree(memory);
		fclose(file);
		free(whole);
		say(err, err_size, "out of audio memory");
		return 0;
	}
	fseek(file, info.data_offset, SEEK_SET);
	size_t got = fread(packed, 1, (size_t)info.data_size, file);
	fclose(file);
	free(whole);
	if (got != (size_t)info.data_size) {
		if (packed != memory) free(packed);
		linearFree(memory);
		say(err, err_size, "truncated audio file");
		return 0;
	}
	if (info.adpcm) {
		long frames = 0;
		for (long offset = 0; offset < info.data_size && frames < info.frames; offset += info.block_align) {
			long size = info.data_size - offset < info.block_align ? info.data_size - offset : info.block_align;
			frames += wav_adpcm_block(&info, packed + offset, (size_t)size,
				(short *)memory + (size_t)frames * (size_t)info.channels);
		}
		free(packed);
		info.data_size = frames * info.frame_size;
		got = (size_t)info.data_size;
	}
	if (info.bits == 8) {
		for (size_t byte = 0; byte < got; ++byte) {
			memory[byte] = (u8)(memory[byte] - 128);
		}
	} else if (!info.adpcm) {
		pcm16_to_native(memory, got);
	}
	out->info = info;
	if (loop) {
		/* a looping WAV streams from its decoded data, wrapping at the loop end */
		void *buffers = linearAlloc((size_t)SFX_STREAM_BUFFERS * SFX_STREAM_BYTES);
		if (buffers == NULL) {
			linearFree(memory);
			say(err, err_size, "out of audio memory");
			return 0;
		}
		slot->memory = buffers;
		slot->pcm = memory;
		slot->pcm_frames = info.data_size / info.frame_size;
		slot->frame_bytes = info.frame_size;
		slot->channels = info.channels;
		slot->loop = 1;
		slot->loop_start = (long)(loop_start * (float)info.rate);
		slot->loop_end = (long)(loop_end * (float)info.rate);
		if (slot->loop_end > slot->pcm_frames) slot->loop_end = slot->pcm_frames;
		return 1;
	}
	slot->memory = memory;
	slot->buffer.data_vaddr = memory;
	slot->buffer.nsamples = (u32)(info.data_size / info.frame_size);
	DSP_FlushDataCache(memory, (size_t)info.data_size);
	out->queue_whole = 1;
	return 1;
}

/* Starts a loaded sound in the next slot (replacing what played there). */
static void start_sfx(SfxLoad *load)
{
	int taken = take_sfx_slot();
	int channel = SFX_FIRST + taken;
	Sfx *slot = &sfx[taken];
	ndspChnReset(channel);
	sfx_release(slot);
	*slot = load->sfx;
	ndspChnSetInterp(channel, NDSP_INTERP_LINEAR);
	ndspChnSetRate(channel, (float)load->info.rate);
	ndspChnSetFormat(channel, ndsp_format(&load->info));
	set_volume(channel, sfx_level(slot->voice));
	if (slot->voice) {   /* the mouths follow this voice from now */
		voice_owner = slot;
		voice_steps = voice_acc = voice_acc_frames = 0;
		voice_max = 1;
		voice_step_frames = load->info.rate > 20 ? (int)(load->info.rate / 20) : 1;
	}
	if (load->queue_whole) {
		ndspChnWaveBufAdd(channel, &slot->buffer);
	} else {
		feed_sfx_now(slot, channel);
	}
}

static int play_sfx(const char *path, int loop, float loop_start, float loop_end, char *err, int err_size)
{
	if (!ready) {
		say(err, err_size, "no audio (dspfirm.cdc missing?)");
		return 0;
	}
	SfxLoad load;
	if (!load_sfx(path, loop, loop_start, loop_end, &load, err, err_size)) return 0;
	start_sfx(&load);
	return 1;
}

int audio_play_sfx_loop(const char *path, int loop, float loop_start, float loop_end, char *err, int err_size)
{
#ifdef VN_AUDIO_THREAD
	if (ready && audio_thread_run) {
		if (!vn_exists(path)) {
			say(err, err_size, "audio file not found");
			return 0;
		}
		if (strlen(path) >= sizeof(requests[0].path)) {
			say(err, err_size, "audio path too long");
			return 0;
		}
		AUDIO_LOCK();
		int count = (int)(sizeof(requests) / sizeof(requests[0]));
		if (request_count == count) {   /* as with slots: the oldest gives way */
			memmove(requests, requests + 1, sizeof(requests[0]) * (size_t)(count - 1));
			--request_count;
		}
		SfxRequest *r = &requests[request_count++];
		snprintf(r->path, sizeof(r->path), "%s", path);
		r->loop = loop;
		r->loop_start = loop_start;
		r->loop_end = loop_end;
		AUDIO_UNLOCK();
		return 1;
	}
#endif
	AUDIO_LOCK();
	int ok = play_sfx(path, loop, loop_start, loop_end, err, err_size);
	AUDIO_UNLOCK();
	return ok;
}

static void feed_all_sfx(void)
{
	for (int index = 0; index < SFX_SLOTS; ++index) {
		if ((sfx[index].vorbis != NULL || sfx[index].pcm != NULL) && !sfx[index].finished) {
			feed_sfx(&sfx[index], SFX_FIRST + index);
		}
	}
}

#ifdef VN_AUDIO_THREAD
/* Keeps the buffers full, DECODE_STEP_BYTES at a time (sounds first, they buffer less),
   letting the main thread have the lock in between; starts requested sounds. Sleeps longer
   when there is nothing to do. */
static void audio_worker(void *arg)
{
	(void)arg;
	while (audio_thread_run) {
		SfxRequest request;
		int have = 0, generation;
		AUDIO_LOCK();
		generation = sfx_generation;
		if (request_count > 0) {
			request = requests[0];
			memmove(requests, requests + 1, sizeof(requests[0]) * (size_t)--request_count);
			loading = 1;
			loading_loop = request.loop;
			memcpy(loading_path, request.path, sizeof(loading_path));
			have = 1;
		}
		AUDIO_UNLOCK();
		if (have) {
			SfxLoad load;
			char err[64] = "";
			int ok = load_sfx(request.path, request.loop, request.loop_start, request.loop_end, &load, err, sizeof(err));
			if (!ok) vn_log("sound %s: %s", request.path, err);
			AUDIO_LOCK();
			if (ok && generation == sfx_generation) {
				start_sfx(&load);
			} else if (ok) {
				sfx_release(&load.sfx);   /* stopped while it loaded */
			}
			if (generation == sfx_generation) loading = 0;
			AUDIO_UNLOCK();
			continue;
		}
		AUDIO_LOCK();
		size_t done = 0;
		for (int index = 0; index < SFX_SLOTS && done < DECODE_STEP_BYTES; ++index) {
			Sfx *slot = &sfx[index];
			if ((slot->vorbis != NULL || slot->pcm != NULL) && !slot->finished) {
				done += feed_sfx_some(slot, SFX_FIRST + index, DECODE_STEP_BYTES - done);
			}
		}
		if (music.active && done < DECODE_STEP_BYTES) done += feed_music_some(DECODE_STEP_BYTES - done);
		AUDIO_UNLOCK();
		svcSleepThread(done >= DECODE_STEP_BYTES ? 1000000LL : 4000000LL);
	}
}
#endif

static void update(float dt)
{
#ifdef VN_AUDIO_THREAD
	if (!audio_thread_run)
#endif
	feed_all_sfx();
	fade_sfx(dt);
	if (!music.active) {
		return;
	}
	if (music.volume != music.target) {
		float step = music.rate * dt;
		if (music.volume < music.target) {
			music.volume = music.volume + step > music.target ? music.target : music.volume + step;
		} else {
			music.volume = music.volume - step < music.target ? music.target : music.volume - step;
		}
		set_volume(MUSIC_CHANNEL, music_level());
	}
	if (music.stopping && music.volume <= 0.0f) {
		close_music();
		return;
	}
#ifdef VN_AUDIO_THREAD
	if (!audio_thread_run)
#endif
	feed_music();
}

void audio_update(float dt)
{
	if (!ready) {
		return;
	}
	AUDIO_LOCK();
	update(dt);
	AUDIO_UNLOCK();
}
