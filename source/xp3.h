/* KiriKiri XP3 archives, read in place (PC, Android): a game's files from its data.xp3 and
   patch archives without unpacking them, for the KiriKiri <-> 3DVN save bridge (the scenario
   files) and the save name (KAG's dataName in the scripts). tools/xp3.py is the same in Python.

   The format: an 11-byte signature, the index's offset (a version-2 header points at 0x17,
   where the real one is at 0x20), the data, and the index (zlib-compressed or stored):
   "File" chunks with "info" (flags, size, the name in UTF-16), "segm" (the data in segments,
   each stored or zlib-compressed) and "adlr" (Adler-32 of the plain file).

   G-Senjou no Maou's Steam release encrypts its files (plugin/sys.tpm): every byte from offset 5
   on is XORed with (adler32 >> 12) & 0xff. A file that does not match its checksum is tried
   with that XOR, and must match then; nothing is assumed per game. Other protections (CxDec)
   are not read here: xp3_read returns NULL for them. */
#ifndef XP3_H
#define XP3_H

#include <stddef.h>

typedef struct Xp3Archive Xp3Archive;

/* Opens an archive and reads its index; NULL if it is not one. */
Xp3Archive *xp3_open(const char *path);
void xp3_close(Xp3Archive *archive);
/* Its files: count, and each one's name (UTF-8, "/"-separated as stored). */
int xp3_count(const Xp3Archive *archive);
const char *xp3_name(const Xp3Archive *archive, int index);
/* The file named `name` (ASCII case-insensitive), or -1. */
int xp3_find(const Xp3Archive *archive, const char *name);
/* The file's data (decrypted, checked; NUL-terminated for text; free it) and *size, or NULL. */
unsigned char *xp3_read(Xp3Archive *archive, int index, size_t *size);

/* A file of the KiriKiri game installed in folder `dir` (data.xp3, patch.xp3, patch2.xp3 ...),
   found as the game finds it: a patch's file of that name (the newest patch first; patches
   store files without folders), else data.xp3's by its path ("scenario/g01.ks"). NULL if the
   folder has no data.xp3 or none has the file. The last folder's archives are kept open. */
unsigned char *xp3_game_read(const char *dir, const char *storage, size_t *size);
/* The game's archives (data.xp3 then the patches, oldest first) for listing; 0 if none. */
int xp3_game_archives(const char *dir, Xp3Archive **archives, int max);

#endif
