/*
 * vgm.h - VGM/GD3 loader and YM3812 playback engine.
 *
 * The player is deliberately small: it understands the VGM command stream,
 * drives one or two YM3812 cores at their native 49716 Hz rate, and ignores
 * writes to chips this program does not emulate.  All functions are
 * thread-safe; the audio callback and the GUI may call them concurrently.
 */
#ifndef VGMP_VGM_H
#define VGMP_VGM_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define VGM_TEXT_TITLE   256
#define VGM_TEXT_GAME    256
#define VGM_TEXT_SYSTEM  128
#define VGM_TEXT_AUTHOR  256
#define VGM_TEXT_DATE    128
#define VGM_TEXT_RIPPER  128
#define VGM_TEXT_NOTES   512

typedef struct {
    char title[VGM_TEXT_TITLE];
    char game[VGM_TEXT_GAME];
    char system[VGM_TEXT_SYSTEM];
    char author[VGM_TEXT_AUTHOR];
    char date[VGM_TEXT_DATE];
    char ripper[VGM_TEXT_RIPPER];
    char notes[VGM_TEXT_NOTES];
} vgm_metadata;

typedef struct {
    double duration;        /* one pass, seconds */
    double loop_start;      /* seconds */
    double loop_length;     /* seconds, 0 if the file does not loop */
    int    has_loop;
    int    chip_count;      /* 1 or 2 YM3812 instances */
    int    unsupported_chips;
    int    stereo_hard_pan; /* VGM header bit 31 */
    uint32_t clock;         /* YM3812 input clock, Hz */
    uint64_t total_samples; /* 44100 Hz units from header/scan */
    uint64_t loop_samples;
    uint64_t file_size;     /* compressed/on-disk size */
    uint64_t decoded_size;  /* size of the VGM byte stream */
    char warning[256];
} vgm_info;

typedef struct vgm_player vgm_player;

vgm_player *vgm_player_create(void);
void vgm_player_destroy(vgm_player *player);

/*
 * Load a .vgm or .vgz file.  Returns 1 on success.  On failure 0 is returned
 * and err receives a UTF-8 message; a previously loaded track is kept.
 */
int vgm_load(vgm_player *player, const char *path_utf8,
             char *err, size_t errcap);
void vgm_unload(vgm_player *player);
int vgm_is_loaded(const vgm_player *player);

/* Copies of the track information.  Safe to call from the GUI thread. */
void vgm_get_metadata(const vgm_player *player, vgm_metadata *out);
void vgm_get_info(const vgm_player *player, vgm_info *out);
int vgm_get_error(const vgm_player *player, char *err, size_t errcap);

/* Transport. */
void vgm_play(vgm_player *player);
void vgm_pause(vgm_player *player);
void vgm_stop(vgm_player *player);
void vgm_toggle_play(vgm_player *player);
void vgm_seek(vgm_player *player, double seconds);
void vgm_set_loop(vgm_player *player, int enabled);
int  vgm_get_loop(const vgm_player *player);
int  vgm_is_playing(const vgm_player *player);
int  vgm_is_ended(const vgm_player *player);
double vgm_position(const vgm_player *player);
double vgm_duration(const vgm_player *player);

/*
 * Render stereo signed 16-bit frames.  When nothing is playing the buffer is
 * filled with silence.  Called from the audio callback.
 */
void vgm_render(vgm_player *player, int16_t *stereo, uint32_t frames);

#ifdef __cplusplus
}
#endif

#endif /* VGMP_VGM_H */
