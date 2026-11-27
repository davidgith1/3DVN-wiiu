#ifndef PSP_BENCH_DEC_H
#define PSP_BENCH_DEC_H
#include <stdio.h>

#define DECLARE_DECODER(prefix) \
	void *prefix##_open_memory(const unsigned char *data, int size, int *channels, int *rate); \
	void *prefix##_open_file(FILE *file, int *channels, int *rate); \
	int prefix##_read(void *v, int channels, short *out, int frames); \
	int prefix##_rewind(void *v); \
	int prefix##_seek(void *v, unsigned frame); \
	void prefix##_close(void *v);

DECLARE_DECODER(stbv)
DECLARE_DECODER(tremor)

#endif
