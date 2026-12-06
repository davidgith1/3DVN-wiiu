/* Shared by the C tests (after greatest.h). */
#ifndef TEST_COMMON_H
#define TEST_COMMON_H

#include <stdio.h>
#include <stdlib.h>

/* A whole file, with a 0 after it; NULL if it can't be read. */
static inline unsigned char *slurp(const char *path, size_t *size)
{
	FILE *f = fopen(path, "rb");
	if (!f) return NULL;
	fseek(f, 0, SEEK_END);
	*size = (size_t)ftell(f);
	fseek(f, 0, SEEK_SET);
	unsigned char *d = malloc(*size + 1);
	if (d != NULL && fread(d, 1, *size, f) != *size) { free(d); d = NULL; }
	if (d != NULL) d[*size] = '\0';
	fclose(f);
	return d;
}

/* The arguments that are not greatest's options (-v, -f, -t NAME...): files and folders for
   the tests that take them. Returns the next one's index after *i, or 0 at the end. */
static inline int next_data_arg(int argc, char **argv, int *i)
{
	while (++*i < argc) {
		const char *a = argv[*i];
		if (a[0] != '-') return *i;
		if ((a[1] == 's' || a[1] == 't' || a[1] == 'x') && a[2] == '\0') ++*i;   /* takes a value */
	}
	return 0;
}

#endif
