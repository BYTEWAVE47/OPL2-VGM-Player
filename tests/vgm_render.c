/*
 * vgm_render.c - offline VGM -> WAV renderer used for testing.
 *
 * Build:
 *   gcc -O2 -std=c99 -I../src -I../third_party vgm_render.c ../src/vgm.c
 *       ../src/util.c ../src/ym3812.c ../third_party/miniz_tinfl.c -o vgm_render.exe
 *
 * Usage:
 *   vgm_render input.vgm output.wav [--seconds N] [--loop]
 */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "util.h"
#include "vgm.h"

static void put_u16(FILE *f, uint16_t v)
{
    fputc(v & 0xFF, f);
    fputc((v >> 8) & 0xFF, f);
}

static void put_u32(FILE *f, uint32_t v)
{
    fputc(v & 0xFF, f);
    fputc((v >> 8) & 0xFF, f);
    fputc((v >> 16) & 0xFF, f);
    fputc((v >> 24) & 0xFF, f);
}

static int write_wav_header(FILE *f, uint32_t rate, uint16_t channels,
                            uint16_t bits, uint32_t data_bytes)
{
    fwrite("RIFF", 1, 4, f);
    put_u32(f, 36u + data_bytes);
    fwrite("WAVE", 1, 4, f);
    fwrite("fmt ", 1, 4, f);
    put_u32(f, 16u);
    put_u16(f, 1u);
    put_u16(f, channels);
    put_u32(f, rate);
    put_u32(f, rate * channels * (bits / 8u));
    put_u16(f, channels * (bits / 8u));
    put_u16(f, bits);
    fwrite("data", 1, 4, f);
    put_u32(f, data_bytes);
    return ferror(f) ? 0 : 1;
}

static void patch_u32(FILE *f, long offset, uint32_t value)
{
    if (_fseeki64(f, offset, SEEK_SET) == 0) {
        put_u32(f, value);
        _fseeki64(f, 0, SEEK_END);
    }
}

static void usage(const char *argv0)
{
    fprintf(stderr,
            "Usage: %s input.vgm output.wav [--seconds N] [--loop]\n"
            "  --seconds N  stop after N seconds (default: until end)\n"
            "  --loop       enable file loop (use --seconds to stop)\n",
            argv0);
}

