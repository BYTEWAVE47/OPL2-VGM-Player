/*
 * vgm.c - VGM/GD3 loader and YM3812 playback.
 *
 * Only the YM3812 is emulated.  Writes to all other chips are skipped with
 * the correct command length, so files that contain several chips still play
 * their YM3812 part in sync.  VGM waits are expressed in 44100 Hz samples and
 * are converted to the YM3812's native 49716 Hz rate with a fractional
 * accumulator, which keeps long songs in sync without drift.
 */
#include "vgm.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

#include "miniz_tinfl.h"
#include "util.h"
#include "ym3812.h"

#define VGM_MAX_FILE_SIZE      (256u * 1024u * 1024u)
#define VGM_MAX_DECODED_SIZE   (512u * 1024u * 1024u)
#define VGM_SCRATCH_FRAMES     1024u
#define VGM_MAX_LOOPS          1000000u

/* ------------------------------------------------------------------ */
/* Song data                                                           */
/* ------------------------------------------------------------------ */

typedef struct {
    uint8_t *data;
    size_t   size;              /* decoded VGM stream size */
    uint64_t disk_size;

    uint32_t version;
    uint32_t data_offset;
    uint32_t data_end;          /* exclusive */
    uint32_t gd3_offset;
    uint32_t loop_offset;       /* absolute, 0 if invalid */

    uint64_t total_samples;     /* 44100 Hz units */
    uint64_t loop_samples;
    uint64_t loop_start_samples;
    uint64_t scanned_samples;

    uint32_t clock;
    int      chip_count;
    int      hard_pan;
    int      has_loop;
    int      unsupported_chips;

    vgm_metadata meta;
    char warning[256];
} vgm_song;

struct vgm_player {
#ifdef _WIN32
    CRITICAL_SECTION lock;
#endif
    vgm_song song;
    ym3812_t *chips[2];
    int loaded;

    int playing;
    int ended;
    int loop;

    size_t   pos;
    uint32_t wait_left;         /* native frames left in the current wait */
    uint64_t frac;              /* 0..44099, VGM sample fraction */
    uint64_t native_pos;
    unsigned loops_done;

    char error[256];
    int16_t scratch0[VGM_SCRATCH_FRAMES];
    int16_t scratch1[VGM_SCRATCH_FRAMES];
};

/* ------------------------------------------------------------------ */
/* Small helpers                                                       */
/* ------------------------------------------------------------------ */

static void err_set(char *err, size_t cap, const char *fmt, ...)
{
    va_list ap;

    if (err == NULL || cap == 0u) {
        return;
    }
    va_start(ap, fmt);
    vsnprintf(err, cap, fmt, ap);
    va_end(ap);
    err[cap - 1u] = '\0';
}

static uint16_t rd16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8)
         | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void warn_add(vgm_song *song, const char *text)
{
    size_t used;

    if (text == NULL || text[0] == '\0') {
        return;
    }
    used = strlen(song->warning);
    if (used >= sizeof(song->warning) - 3u) {
        return;
    }
    if (used > 0u) {
        song->warning[used++] = ';';
        song->warning[used++] = ' ';
        song->warning[used] = '\0';
    }
    strncat(song->warning, text, sizeof(song->warning) - strlen(song->warning) - 1u);
}

static void song_free(vgm_song *song)
{
    if (song == NULL) {
        return;
    }
    free(song->data);
    memset(song, 0, sizeof(*song));
}

/* ------------------------------------------------------------------ */
/* GD3 tags                                                            */
/* ------------------------------------------------------------------ */

/* Encode one code point as UTF-8.  Returns the number of bytes needed. */
static size_t utf8_encode(uint32_t cp, char *dst, size_t room)
{
    if (cp < 0x80u) {
        if (room >= 1u) {
            dst[0] = (char)cp;
        }
        return 1u;
    }
    if (cp < 0x800u) {
        if (room >= 2u) {
            dst[0] = (char)(0xC0u | (cp >> 6));
            dst[1] = (char)(0x80u | (cp & 0x3Fu));
        }
        return 2u;
    }
    if (cp < 0x10000u) {
        if (room >= 3u) {
            dst[0] = (char)(0xE0u | (cp >> 12));
            dst[1] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
            dst[2] = (char)(0x80u | (cp & 0x3Fu));
        }
        return 3u;
    }
    if (room >= 4u) {
        dst[0] = (char)(0xF0u | (cp >> 18));
        dst[1] = (char)(0x80u | ((cp >> 12) & 0x3Fu));
        dst[2] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
        dst[3] = (char)(0x80u | (cp & 0x3Fu));
    }
    return 4u;
}

