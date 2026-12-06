/*
 * audio.h - miniaudio output for the VGM player.
 */
#ifndef VGMP_AUDIO_H
#define VGMP_AUDIO_H

#include <stddef.h>
#include "vgm.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Starts the default playback device at the YM3812 native rate. */
int  audio_start(vgm_player *player, char *err, size_t errcap);
void audio_shutdown(void);
int  audio_is_running(void);

void  audio_set_volume(float volume); /* 0.0 .. 1.0 */
float audio_get_volume(void);

/* Copies the newest mono scope samples (oldest first). */
size_t audio_copy_scope(float *dst, size_t count);

#ifdef __cplusplus
}
#endif

#endif /* VGMP_AUDIO_H */