int main(int argc, char **argv)
{
    const char *input;
    const char *output;
    double max_seconds = 0.0;
    int enable_loop = 0;
    int i;
    vgm_player *player;
    vgm_metadata meta;
    vgm_info info;
    char error[512];
    FILE *wav;
    enum { CHUNK = 1024 };
    int16_t frames[CHUNK * 2];
    uint64_t total_frames = 0u;
    double peak = 0.0;
    double sum_sq = 0.0;
    uint64_t non_silent = 0u;
    uint32_t data_bytes;
    int result = 1;

    if (argc < 3) {
        usage(argv[0]);
        return 2;
    }
    input = argv[1];
    output = argv[2];
    for (i = 3; i < argc; i++) {
        if (strcmp(argv[i], "--seconds") == 0 && i + 1 < argc) {
            max_seconds = atof(argv[++i]);
        } else if (strcmp(argv[i], "--loop") == 0) {
            enable_loop = 1;
        } else {
            usage(argv[0]);
            return 2;
        }
    }

    player = vgm_player_create();
    if (player == NULL) {
        fprintf(stderr, "Out of memory.\n");
        return 1;
    }
    if (!vgm_load(player, input, error, sizeof(error))) {
        fprintf(stderr, "Load failed: %s\n", error);
        vgm_player_destroy(player);
        return 1;
    }

    vgm_get_metadata(player, &meta);
    vgm_get_info(player, &info);
    vgm_set_loop(player, enable_loop);

    printf("File:      %s\n", input);
    printf("Title:     %s\n", meta.title[0] ? meta.title : "(none)");
    printf("Game:      %s\n", meta.game[0] ? meta.game : "(none)");
    printf("Author:    %s\n", meta.author[0] ? meta.author : "(none)");
    printf("System:    %s\n", meta.system[0] ? meta.system : "(none)");
    printf("Chips:     %d x YM3812 @ %u Hz\n", info.chip_count, info.clock);
    printf("Duration:  %.3f s (loop %.3f s, %s)\n", info.duration,
           info.loop_length, info.has_loop ? "yes" : "no");
    printf("Samples:   %llu VGM units, %llu decoded bytes\n",
           (unsigned long long)info.total_samples,
           (unsigned long long)info.decoded_size);
    if (info.warning[0]) {
        printf("Warning:   %s\n", info.warning);
    }

    wav = util_fopen_utf8(output, "wb");
    if (wav == NULL) {
        fprintf(stderr, "Cannot create %s\n", output);
        vgm_player_destroy(player);
        return 1;
    }
    write_wav_header(wav, 49716u, 2u, 16u, 0u);

    vgm_play(player);
    for (;;) {
        uint64_t rendered_seconds;
        int16_t *p;
        int n;
        int j;

        if (max_seconds > 0.0) {
            double elapsed = (double)total_frames / 49716.0;
            if (elapsed >= max_seconds) {
                break;
            }
        }
        vgm_render(player, frames, CHUNK);
        p = frames;
        n = CHUNK;
        for (j = 0; j < n * 2; j++) {
            double v = (double)p[j] / 32768.0;
            double a = fabs(v);
            if (a > peak) {
                peak = a;
            }
            sum_sq += v * v;
            if (p[j] != 0) {
                non_silent++;
            }
        }
        if (fwrite(frames, 2u, (size_t)CHUNK * 2u, wav) != (size_t)CHUNK * 2u) {
            fprintf(stderr, "Write error.\n");
            goto done;
        }
        total_frames += CHUNK;

        rendered_seconds = (uint64_t)((double)total_frames / 49716.0);
        if ((total_frames % 49716u) == 0u && rendered_seconds % 10u == 0u) {
            printf("  ... %llu s\n", (unsigned long long)rendered_seconds);
        }
        if (!enable_loop && vgm_is_ended(player)) {
            break;
        }
    }

    if (total_frames > 0xFFFFFFFFu / 4u) {
        fprintf(stderr, "WAV too large.\n");
        goto done;
    }
    data_bytes = (uint32_t)(total_frames * 4u);
    if (fflush(wav) != 0) {
        fprintf(stderr, "Flush error.\n");
        goto done;
    }
    patch_u32(wav, 4, 36u + data_bytes);
    patch_u32(wav, 40, data_bytes);
    fclose(wav);
    wav = NULL;

    {
        double seconds = (double)total_frames / 49716.0;
        double rms = total_frames > 0u
                   ? sqrt(sum_sq / ((double)total_frames * 2.0)) : 0.0;
        double peak_db = peak > 0.0 ? 20.0 * log10(peak) : -999.0;
        double rms_db = rms > 0.0 ? 20.0 * log10(rms) : -999.0;
        if (vgm_get_error(player, error, sizeof(error))) {
            printf("Runtime:   %s\n", error);
        }
        printf("Rendered:  %.3f s, %llu frames (%.1f MiB)\n", seconds,
               (unsigned long long)total_frames,
               (double)data_bytes / (1024.0 * 1024.0));
        printf("Peak:      %.4f (%.1f dBFS)\n", peak, peak_db);
        printf("RMS:       %.4f (%.1f dBFS)\n", rms, rms_db);
        printf("Non-zero:  %llu / %llu samples\n",
               (unsigned long long)non_silent,
               (unsigned long long)(total_frames * 2u));
    }

    result = 0;

done:
    if (wav != NULL) {
        fclose(wav);
    }
    vgm_player_destroy(player);
    return result;
}
