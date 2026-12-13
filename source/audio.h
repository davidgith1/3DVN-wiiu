#ifndef AUDIO_H
#define AUDIO_H

/* Music streams from the SD card and loops; sound effects play from memory. */
void audio_init(void);
void audio_exit(void);
int audio_available(void);

/* Paths are full file paths. Returns 1 on success, else 0 with a short reason in err. */
/* VN_FLAC: .flac music (PC, Wii U, Android; dr_flac). The 3DS and PSP builds leave it out. */
#if defined(VN_SDL) && !defined(__PSP__)
#define VN_FLAC 1
#endif

int audio_play_music(const char *path, float fade_seconds, char *err, int err_size);
/* Music with loop points in seconds: plays to loop_end (0 = the end of the file), then goes on
   from loop_start, seamlessly (e.g. a soundtrack album's track that ends in a fade-out). */
int audio_play_music_loop(const char *path, float fade_seconds, double loop_start, double loop_end,
	char *err, int err_size);
void audio_stop_music(float fade_seconds);
int audio_play_sfx(const char *path, char *err, int err_size);
/* A sound effect that repeats until "sfx stop": plays to loop_end seconds (0 = the end of the
   file), then continues at loop_start. Running loops keep their slot. */
int audio_play_sfx_loop(const char *path, int loop, float loop_start, float loop_end, char *err, int err_size);
void audio_stop_sfx(void);
/* stops the sounds playing `path` (NULL: all) with a fade-out over `seconds` (0: at once) */
void audio_stop_sfx_fade(const char *path, float seconds);
/* Stops all sound effects except looping ones (advancing a line). */
void audio_stop_sfx_oneshots(void);
void audio_stop_sfx_oneshots_from(const char *part);   /* only those whose path contains part */
/* 1 while any sound effect (including voice clips) is still playing. */
int audio_sfx_playing(void);
/* The newest voice's loudness (0-255, its loudest part so far 255) `ms` after it started, or
   -1 when unknown (not decoded that far, ended, or no voice): for moving mouths. */
int audio_voice_level(unsigned ms);
int audio_sfx_playing_from(const char *part);   /* only sounds whose path contains part */
/* A voice's loudness every step_ms (0-255), for moving mouths; Ogg only; returns the count. */
int audio_envelope(const char *path, unsigned char *levels, int max, int step_ms);

/* Volumes 0..1. Sounds under audio/v/ are voices and use voice; other sound effects
   follow master only. Applies to playing sounds at once. */
void audio_set_volumes(float master, float music, float voice);

void audio_update(float dt);

#endif