/*
 * Decode one NUL-terminated UTF-16LE field.  *offset is advanced past the
 * terminator (or to units).  Output is always NUL-terminated when cap > 0.
 */
static void gd3_field(const uint8_t *base, size_t units, size_t *offset,
                      char *dst, size_t cap)
{
    size_t i = (offset != NULL) ? *offset : 0u;
    size_t out = 0u;

    if (cap > 0u) {
        dst[0] = '\0';
    }
    while (i < units) {
        uint32_t cp;
        uint16_t u = rd16(base + i * 2u);

        i++;
        if (u == 0u) {
            break;
        }
        if (u >= 0xD800u && u <= 0xDBFFu && i < units) {
            uint16_t lo = rd16(base + i * 2u);
            if (lo >= 0xDC00u && lo <= 0xDFFFu) {
                cp = 0x10000u + (((uint32_t)u - 0xD800u) << 10)
                     + ((uint32_t)lo - 0xDC00u);
                i++;
            } else {
                cp = 0xFFFDu;
            }
        } else if (u >= 0xDC00u && u <= 0xDFFFu) {
            cp = 0xFFFDu;
        } else {
            cp = u;
        }

        if (cap > 0u) {
            size_t need = (cp < 0x80u) ? 1u
                        : (cp < 0x800u) ? 2u
                        : (cp < 0x10000u) ? 3u : 4u;
            if (out + need < cap) {
                utf8_encode(cp, dst + out, cap - out);
                out += need;
                dst[out] = '\0';
            }
        }
    }
    if (offset != NULL) {
        *offset = i;
    }
    if (cap > 0u) {
        dst[out < cap ? out : cap - 1u] = '\0';
    }
}

static void gd3_field_pair(const uint8_t *base, size_t units, size_t *offset,
                           char *dst, size_t cap)
{
    char jp[VGM_TEXT_NOTES];

    gd3_field(base, units, offset, dst, cap);
    gd3_field(base, units, offset, jp, sizeof(jp));
    util_trim(dst);
    util_trim(jp);
    if (dst[0] == '\0' && jp[0] != '\0') {
        util_copy(dst, cap, jp);
    }
}

static void gd3_parse(const vgm_song *song, vgm_metadata *meta)
{
    uint32_t off = song->gd3_offset;
    uint32_t length;
    const uint8_t *payload;
    size_t units;
    size_t pos = 0u;
    char field[VGM_TEXT_NOTES];

    memset(meta, 0, sizeof(*meta));
    if (off == 0u || (uint64_t)off + 12u > song->size) {
        return;
    }
    if (memcmp(song->data + off, "Gd3 ", 4) != 0) {
        return;
    }
    length = rd32(song->data + off + 8u);
    payload = song->data + off + 12u;
    if ((uint64_t)length > (uint64_t)song->size - (off + 12u)) {
        length = (uint32_t)(song->size - (off + 12u));
    }
    units = (size_t)(length / 2u);

    gd3_field_pair(payload, units, &pos, meta->title, sizeof(meta->title));
    gd3_field_pair(payload, units, &pos, meta->game, sizeof(meta->game));
    gd3_field_pair(payload, units, &pos, meta->system, sizeof(meta->system));
    gd3_field_pair(payload, units, &pos, meta->author, sizeof(meta->author));

    gd3_field(payload, units, &pos, field, sizeof(field));
    util_trim(field);
    util_copy(meta->date, sizeof(meta->date), field);

    gd3_field(payload, units, &pos, field, sizeof(field));
    util_trim(field);
    util_copy(meta->ripper, sizeof(meta->ripper), field);

    gd3_field(payload, units, &pos, field, sizeof(field));
    util_trim(field);
    util_copy(meta->notes, sizeof(meta->notes), field);
}

/* ------------------------------------------------------------------ */
/* VGM command lengths                                                 */
/* ------------------------------------------------------------------ */

static uint32_t fixed_cmd_len(uint8_t cmd)
{
    if (cmd == 0x00u) {
        return 1u;
    }
    if (cmd == 0x30u || cmd == 0x31u || cmd == 0x3Fu
            || cmd == 0x4Fu || cmd == 0x50u
            || (cmd >= 0x32u && cmd <= 0x3Eu)) {
        return 2u;
    }
    if ((cmd >= 0x40u && cmd <= 0x4Eu)
            || (cmd >= 0x51u && cmd <= 0x5Fu)
            || cmd == 0x61u
            || (cmd >= 0xA0u && cmd <= 0xBFu)) {
        return 3u;
    }
    if (cmd == 0x62u || cmd == 0x63u || cmd == 0x66u
            || (cmd >= 0x70u && cmd <= 0x8Fu)) {
        return 1u;
    }
    if (cmd == 0x68u) {
        return 12u;
    }
    if (cmd == 0x90u || cmd == 0x91u) {
        return 5u;
    }
    if (cmd == 0x92u) {
        return 6u;
    }
    if (cmd == 0x93u) {
        return 11u;
    }
    if (cmd == 0x94u) {
        return 2u;
    }
    if (cmd == 0x95u) {
        return 5u;
    }
    if (cmd >= 0xC0u && cmd <= 0xDFu) {
        return 4u;
    }
    if (cmd >= 0xE0u) {
        return 5u;
    }
    return 0u; /* invalid / undefined */
}

