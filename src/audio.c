/*
 * audio.c - WASAPI (through miniaudio) playback at 49716 Hz.
 *
 * The YM3812 core produces 16-bit mono samples at its native rate.  The
 * player mixes them to stereo; miniaudio converts the 49716 Hz float stream
 * to whatever rate the sound card runs at with its internal resampler.
 */
#include "audio.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

#define MINIAUDIO_IMPLEMENTATION
#include "miniaudio.h"

#include "ym3812.h"

#define AUDIO_CHUNK_FRAMES 1024u
#define AUDIO_SCOPE_SIZE   8192u

static ma_device g_device;
static int g_device_init = 0;
static int g_started = 0;
static vgm_player *g_player = NULL;

static volatile LONG g_volume_milli = 700;
static float g_volume_smoothed = 0.7f;

/* Single-producer scope ring.  Reading a sample while it is overwritten only
 * affects the drawing, never audio. */
static float g_scope[AUDIO_SCOPE_SIZE];
static volatile LONG g_scope_write = 0;

static unsigned audio_current_volume_milli(void)
{
#ifdef _WIN32
    return (unsigned)InterlockedCompareExchange(&g_volume_milli, 0, 0);
#else
    return (unsigned)g_volume_milli;
#endif
}

static void audio_callback(ma_device *device, void *output,
                           const void *input, ma_uint32 frame_count)
{
    static int16_t frame_buf[AUDIO_CHUNK_FRAMES * 2u];
    float *out = (float *)output;
    float target;
    unsigned target_milli;
    uint32_t written;

    (void)device;
    (void)input;

    if (out == NULL || frame_count == 0u) {
        return;
    }
    target_milli = audio_current_volume_milli();
    target = (float)target_milli / 1000.0f;
    written = (uint32_t)InterlockedCompareExchange(&g_scope_write, 0, 0);

    while (frame_count > 0u) {
        ma_uint32 n = frame_count;
        ma_uint32 i;

        if (n > AUDIO_CHUNK_FRAMES) {
            n = AUDIO_CHUNK_FRAMES;
        }
        if (g_player != NULL) {
            vgm_render(g_player, frame_buf, n);
        } else {
            memset(frame_buf, 0, (size_t)n * 2u * sizeof(int16_t));
        }

        for (i = 0u; i < n; i++) {
            float l = (float)frame_buf[i * 2u] / 32768.0f;
            float r = (float)frame_buf[i * 2u + 1u] / 32768.0f;

            g_volume_smoothed += (target - g_volume_smoothed) * 0.002f;
            out[i * 2u] = l * g_volume_smoothed * 0.9f;
            out[i * 2u + 1u] = r * g_volume_smoothed * 0.9f;

            g_scope[written & (AUDIO_SCOPE_SIZE - 1u)] = (l + r) * 0.5f;
            written++;
        }
        out += (size_t)n * 2u;
        frame_count -= n;
    }

#ifdef _WIN32
    InterlockedExchange(&g_scope_write, (LONG)written);
#else
    g_scope_write = (LONG)written;
#endif
}

int audio_start(vgm_player *player, char *err, size_t errcap)
{
    ma_device_config config;
    ma_result result;

    if (err != NULL && errcap > 0u) {
        err[0] = '\0';
    }
    if (g_started) {
        return 1;
    }
    if (player == NULL) {
        if (err != NULL && errcap > 0u) {
            snprintf(err, errcap, "Внутренняя ошибка: нет плеера.");
        }
        return 0;
    }

    g_player = player;
    config = ma_device_config_init(ma_device_type_playback);
    config.playback.format = ma_format_f32;
    config.playback.channels = 2u;
    config.sampleRate = YM3812_NATIVE_RATE;
    config.periodSizeInMilliseconds = 20u;
    config.dataCallback = audio_callback;
    config.pUserData = NULL;

    result = ma_device_init(NULL, &config, &g_device);
    if (result != MA_SUCCESS) {
        g_player = NULL;
        if (err != NULL && errcap > 0u) {
            snprintf(err, errcap, "Не удалось открыть аудиоустройство: %s",
                     ma_result_description(result));
        }
        return 0;
    }
    g_device_init = 1;

    result = ma_device_start(&g_device);
    if (result != MA_SUCCESS) {
        ma_device_uninit(&g_device);
        g_device_init = 0;
        g_player = NULL;
        if (err != NULL && errcap > 0u) {
            snprintf(err, errcap, "Не удалось запустить аудио: %s",
                     ma_result_description(result));
        }
        return 0;
    }
    g_started = 1;
    return 1;
}

void audio_shutdown(void)
{
    if (g_started) {
        ma_device_stop(&g_device);
        g_started = 0;
    }
    if (g_device_init) {
        ma_device_uninit(&g_device);
        g_device_init = 0;
    }
    g_player = NULL;
}

int audio_is_running(void)
{
    return g_started;
}

void audio_set_volume(float volume)
{
    unsigned milli;

    if (!(volume >= 0.0f)) {
        volume = 0.0f;
    }
    if (volume > 1.0f) {
        volume = 1.0f;
    }
    milli = (unsigned)(volume * 1000.0f + 0.5f);
#ifdef _WIN32
    InterlockedExchange(&g_volume_milli, (LONG)milli);
#else
    g_volume_milli = (LONG)milli;
#endif
}

float audio_get_volume(void)
{
    return (float)audio_current_volume_milli() / 1000.0f;
}

size_t audio_copy_scope(float *dst, size_t count)
{
    uint32_t write_pos;
    size_t start;
    size_t i;

    if (dst == NULL || count == 0u) {
        return 0u;
    }
    if (count > AUDIO_SCOPE_SIZE) {
        count = AUDIO_SCOPE_SIZE;
    }
#ifdef _WIN32
    write_pos = (uint32_t)InterlockedCompareExchange(&g_scope_write, 0, 0);
#else
    write_pos = (uint32_t)g_scope_write;
#endif
    if (write_pos < count) {
        memset(dst, 0, count * sizeof(float));
        return count;
    }
    start = (size_t)(write_pos - (uint32_t)count);
    for (i = 0u; i < count; i++) {
        dst[i] = g_scope[(start + i) & (AUDIO_SCOPE_SIZE - 1u)];
    }
    return count;
}
