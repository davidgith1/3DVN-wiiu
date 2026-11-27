/*
 * The part of the stb_vorbis API that audio.c uses, implemented with Tremor (libvorbisidec),
 * the integer-only Ogg Vorbis decoder. ONScripter's PSP build decodes Ogg with Tremor too
 * (-DINTEGER_OGG_VORBIS); on the PSP's 333 MHz CPU it is the proven choice. Build with
 * -DVN_TREMOR and link -lvorbisidec -logg; audio.c then includes this instead of
 * stb_vorbis.h and is otherwise unchanged.
 *
 * Covered: stb_vorbis_open_file, stb_vorbis_open_memory, stb_vorbis_get_info,
 * stb_vorbis_get_samples_short_interleaved, stb_vorbis_seek, stb_vorbis_seek_start,
 * stb_vorbis_close. As with stb_vorbis, a failed stb_vorbis_open_file with close_on_free
 * closes the FILE.
 */
#ifndef VORBIS_TREMOR_H
#define VORBIS_TREMOR_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <tremor/ivorbisfile.h>

typedef struct {
	unsigned int sample_rate;
	int channels;
} stb_vorbis_info;

typedef struct stb_vorbis {
	OggVorbis_File vf;
	FILE *file;                    /* file source (NULL for memory) */
	int close_file;
	const unsigned char *data;     /* memory source */
	long size, pos;
	int channels;
	unsigned int rate;
} stb_vorbis;

static size_t vt_file_read(void *ptr, size_t size, size_t count, void *source)
{
	return fread(ptr, size, count, ((stb_vorbis *)source)->file);
}

static int vt_file_seek(void *source, ogg_int64_t offset, int whence)
{
	return fseek(((stb_vorbis *)source)->file, (long)offset, whence);
}

static long vt_file_tell(void *source)
{
	return ftell(((stb_vorbis *)source)->file);
}

static size_t vt_mem_read(void *ptr, size_t size, size_t count, void *source)
{
	stb_vorbis *v = source;
	size_t want = size * count, left = (size_t)(v->size - v->pos);
	if (size == 0) return 0;
	if (want > left) want = left - left % size;
	memcpy(ptr, v->data + v->pos, want);
	v->pos += (long)want;
	return want / size;
}

static int vt_mem_seek(void *source, ogg_int64_t offset, int whence)
{
	stb_vorbis *v = source;
	ogg_int64_t at = whence == SEEK_SET ? offset : whence == SEEK_CUR ? v->pos + offset : v->size + offset;
	if (at < 0 || at > v->size) return -1;
	v->pos = (long)at;
	return 0;
}

static long vt_mem_tell(void *source)
{
	return ((stb_vorbis *)source)->pos;
}

static int vt_no_close(void *source)
{
	(void)source;
	return 0;
}

static stb_vorbis *vt_open(stb_vorbis *v, ov_callbacks callbacks, int *error)
{
	if (ov_open_callbacks(v, &v->vf, NULL, 0, callbacks) != 0) {
		if (error) *error = 1;
		if (v->file != NULL && v->close_file) fclose(v->file);
		free(v);
		return NULL;
	}
	vorbis_info *info = ov_info(&v->vf, -1);
	v->channels = info->channels;
	v->rate = (unsigned int)info->rate;
	return v;
}

static inline stb_vorbis *stb_vorbis_open_file(FILE *file, int close_on_free, int *error, const void *alloc)
{
	(void)alloc;
	stb_vorbis *v = calloc(1, sizeof(*v));
	if (v == NULL) {
		if (error) *error = 1;
		return NULL;
	}
	v->file = file;
	v->close_file = close_on_free;
	ov_callbacks callbacks = {vt_file_read, vt_file_seek, vt_no_close, vt_file_tell};
	return vt_open(v, callbacks, error);
}

static inline stb_vorbis *stb_vorbis_open_memory(const unsigned char *data, int size, int *error, const void *alloc)
{
	(void)alloc;
	stb_vorbis *v = calloc(1, sizeof(*v));
	if (v == NULL) {
		if (error) *error = 1;
		return NULL;
	}
	v->data = data;
	v->size = size;
	ov_callbacks callbacks = {vt_mem_read, vt_mem_seek, vt_no_close, vt_mem_tell};
	return vt_open(v, callbacks, error);
}

static inline stb_vorbis_info stb_vorbis_get_info(stb_vorbis *v)
{
	stb_vorbis_info info = {v->rate, v->channels};
	return info;
}

/* Decodes up to num_shorts / channels frames as interleaved 16-bit; returns frames (0 at the
   end). `channels` must be the file's channel count (audio.c only plays mono and stereo). */
static inline int stb_vorbis_get_samples_short_interleaved(stb_vorbis *v, int channels, short *buffer, int num_shorts)
{
	(void)channels;
	int frame_bytes = 2 * v->channels;
	long want = (long)(num_shorts / v->channels) * frame_bytes, got = 0;
	while (got < want) {
		int section;
		long n = ov_read(&v->vf, (char *)buffer + got, (int)(want - got), &section);
		if (n == OV_HOLE) continue;   /* a gap in the data: carry on with what follows */
		if (n <= 0) break;
		got += n;
	}
	return (int)(got / frame_bytes);
}

static inline int stb_vorbis_seek(stb_vorbis *v, unsigned int sample_number)
{
	return ov_pcm_seek(&v->vf, (ogg_int64_t)sample_number) == 0;
}

static inline int stb_vorbis_seek_start(stb_vorbis *v)
{
	return ov_pcm_seek(&v->vf, 0) == 0;
}

static inline void stb_vorbis_close(stb_vorbis *v)
{
	if (v == NULL) return;
	ov_clear(&v->vf);
	if (v->file != NULL && v->close_file) fclose(v->file);
	free(v);
}

#endif