static int vgm_cmd_len(const vgm_song *song, size_t pos, uint32_t *length)
{
    uint8_t cmd;
    uint32_t fixed;

    if (song == NULL || length == NULL || pos >= song->data_end) {
        return 0;
    }
    cmd = song->data[pos];
    if (cmd == 0x67u) {
        uint32_t block;
        uint64_t total;

        if ((uint64_t)pos + 7u > song->data_end) {
            return 0;
        }
        block = rd32(song->data + pos + 3u);
        total = 7u + (uint64_t)block;
        if (total > (uint64_t)song->data_end - pos) {
            return 0;
        }
        *length = (uint32_t)total;
        return 1;
    }
    fixed = fixed_cmd_len(cmd);
    if (fixed == 0u) {
        return 0;
    }
    if ((uint64_t)pos + fixed > song->data_end) {
        return 0;
    }
    *length = fixed;
    return 1;
}

static uint32_t command_wait(uint8_t cmd, const uint8_t *p)
{
    if (cmd == 0x61u) {
        return rd16(p + 1u);
    }
    if (cmd == 0x62u) {
        return 735u;
    }
    if (cmd == 0x63u) {
        return 882u;
    }
    if (cmd >= 0x70u && cmd <= 0x7Fu) {
        return (uint32_t)(cmd & 0x0Fu) + 1u;
    }
    if (cmd >= 0x80u && cmd <= 0x8Fu) {
        return (uint32_t)(cmd & 0x0Fu);
    }
    return 0u;
}

/* ------------------------------------------------------------------ */
/* Stream scan                                                         */
/* ------------------------------------------------------------------ */

static int scan_stream(vgm_song *song, char *err, size_t cap)
{
    size_t pos = song->data_offset;
    uint64_t total = 0u;
    uint64_t loop_start = 0u;
    int loop_found = 0;
    int saw_end = 0;

    while (pos < song->data_end) {
        uint8_t cmd;
        uint32_t length;

        if (song->loop_offset != 0u && pos == song->loop_offset) {
            loop_start = total;
            loop_found = 1;
        }

        cmd = song->data[pos];
        if (cmd == 0x66u) {
            saw_end = 1;
            pos++;
            break;
        }
        if (!vgm_cmd_len(song, pos, &length)) {
            err_set(err, cap,
                    "Повреждённый VGM-поток: неизвестная или обрезанная "
                    "команда 0x%02X по смещению 0x%08lX.",
                    (unsigned)cmd, (unsigned long)pos);
            return 0;
        }
        total += command_wait(cmd, song->data + pos);
        pos += length;
    }

    song->scanned_samples = total;
    if (!saw_end) {
        warn_add(song, "в файле нет команды конца 0x66");
    }
    if (song->loop_offset != 0u && !loop_found) {
        warn_add(song, "некорректная точка повтора");
        song->loop_offset = 0u;
    }
    if (song->total_samples == 0u) {
        song->total_samples = total;
    }
    if (song->loop_offset != 0u) {
        if (song->loop_samples == 0u && song->total_samples > loop_start) {
            song->loop_samples = song->total_samples - loop_start;
        }
        if (song->loop_samples == 0u
                || song->total_samples == 0u
                || loop_start >= song->total_samples) {
            warn_add(song, "повтор отключён: пустой или некорректный цикл");
            song->loop_offset = 0u;
            song->loop_samples = 0u;
            loop_start = 0u;
        }
    } else {
        song->loop_samples = 0u;
        loop_start = 0u;
    }
    song->loop_start_samples = loop_start;
    song->has_loop = (song->loop_offset != 0u && song->loop_samples != 0u);
    return 1;
}

/* ------------------------------------------------------------------ */
/* File loading                                                        */
/* ------------------------------------------------------------------ */

