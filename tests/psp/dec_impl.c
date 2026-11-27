/* One Ogg Vorbis decoder behind a small interface, compiled twice by tests/psp/CMakeLists.txt:
   with stb_vorbis (as 3DVN uses on 3DS / Wii U / PC) and with -DIMPL_TREMOR through
   source/vorbis_tremor.h (what the PSP build uses). Both go through exactly the calls
   source/audio.c makes. */
#include <stdio.h>
#include "dec.h"

#ifdef IMPL_TREMOR
#include "vorbis_tremor.h"
#define P(name) tremor_##name
#else
#define STB_VORBIS_NO_PUSHDATA_API
#define STB_VORBIS_MAX_CHANNELS 2
#include "stb_vorbis.h"
#define P(name) stbv_##name
#endif

void *P(open_memory)(const unsigned char *data, int size, int *channels, int *rate)
{
	int error = 0;
	stb_vorbis *v = stb_vorbis_open_memory(data, size, &error, NULL);
	if (v == NULL) return NULL;
	stb_vorbis_info info = stb_vorbis_get_info(v);
	*channels = info.channels;
	*rate = (int)info.sample_rate;
	return v;
}

void *P(open_file)(FILE *file, int *channels, int *rate)
{
	int error = 0;
	stb_vorbis *v = stb_vorbis_open_file(file, 1, &error, NULL);
	if (v == NULL) return NULL;
	stb_vorbis_info info = stb_vorbis_get_info(v);
	*channels = info.channels;
	*rate = (int)info.sample_rate;
	return v;
}

int P(read)(void *v, int channels, short *out, int frames)
{
	return stb_vorbis_get_samples_short_interleaved(v, channels, out, frames * channels);
}

int P(rewind)(void *v)
{
	return stb_vorbis_seek_start(v);
}

int P(seek)(void *v, unsigned frame)
{
	return stb_vorbis_seek(v, frame);
}

void P(close)(void *v)
{
	stb_vorbis_close(v);
}
