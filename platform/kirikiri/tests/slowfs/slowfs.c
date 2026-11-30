// Model of slow storage for measuring start-up on the PC (see README "Start-up on slow storage").
// Build: gcc -O2 -shared -fPIC -o slowfs.so slowfs.c -ldl
// Run:   LD_PRELOAD=./slowfs.so SLOWFS_US=2500 [SLOWFS_MATCH=gsenjou-kirikiri] krkrsdl2 GAME/
#define _GNU_SOURCE
#include <dlfcn.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <stdarg.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <dirent.h>
#include <stdio.h>
#include <time.h>
static void slow(const char *p)
{
	static int us = -1; static const char *m;
	if (us < 0) { const char *e = getenv("SLOWFS_US"); us = e ? atoi(e) : 0; m = getenv("SLOWFS_MATCH"); if (!m) m = "gsenjou-kirikiri"; }
	if (us && p && strstr(p, m)) { struct timespec ts = { 0, us * 1000L }; nanosleep(&ts, 0); }
}
#define REAL(name) static __typeof__(name) *real; if (!real) real = dlsym(RTLD_NEXT, #name)
int stat(const char *p, struct stat *b) { REAL(stat); slow(p); return real(p, b); }
int lstat(const char *p, struct stat *b) { REAL(lstat); slow(p); return real(p, b); }
int fstatat(int d, const char *p, struct stat *b, int f) { REAL(fstatat); slow(p); return real(d, p, b, f); }
int stat64(const char *p, struct stat64 *b) { REAL(stat64); slow(p); return real(p, b); }
int access(const char *p, int m) { REAL(access); slow(p); return real(p, m); }
DIR *opendir(const char *p) { REAL(opendir); slow(p); return real(p); }
FILE *fopen(const char *p, const char *m) { REAL(fopen); slow(p); return real(p, m); }
FILE *fopen64(const char *p, const char *m) { REAL(fopen64); slow(p); return real(p, m); }
int open(const char *p, int f, ...) { REAL(open); va_list a; va_start(a, f); int mode = va_arg(a, int); va_end(a); slow(p); return real(p, f, mode); }
int open64(const char *p, int f, ...) { REAL(open64); va_list a; va_start(a, f); int mode = va_arg(a, int); va_end(a); slow(p); return real(p, f, mode); }