static int read_file(const char *path, uint8_t **out, size_t *out_size,
                     uint64_t *disk_size, char *err, size_t cap)
{
    FILE *fp;
    long long size64;
    uint8_t *buf = NULL;

    *out = NULL;
    *out_size = 0u;
    *disk_size = 0u;

    fp = util_fopen_utf8(path, "rb");
    if (fp == NULL) {
        err_set(err, cap, "Не удалось открыть файл.");
        return 0;
    }
    if (_fseeki64(fp, 0, SEEK_END) != 0
            || (size64 = _ftelli64(fp)) < 0
            || _fseeki64(fp, 0, SEEK_SET) != 0) {
        fclose(fp);
        err_set(err, cap, "Не удалось определить размер файла.");
        return 0;
    }
    if (size64 == 0) {
        fclose(fp);
        err_set(err, cap, "Файл пуст.");
        return 0;
    }
    if ((unsigned long long)size64 > VGM_MAX_FILE_SIZE) {
        fclose(fp);
        err_set(err, cap, "Файл слишком большой.");
        return 0;
    }

    buf = (uint8_t *)malloc((size_t)size64);
    if (buf == NULL) {
        fclose(fp);
        err_set(err, cap, "Недостаточно памяти для загрузки файла.");
        return 0;
    }
    if (fread(buf, 1u, (size_t)size64, fp) != (size_t)size64) {
        free(buf);
        fclose(fp);
        err_set(err, cap, "Ошибка чтения файла.");
        return 0;
    }
    fclose(fp);

    *out = buf;
    *out_size = (size_t)size64;
    *disk_size = (uint64_t)size64;
    return 1;
}

static int gzip_decode(const uint8_t *src, size_t src_size,
                       uint8_t **out, size_t *out_size,
                       char *err, size_t cap)
{
    size_t off = 10u;
    size_t payload;
    size_t decoded = 0u;
    unsigned flags;
    void *buf;

    *out = NULL;
    *out_size = 0u;

    if (src_size < 18u || src[0] != 0x1Fu || src[1] != 0x8Bu || src[2] != 0x08u) {
        err_set(err, cap, "Повреждённый gzip-заголовок.");
        return 0;
    }
    flags = src[3];
    if (flags & 0x04u) { /* FEXTRA */
        uint16_t xlen;
        if (off + 2u > src_size) {
            goto bad;
        }
        xlen = rd16(src + off);
        off += 2u;
        if ((uint64_t)off + xlen > src_size) {
            goto bad;
        }
        off += xlen;
    }
    if (flags & 0x08u) { /* FNAME */
        while (off < src_size && src[off] != 0u) {
            off++;
        }
        if (off >= src_size) {
            goto bad;
        }
        off++;
    }
    if (flags & 0x10u) { /* FCOMMENT */
        while (off < src_size && src[off] != 0u) {
            off++;
        }
        if (off >= src_size) {
            goto bad;
        }
        off++;
    }
    if (flags & 0x02u) { /* FHCRC */
        off += 2u;
    }
    if (off >= src_size || src_size - off < 8u) {
        goto bad;
    }
    payload = src_size - off - 8u;
    if (payload == 0u) {
        goto bad;
    }

    buf = tinfl_decompress_mem_to_heap(src + off, payload, &decoded, 0);
    if (buf == NULL || decoded == 0u) {
        if (buf != NULL) {
            free(buf);
        }
        err_set(err, cap, "Не удалось распаковать .vgz-файл.");
        return 0;
    }
    if (decoded > VGM_MAX_DECODED_SIZE) {
        free(buf);
        err_set(err, cap, "Распакованный VGM слишком большой.");
        return 0;
    }
    *out = (uint8_t *)buf;
    *out_size = decoded;
    return 1;

bad:
    err_set(err, cap, "Повреждённый gzip-заголовок.");
    return 0;
}

static int clock_is_present(const uint8_t *data, size_t size, uint32_t off)
{
    return ((uint64_t)off + 4u <= size) && rd32(data + off) != 0u;
}

static int parse_song(uint8_t *data, size_t size, uint64_t disk_size,
                      vgm_song *song, char *err, size_t cap)
{
    uint32_t eof_field;
    uint64_t eof;
    uint32_t gd3_field;
    uint32_t gd3;
    uint32_t loop_field;
    uint32_t loop;
    uint32_t raw_clock;

    memset(song, 0, sizeof(*song));
    song->data = data;
    song->size = size;
    song->disk_size = disk_size;

    if (size < 0x40u || memcmp(data, "Vgm ", 4) != 0) {
        err_set(err, cap, "Это не файл VGM.");
        return 0;
    }

    song->version = rd32(data + 0x08u);
    if (song->version >= 0x150u) {
        song->data_offset = rd32(data + 0x34u);
        if (song->data_offset != 0u) {
            song->data_offset += 0x34u;
        }
    }
    if (song->data_offset == 0u) {
        song->data_offset = 0x40u;
    }
    if (song->data_offset >= size) {
        err_set(err, cap, "Некорректное смещение данных VGM.");
        return 0;
    }

    eof_field = rd32(data + 0x04u);
    eof = eof_field != 0u ? (uint64_t)eof_field + 4u : (uint64_t)size;
    if (eof > size || eof <= song->data_offset) {
        eof = size;
    }

    gd3_field = rd32(data + 0x14u);
    gd3 = gd3_field != 0u ? gd3_field + 0x14u : 0u;
    if (gd3 != 0u && ((uint64_t)gd3 + 12u > size)) {
        gd3 = 0u;
    }
    song->gd3_offset = gd3;

    song->data_end = (uint32_t)eof;
    if (gd3 != 0u && gd3 >= song->data_offset && gd3 < song->data_end) {
        song->data_end = gd3;
    }
    if (song->data_end <= song->data_offset) {
        err_set(err, cap, "Пустой поток данных VGM.");
        return 0;
    }

    loop_field = rd32(data + 0x1Cu);
    loop = loop_field != 0u ? loop_field + 0x1Cu : 0u;
    if (loop != 0u && (loop < song->data_offset || loop >= song->data_end)) {
        loop = 0u;
    }
    song->loop_offset = loop;

    song->total_samples = rd32(data + 0x18u);
    song->loop_samples = rd32(data + 0x20u);

    raw_clock = rd32(data + 0x50u);
    song->clock = raw_clock & 0x3FFFFFFFu;
    if (song->clock == 0u) {
        err_set(err, cap,
                "В файле нет YM3812. Поддерживается только OPL2/YM3812.");
        return 0;
    }
    song->hard_pan = (raw_clock & 0x80000000u) != 0u;
    song->chip_count = (raw_clock & 0x40000000u) != 0u ? 2 : 1;
    if (song->chip_count == 1) {
        song->hard_pan = 0;
    }

    /* Other chip clocks: report them, but do not reject the file. */
    {
        static const uint32_t other_clocks[] = {
            0x0Cu, 0x10u, 0x2Cu, 0x30u, 0x38u, 0x40u, 0x44u, 0x48u,
            0x4Cu, 0x54u, 0x58u, 0x5Cu, 0x60u, 0x64u, 0x68u, 0x6Cu,
            0x70u, 0x74u
        };
        size_t i;
        for (i = 0u; i < sizeof(other_clocks) / sizeof(other_clocks[0]); i++) {
            if (clock_is_present(data, size, other_clocks[i])) {
                song->unsupported_chips = 1;
                break;
            }
        }
        if (song->unsupported_chips) {
            warn_add(song, "другие чипы в файле не воспроизводятся");
        }
    }

    if (!scan_stream(song, err, cap)) {
        return 0;
    }
    gd3_parse(song, &song->meta);
    return 1;
}

/* ------------------------------------------------------------------ */
/* Player helpers                                                      */
/* ------------------------------------------------------------------ */

static void player_lock(vgm_player *p)
{
#ifdef _WIN32
    EnterCriticalSection(&p->lock);
#else
    (void)p;
#endif
}

static void player_unlock(vgm_player *p)
{
#ifdef _WIN32
    LeaveCriticalSection(&p->lock);
#else
    (void)p;
#endif
}

static void reset_runtime_locked(vgm_player *p)
{
    int i;

    for (i = 0; i < 2; i++) {
        if (p->chips[i] != NULL) {
            ym3812_reset(p->chips[i]);
        }
    }
    p->pos = p->song.data_offset;
    p->wait_left = 0u;
    p->frac = 0u;
    p->native_pos = 0u;
    p->loops_done = 0u;
    p->ended = 0;
    p->error[0] = '\0';
}

static uint32_t wait_to_native(vgm_player *p, uint32_t samples)
{
    uint64_t q;

    p->frac += (uint64_t)samples * (uint64_t)YM3812_NATIVE_RATE;
    q = p->frac / 44100u;
    p->frac %= 44100u;
    if (q > 0xFFFFFFFFu) {
        q = 0xFFFFFFFFu;
    }
    return (uint32_t)q;
}

static void runtime_fail(vgm_player *p, const char *message)
{
    util_copy(p->error, sizeof(p->error), message);
    p->playing = 0;
    p->ended = 1;
}

static void handle_end(vgm_player *p)
{
    if (p->loop && p->song.has_loop && p->song.loop_offset != 0u
            && p->loops_done < VGM_MAX_LOOPS) {
        p->pos = p->song.loop_offset;
        p->loops_done++;
        return;
    }
    if (p->loops_done >= VGM_MAX_LOOPS) {
        util_copy(p->error, sizeof(p->error), "Слишком много повторов.");
    }
    p->ended = 1;
    p->playing = 0;
}

/* Execute one command.  Waits are turned into wait_left. */
static void execute_one(vgm_player *p)
{
    size_t pos = p->pos;
    uint8_t cmd;
    uint32_t length = 0u;
    uint32_t wait = 0u;
    int has_wait = 0;

    if (pos < p->song.data_offset || pos >= p->song.data_end) {
        p->ended = 1;
        p->playing = 0;
        return;
    }

    cmd = p->song.data[pos];
    if (cmd == 0x66u) {
        handle_end(p);
        return;
    }
    if (!vgm_cmd_len(&p->song, pos, &length)) {
        runtime_fail(p, "Ошибка в VGM-потоке (неизвестная команда).");
        return;
    }

    switch (cmd) {
    case 0x5Au: /* YM3812 write */
        if (p->chips[0] != NULL) {
            ym3812_write(p->chips[0], p->song.data[pos + 1u],
                         p->song.data[pos + 2u]);
        }
        break;
    case 0xAAu: /* YM3812 write, second chip */
        if (p->chips[1] != NULL) {
            ym3812_write(p->chips[1], p->song.data[pos + 1u],
                         p->song.data[pos + 2u]);
        }
        break;
    default:
        if (cmd == 0x61u || cmd == 0x62u || cmd == 0x63u
                || (cmd >= 0x70u && cmd <= 0x8Fu)) {
            wait = command_wait(cmd, p->song.data + pos);
            has_wait = 1;
        }
        break;
    }

    p->pos = pos + length;
    if (has_wait) {
        p->wait_left = wait_to_native(p, wait);
    }
}

static int16_t clip16(int32_t v)
{
    if (v > 32767) {
        return 32767;
    }
    if (v < -32768) {
        return -32768;
    }
    return (int16_t)v;
}

/*
 * Render or discard frames.  When force is non-zero the command stream is
 * advanced even if the player is paused (used by seeking).  When out is NULL
 * the chip output is generated but only discarded, so envelope and LFO state
 * stay correct after a seek.
 */
static void render_locked(vgm_player *p, int16_t *out, uint32_t frames,
                          int force, int discard)
{
    uint32_t done = 0u;
    uint32_t budget = 0u;
    int32_t gain0l = 256, gain0r = 256;
    int32_t gain1l = 0, gain1r = 0;

    if (!discard && out != NULL && frames > 0u) {
        memset(out, 0, (size_t)frames * 2u * sizeof(int16_t));
    }
    if (!p->loaded || frames == 0u) {
        return;
    }

    if (p->song.chip_count >= 2) {
        if (p->song.hard_pan) {
            gain0l = 256; gain0r = 0;
            gain1l = 0;   gain1r = 256;
        } else {
            gain0l = 128; gain0r = 128;
            gain1l = 128; gain1r = 128;
        }
    }

    while (done < frames) {
        uint32_t n;

        if (p->wait_left > 0u) {
            n = frames - done;
            if (n > p->wait_left) {
                n = p->wait_left;
            }
            if (n > VGM_SCRATCH_FRAMES) {
                n = VGM_SCRATCH_FRAMES;
            }

            if (p->chips[0] != NULL) {
                ym3812_generate(p->chips[0], p->scratch0, n);
            } else {
                memset(p->scratch0, 0, (size_t)n * sizeof(int16_t));
            }
            if (p->chips[1] != NULL) {
                ym3812_generate(p->chips[1], p->scratch1, n);
            } else {
                memset(p->scratch1, 0, (size_t)n * sizeof(int16_t));
            }

            if (!discard && out != NULL) {
                uint32_t i;
                int16_t *dst = out + (size_t)done * 2u;
                for (i = 0u; i < n; i++) {
                    int32_t l = (int32_t)p->scratch0[i] * gain0l
                              + (int32_t)p->scratch1[i] * gain1l;
                    int32_t r = (int32_t)p->scratch0[i] * gain0r
                              + (int32_t)p->scratch1[i] * gain1r;
                    dst[i * 2u] = clip16(l >> 8);
                    dst[i * 2u + 1u] = clip16(r >> 8);
                }
            }

            p->wait_left -= n;
            p->native_pos += n;
            done += n;
            continue;
        }

        if (p->ended || (!p->playing && !force)) {
            break;
        }
        execute_one(p);
        if (++budget > 2000000u) {
            runtime_fail(p, "Слишком много команд без задержки.");
            break;
        }
    }
}

/* ------------------------------------------------------------------ */
/* Public API                                                          */
/* ------------------------------------------------------------------ */

vgm_player *vgm_player_create(void)
{
    vgm_player *p = (vgm_player *)calloc(1u, sizeof(*p));

    if (p == NULL) {
        return NULL;
    }
#ifdef _WIN32
    InitializeCriticalSection(&p->lock);
#endif
    return p;
}

void vgm_player_destroy(vgm_player *player)
{
    if (player == NULL) {
        return;
    }
    vgm_unload(player);
#ifdef _WIN32
    DeleteCriticalSection(&player->lock);
#endif
    free(player);
}

int vgm_load(vgm_player *player, const char *path_utf8,
             char *err, size_t errcap)
{
    uint8_t *raw = NULL;
    size_t raw_size = 0u;
    uint64_t disk_size = 0u;
    uint8_t *decoded = NULL;
    size_t decoded_size = 0u;
    vgm_song song;
    ym3812_t *new_chips[2] = { NULL, NULL };
    int i;

    if (err != NULL && errcap > 0u) {
        err[0] = '\0';
    }
    if (player == NULL || path_utf8 == NULL) {
        err_set(err, errcap, "Некорректный путь к файлу.");
        return 0;
    }
    if (!read_file(path_utf8, &raw, &raw_size, &disk_size, err, errcap)) {
        return 0;
    }

    if (raw_size >= 2u && raw[0] == 0x1Fu && raw[1] == 0x8Bu) {
        if (!gzip_decode(raw, raw_size, &decoded, &decoded_size, err, errcap)) {
            free(raw);
            return 0;
        }
        free(raw);
        raw = decoded;
        raw_size = decoded_size;
    }

    memset(&song, 0, sizeof(song));
    if (!parse_song(raw, raw_size, disk_size, &song, err, errcap)) {
        song_free(&song);
        return 0;
    }

    for (i = 0; i < song.chip_count; i++) {
        new_chips[i] = ym3812_create(YM3812_NATIVE_RATE);
        if (new_chips[i] == NULL) {
            while (i > 0) {
                i--;
                ym3812_destroy(new_chips[i]);
            }
            song_free(&song);
            err_set(err, errcap, "Не удалось создать эмулятор YM3812.");
            return 0;
        }
    }

    player_lock(player);
    song_free(&player->song);
    for (i = 0; i < 2; i++) {
        if (player->chips[i] != NULL) {
            ym3812_destroy(player->chips[i]);
        }
        player->chips[i] = NULL;
    }
    player->song = song;
    for (i = 0; i < 2; i++) {
        player->chips[i] = new_chips[i];
    }
    player->loaded = 1;
    player->playing = 0;
    reset_runtime_locked(player);
    player_unlock(player);
    return 1;
}

void vgm_unload(vgm_player *player)
{
    int i;

    if (player == NULL) {
        return;
    }
    player_lock(player);
    for (i = 0; i < 2; i++) {
        if (player->chips[i] != NULL) {
            ym3812_destroy(player->chips[i]);
            player->chips[i] = NULL;
        }
    }
    song_free(&player->song);
    player->loaded = 0;
    player->playing = 0;
    player->ended = 0;
    player->pos = 0u;
    player->wait_left = 0u;
    player->frac = 0u;
    player->native_pos = 0u;
    player->error[0] = '\0';
    player_unlock(player);
}

int vgm_is_loaded(const vgm_player *player)
{
    int loaded;

    if (player == NULL) {
        return 0;
    }
    player_lock((vgm_player *)player);
    loaded = player->loaded;
    player_unlock((vgm_player *)player);
    return loaded;
}

void vgm_get_metadata(const vgm_player *player, vgm_metadata *out)
{
    if (out == NULL) {
        return;
    }
    memset(out, 0, sizeof(*out));
    if (player == NULL) {
        return;
    }
    player_lock((vgm_player *)player);
    if (player->loaded) {
        *out = player->song.meta;
    }
    player_unlock((vgm_player *)player);
}

void vgm_get_info(const vgm_player *player, vgm_info *out)
{
    if (out == NULL) {
        return;
    }
    memset(out, 0, sizeof(*out));
    if (player == NULL) {
        return;
    }
    player_lock((vgm_player *)player);
    if (player->loaded) {
        out->duration = (double)player->song.total_samples / 44100.0;
        out->loop_start = (double)player->song.loop_start_samples / 44100.0;
        out->loop_length = (double)player->song.loop_samples / 44100.0;
        out->has_loop = player->song.has_loop;
        out->chip_count = player->song.chip_count;
        out->unsupported_chips = player->song.unsupported_chips;
        out->stereo_hard_pan = player->song.hard_pan;
        out->clock = player->song.clock;
        out->total_samples = player->song.total_samples;
        out->loop_samples = player->song.loop_samples;
        out->file_size = player->song.disk_size;
        out->decoded_size = player->song.size;
        util_copy(out->warning, sizeof(out->warning), player->song.warning);
    }
    player_unlock((vgm_player *)player);
}

int vgm_get_error(const vgm_player *player, char *err, size_t errcap)
{
    if (err != NULL && errcap > 0u) {
        err[0] = '\0';
    }
    if (player == NULL || err == NULL || errcap == 0u) {
        return 0;
    }
    player_lock((vgm_player *)player);
    util_copy(err, errcap, player->error);
    player_unlock((vgm_player *)player);
    return err[0] != '\0';
}

void vgm_play(vgm_player *player)
{
    if (player == NULL) {
        return;
    }
    player_lock(player);
    if (player->loaded) {
        if (player->ended || player->pos >= player->song.data_end) {
            reset_runtime_locked(player);
        }
        player->ended = 0;
        player->playing = 1;
    }
    player_unlock(player);
}

void vgm_pause(vgm_player *player)
{
    if (player == NULL) {
        return;
    }
    player_lock(player);
    player->playing = 0;
    player_unlock(player);
}

void vgm_stop(vgm_player *player)
{
    if (player == NULL) {
        return;
    }
    player_lock(player);
    if (player->loaded) {
        reset_runtime_locked(player);
    }
    player->playing = 0;
    player->ended = 0;
    player_unlock(player);
}

void vgm_toggle_play(vgm_player *player)
{
    int playing;

    if (player == NULL) {
        return;
    }
    player_lock(player);
    playing = player->playing && !player->ended;
    player_unlock(player);
    if (playing) {
        vgm_pause(player);
    } else {
        vgm_play(player);
    }
}

void vgm_seek(vgm_player *player, double seconds)
{
    uint64_t target;
    int was_playing;

    if (player == NULL) {
        return;
    }
    player_lock(player);
    if (!player->loaded) {
        player_unlock(player);
        return;
    }
    if (seconds < 0.0) {
        seconds = 0.0;
    }
    if (seconds * 44100.0 > (double)player->song.total_samples) {
        seconds = (double)player->song.total_samples / 44100.0;
    }
    target = (uint64_t)(seconds * (double)YM3812_NATIVE_RATE + 0.5);

    was_playing = player->playing;
    reset_runtime_locked(player);
    while (player->native_pos < target && !player->ended) {
        uint32_t chunk = (uint32_t)(target - player->native_pos);
        if (chunk > 16384u) {
            chunk = 16384u;
        }
        render_locked(player, NULL, chunk, 1, 1);
    }
    if (player->ended) {
        player->playing = 0;
    } else {
        player->playing = was_playing;
    }
    player_unlock(player);
}

void vgm_set_loop(vgm_player *player, int enabled)
{
    if (player == NULL) {
        return;
    }
    player_lock(player);
    player->loop = enabled ? 1 : 0;
    player_unlock(player);
}

int vgm_get_loop(const vgm_player *player)
{
    int loop;

    if (player == NULL) {
        return 0;
    }
    player_lock((vgm_player *)player);
    loop = player->loop;
    player_unlock((vgm_player *)player);
    return loop;
}

int vgm_is_playing(const vgm_player *player)
{
    int playing;

    if (player == NULL) {
        return 0;
    }
    player_lock((vgm_player *)player);
    playing = player->loaded && player->playing && !player->ended;
    player_unlock((vgm_player *)player);
    return playing;
}

int vgm_is_ended(const vgm_player *player)
{
    int ended;

    if (player == NULL) {
        return 1;
    }
    player_lock((vgm_player *)player);
    ended = player->ended;
    player_unlock((vgm_player *)player);
    return ended;
}

double vgm_position(const vgm_player *player)
{
    double pos;

    if (player == NULL) {
        return 0.0;
    }
    player_lock((vgm_player *)player);
    pos = (double)player->native_pos / (double)YM3812_NATIVE_RATE;
    player_unlock((vgm_player *)player);
    return pos;
}

double vgm_duration(const vgm_player *player)
{
    double duration;

    if (player == NULL) {
        return 0.0;
    }
    player_lock((vgm_player *)player);
    duration = (double)player->song.total_samples / 44100.0;
    player_unlock((vgm_player *)player);
    return duration;
}

void vgm_render(vgm_player *player, int16_t *stereo, uint32_t frames)
{
    if (player == NULL || stereo == NULL || frames == 0u) {
        return;
    }
    player_lock(player);
    if (!player->loaded || !player->playing || player->ended) {
        memset(stereo, 0, (size_t)frames * 2u * sizeof(int16_t));
    } else {
        render_locked(player, stereo, frames, 0, 0);
    }
    player_unlock(player);
}
