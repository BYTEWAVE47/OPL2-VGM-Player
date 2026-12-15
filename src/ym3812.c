/*
 * ym3812.c - Yamaha YM3812 (OPL2) emulator
 *
 * v1.2.0: портированы ключевые части Nuked OPL2 Lite (LGPL 2.1):
 *   - logsinrom/exprom ROM-таблицы (Matthew Gambrell, Olli Niemitalo)
 *   - Envelope generator с eg_timer / eg_add / eg_state (dithering)
 *   - OutputCrush — эмуляция 16-битного ЦАП
 *   - Точное условие decay→sustain по reg_sl
 *   - Статус-регистр возвращает 0x06 в младших битах
 *
 * Синтез — целочисленный, детерминированный.
 */

#include "ym3812.h"
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------ */
/* Константы                                                          */
/* ------------------------------------------------------------------ */

#define YM_OPS       18
#define YM_CHANNELS  9

/* EG states (Nuked-совместимые) */
enum {
    EG_ATTACK = 0,
    EG_DECAY,
    EG_SUSTAIN,
    EG_RELEASE
};

/* ------------------------------------------------------------------ */
/* Таблицы (static const)                                             */
/* ------------------------------------------------------------------ */

/* КОПИРОВАТЬ ИЗ opl2.c — logsinrom[256] */
static const uint16_t logsinrom[256] = {
    0x859, 0x6c3, 0x607, 0x58b, 0x52e, 0x4e4, 0x4a6, 0x471,
    0x443, 0x41a, 0x3f5, 0x3d3, 0x3b5, 0x398, 0x37e, 0x365,
    0x34e, 0x339, 0x324, 0x311, 0x2ff, 0x2ed, 0x2dc, 0x2cd,
    0x2bd, 0x2af, 0x2a0, 0x293, 0x286, 0x279, 0x26d, 0x261,
    0x256, 0x24b, 0x240, 0x236, 0x22c, 0x222, 0x218, 0x20f,
    0x206, 0x1fd, 0x1f5, 0x1ec, 0x1e4, 0x1dc, 0x1d4, 0x1cd,
    0x1c5, 0x1be, 0x1b7, 0x1b0, 0x1a9, 0x1a2, 0x19b, 0x195,
    0x18f, 0x188, 0x182, 0x17c, 0x177, 0x171, 0x16b, 0x166,
    0x160, 0x15b, 0x155, 0x150, 0x14b, 0x146, 0x141, 0x13c,
    0x137, 0x133, 0x12e, 0x129, 0x125, 0x121, 0x11c, 0x118,
    0x114, 0x10f, 0x10b, 0x107, 0x103, 0x0ff, 0x0fb, 0x0f8,
    0x0f4, 0x0f0, 0x0ec, 0x0e9, 0x0e5, 0x0e2, 0x0de, 0x0db,
    0x0d7, 0x0d4, 0x0d1, 0x0cd, 0x0ca, 0x0c7, 0x0c4, 0x0c1,
    0x0be, 0x0bb, 0x0b8, 0x0b5, 0x0b2, 0x0af, 0x0ac, 0x0a9,
    0x0a7, 0x0a4, 0x0a1, 0x09f, 0x09c, 0x099, 0x097, 0x094,
    0x092, 0x08f, 0x08d, 0x08a, 0x088, 0x086, 0x083, 0x081,
    0x07f, 0x07d, 0x07a, 0x078, 0x076, 0x074, 0x072, 0x070,
    0x06e, 0x06c, 0x06a, 0x068, 0x066, 0x064, 0x062, 0x060,
    0x05e, 0x05c, 0x05b, 0x059, 0x057, 0x055, 0x053, 0x052,
    0x050, 0x04e, 0x04d, 0x04b, 0x04a, 0x048, 0x046, 0x045,
    0x043, 0x042, 0x040, 0x03f, 0x03e, 0x03c, 0x03b, 0x039,
    0x038, 0x037, 0x035, 0x034, 0x033, 0x031, 0x030, 0x02f,
    0x02e, 0x02d, 0x02b, 0x02a, 0x029, 0x028, 0x027, 0x026,
    0x025, 0x024, 0x023, 0x022, 0x021, 0x020, 0x01f, 0x01e,
    0x01d, 0x01c, 0x01b, 0x01a, 0x019, 0x018, 0x017, 0x017,
    0x016, 0x015, 0x014, 0x014, 0x013, 0x012, 0x011, 0x011,
    0x010, 0x00f, 0x00f, 0x00e, 0x00d, 0x00d, 0x00c, 0x00c,
    0x00b, 0x00a, 0x00a, 0x009, 0x009, 0x008, 0x008, 0x007,
    0x007, 0x007, 0x006, 0x006, 0x005, 0x005, 0x005, 0x004,
    0x004, 0x004, 0x003, 0x003, 0x003, 0x002, 0x002, 0x002,
    0x002, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001,
    0x000, 0x000, 0x000, 0x000, 0x000, 0x000, 0x000, 0x000
};

/* КОПИРОВАТЬ ИЗ opl2.c — exprom[256] */
static const uint16_t exprom[256] = {
    0x7fa, 0x7f5, 0x7ef, 0x7ea, 0x7e4, 0x7df, 0x7da, 0x7d4,
    0x7cf, 0x7c9, 0x7c4, 0x7bf, 0x7b9, 0x7b4, 0x7ae, 0x7a9,
    0x7a4, 0x79f, 0x799, 0x794, 0x78f, 0x78a, 0x784, 0x77f,
    0x77a, 0x775, 0x770, 0x76a, 0x765, 0x760, 0x75b, 0x756,
    0x751, 0x74c, 0x747, 0x742, 0x73d, 0x738, 0x733, 0x72e,
    0x729, 0x724, 0x71f, 0x71a, 0x715, 0x710, 0x70b, 0x706,
    0x702, 0x6fd, 0x6f8, 0x6f3, 0x6ee, 0x6e9, 0x6e5, 0x6e0,
    0x6db, 0x6d6, 0x6d2, 0x6cd, 0x6c8, 0x6c4, 0x6bf, 0x6ba,
    0x6b5, 0x6b1, 0x6ac, 0x6a8, 0x6a3, 0x69e, 0x69a, 0x695,
    0x691, 0x68c, 0x688, 0x683, 0x67f, 0x67a, 0x676, 0x671,
    0x66d, 0x668, 0x664, 0x65f, 0x65b, 0x657, 0x652, 0x64e,
    0x649, 0x645, 0x641, 0x63c, 0x638, 0x634, 0x630, 0x62b,
    0x627, 0x623, 0x61e, 0x61a, 0x616, 0x612, 0x60e, 0x609,
    0x605, 0x601, 0x5fd, 0x5f9, 0x5f5, 0x5f0, 0x5ec, 0x5e8,
    0x5e4, 0x5e0, 0x5dc, 0x5d8, 0x5d4, 0x5d0, 0x5cc, 0x5c8,
    0x5c4, 0x5c0, 0x5bc, 0x5b8, 0x5b4, 0x5b0, 0x5ac, 0x5a8,
    0x5a4, 0x5a0, 0x59c, 0x599, 0x595, 0x591, 0x58d, 0x589,
    0x585, 0x581, 0x57e, 0x57a, 0x576, 0x572, 0x56f, 0x56b,
    0x567, 0x563, 0x560, 0x55c, 0x558, 0x554, 0x551, 0x54d,
    0x549, 0x546, 0x542, 0x53e, 0x53b, 0x537, 0x534, 0x530,
    0x52c, 0x529, 0x525, 0x522, 0x51e, 0x51b, 0x517, 0x514,
    0x510, 0x50c, 0x509, 0x506, 0x502, 0x4ff, 0x4fb, 0x4f8,
    0x4f4, 0x4f1, 0x4ed, 0x4ea, 0x4e7, 0x4e3, 0x4e0, 0x4dc,
    0x4d9, 0x4d6, 0x4d2, 0x4cf, 0x4cc, 0x4c8, 0x4c5, 0x4c2,
    0x4be, 0x4bb, 0x4b8, 0x4b5, 0x4b1, 0x4ae, 0x4ab, 0x4a8,
    0x4a4, 0x4a1, 0x49e, 0x49b, 0x498, 0x494, 0x491, 0x48e,
    0x48b, 0x488, 0x485, 0x482, 0x47e, 0x47b, 0x478, 0x475,
    0x472, 0x46f, 0x46c, 0x469, 0x466, 0x463, 0x460, 0x45d,
    0x45a, 0x457, 0x454, 0x451, 0x44e, 0x44b, 0x448, 0x445,
    0x442, 0x43f, 0x43c, 0x439, 0x436, 0x433, 0x430, 0x42d,
    0x42a, 0x428, 0x425, 0x422, 0x41f, 0x41c, 0x419, 0x416,
    0x414, 0x411, 0x40e, 0x40b, 0x408, 0x406, 0x403, 0x400
};

static const uint8_t eg_incstep[4][4] = {
    { 0, 0, 0, 0 },
    { 1, 0, 0, 0 },
    { 1, 0, 1, 0 },
    { 1, 1, 1, 0 }
};

static const uint8_t op_channel[YM_OPS] = {
    0, 1, 2, 0, 1, 2, 3, 4, 5, 3, 4, 5, 6, 7, 8, 6, 7, 8
};

static const uint8_t channel_op[YM_CHANNELS][2] = {
    { 0,  3}, { 1,  4}, { 2,  5},
    { 6,  9}, { 7, 10}, { 8, 11},
    {12, 15}, {13, 16}, {14, 17}
};

static const int8_t slot_by_offset[0x20] = {
     0,  1,  2,  3,  4,  5, -1, -1,
     6,  7,  8,  9, 10, 11, -1, -1,
    12, 13, 14, 15, 16, 17, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1
};

static const uint8_t mult_x2[16] = {
    1, 2, 4, 6, 8, 10, 12, 14, 16, 18, 20, 20, 24, 24, 30, 30
};

static const uint8_t ksl_rom[16] = {
    0, 32, 40, 45, 48, 51, 53, 55, 56, 58, 59, 60, 61, 62, 63, 64
};

static const uint8_t ksl_shift[4] = { 8, 1, 2, 0 };

/* ------------------------------------------------------------------ */
/* Состояние                                                          */
/* ------------------------------------------------------------------ */

typedef struct {
    uint32_t phase;       /* 32-bit phase (full cycle = 2^32) */
    int32_t  out;         /* previous operator output */
    int32_t  prev_out;    /* output two samples ago (feedback) */
    uint16_t att;         /* eg_rout, 0..511 */
    uint16_t ksl_att;
    uint8_t  state;       /* EG_* */
    uint8_t  key;         /* combined key source */
    uint8_t  fm_key, rhythm_key, csm_key;
    uint8_t  eg_mute;     /* silenced by EG (for output mixer) */
    uint8_t  pg_reset;    /* phase reset request (one-shot) */
    uint8_t  eg_reset;    /* key-on envelope retrigger (one-shot) */
    uint8_t  am, vib, egt, ksr;
    uint8_t  mult, ksl, tl, ar, dr, sl, rr, wf;
} ym_op_t;

typedef struct {
    uint16_t fnum;
    uint32_t base_inc;
    uint8_t  block, key, fb, con, ksv;
    uint8_t  op[2];
} ym_channel_t;

struct ym3812 {
    uint32_t sample_rate;
    ym_channel_t ch[YM_CHANNELS];
    ym_op_t      op[YM_OPS];
    uint8_t      regs[256];

    uint8_t wse, csm, note_sel, rhythm, am_depth, vib_depth;
    uint8_t irq, t1_flag, t2_flag;

    uint8_t  timer1_preset, timer2_preset;
    uint8_t  timer1_running, timer2_running;
    uint16_t timer1_pos, timer2_pos;
    uint32_t timer1_frac, timer2_frac;

    uint32_t lfo_counter;
    uint8_t  trem_pos, vib_pos;
    uint16_t trem_att;

    uint32_t noise;
    uint8_t  rm_hh_bit2, rm_hh_bit3, rm_hh_bit7, rm_hh_bit8;
    uint8_t  rm_tc_bit3, rm_tc_bit5;
    uint8_t  csm_trigger;

    /* Nuked EG timing */
    uint32_t eg_timer;
    uint8_t  eg_timerrem;
    uint8_t  eg_state;
    uint8_t  eg_add;
    uint8_t  eg_timer_lo;

    uint8_t  rs_primed;
    int16_t  rs_prev, rs_cur;
    uint32_t rs_accum;
};

/* ------------------------------------------------------------------ */
/* Helpers                                                            */
/* ------------------------------------------------------------------ */

static uint32_t normalize_rate(uint32_t rate) {
    if (rate == 0u) return YM3812_NATIVE_RATE;
    if (rate < 8000u) return 8000u;
    if (rate > 192000u) return 192000u;
    return rate;
}

/* ------------------------------------------------------------------ */
/* Sine/exp: Nuked-стиль                                              */
/* ------------------------------------------------------------------ */

static int16_t envelope_calc_exp(uint32_t level) {
    if (level > 0x1fff) level = 0x1fff;
    return (int16_t)((exprom[level & 0xffu] << 1) >> (level >> 8));
}

static int16_t envelope_sin0(uint16_t phase, uint16_t env) {
    uint16_t out, neg = 0;
    if (phase & 0x200) neg = 0xffff;
    if (phase & 0x100) out = logsinrom[(phase & 0xffu) ^ 0xffu];
    else               out = logsinrom[phase & 0xffu];
    return envelope_calc_exp(out + (env << 3)) ^ (int16_t)neg;
}

static int16_t envelope_sin1(uint16_t phase, uint16_t env) {
    uint16_t out;
    if (phase & 0x200) out = 0x1000;
    else if (phase & 0x100) out = logsinrom[(phase & 0xffu) ^ 0xffu];
    else               out = logsinrom[phase & 0xffu];
    return envelope_calc_exp(out + (env << 3));
}

static int16_t envelope_sin2(uint16_t phase, uint16_t env) {
    uint16_t out;
    if (phase & 0x100) out = logsinrom[(phase & 0xffu) ^ 0xffu];
    else               out = logsinrom[phase & 0xffu];
    return envelope_calc_exp(out + (env << 3));
}

static int16_t envelope_sin3(uint16_t phase, uint16_t env) {
    uint16_t out;
    if (phase & 0x100) out = 0x1000;
    else               out = logsinrom[phase & 0xffu];
    return envelope_calc_exp(out + (env << 3));
}

static int16_t (*const envelope_sin[4])(uint16_t, uint16_t) = {
    envelope_sin0, envelope_sin1, envelope_sin2, envelope_sin3
};

/* ------------------------------------------------------------------ */
/* OutputCrush: эмуляция 16-битного ЦАП                               */
/* ------------------------------------------------------------------ */

static int16_t output_crush(int32_t sample) {
    uint8_t shift;
    int32_t top;
    if (sample > 32767) sample = 32767;
    else if (sample < -32768) sample = -32768;
    top = sample >> 9;
    if (top < 0) top = (~top) & 63;
    else         top = top & 63;
    shift = 0;
    if (top & 32) shift = 6;
    else if ((top & 48) == 16) shift = 5;
    else if ((top & 56) == 8)  shift = 4;
    else if ((top & 60) == 4)  shift = 3;
    else if ((top & 62) == 2)  shift = 2;
    else if (top == 1) shift = 1;
    sample >>= shift;
    sample <<= shift;
    return (int16_t)sample;
}

/* ------------------------------------------------------------------ */
/* Frequency                                                          */
/* ------------------------------------------------------------------ */

static void update_op_ksl(const ym3812_t *c, ym_op_t *op, const ym_channel_t *ch) {
    int32_t ksl;
    (void)c;
    ksl = ((int32_t)ksl_rom[ch->fnum >> 6] << 2)
        - ((int32_t)(8u - ch->block) << 5);
    if (ksl < 0) ksl = 0;
    op->ksl_att = (uint16_t)ksl;
}

static void update_channel_frequency(ym3812_t *c, ym_channel_t *ch) {
    unsigned j;
    ch->ksv = (uint8_t)((ch->block << 1)
        | ((ch->fnum >> (9u - c->note_sel)) & 1u));
    ch->base_inc = ((uint32_t)ch->fnum << ch->block) << 12;
    for (j = 0; j < 2u; j++)
        update_op_ksl(c, &c->op[ch->op[j]], ch);
}

static uint32_t op_phase_increment(const ym3812_t *c, const ym_channel_t *ch,
                                   const ym_op_t *op) {
    uint32_t base = ch->base_inc;
    if (op->vib) {
        int32_t fnum = (int32_t)ch->fnum;
        int32_t range = (fnum >> 7) & 7;
        if ((c->vib_pos & 3u) == 0u) range = 0;
        else if (c->vib_pos & 1u) range >>= 1;
        if (c->vib_depth == 0u) range >>= 1;
        if (c->vib_pos & 4u) range = -range;
        fnum += range;
        if (fnum < 0) fnum = 0;
        else if (fnum > 1023) fnum = 1023;
        base = ((uint32_t)fnum << ch->block) << 12;
    }
    return (uint32_t)(((uint64_t)base * mult_x2[op->mult]) >> 1);
}

/* ------------------------------------------------------------------ */
/* Key state                                                          */
/* ------------------------------------------------------------------ */

static void op_update_key_state(ym_op_t *op) {
    uint8_t new_key = (uint8_t)(op->fm_key || op->rhythm_key || op->csm_key);
    if (new_key && !op->key) {
        op->key = 1u;
        op->pg_reset = 1u;   /* one-shot phase reset в PhaseGenerate */
        op->eg_reset = 1u;   /* key-on must retrigger the envelope even if
                                key-off/key-on happen between two samples */
    } else if (!new_key && op->key) {
        op->key = 0u;
        op->eg_reset = 0u;
    }
}

static void op_set_fm_key(ym_op_t *op, int on)     { op->fm_key = (uint8_t)(on != 0); op_update_key_state(op); }
static void op_set_rhythm_key(ym_op_t *op, int on) { op->rhythm_key = (uint8_t)(on != 0); op_update_key_state(op); }
static void op_set_csm_key(ym_op_t *op, int on)    { op->csm_key = (uint8_t)(on != 0); op_update_key_state(op); }

static void channel_key_on(ym3812_t *c, unsigned i) {
    op_set_fm_key(&c->op[c->ch[i].op[0]], 1);
    op_set_fm_key(&c->op[c->ch[i].op[1]], 1);
    c->ch[i].key = 1u;
}

static void channel_key_off(ym3812_t *c, unsigned i) {
    op_set_fm_key(&c->op[c->ch[i].op[0]], 0);
    op_set_fm_key(&c->op[c->ch[i].op[1]], 0);
    c->ch[i].key = 0u;
}

/* ------------------------------------------------------------------ */
/* Envelope generator: Nuked algorithm                               */
/* ------------------------------------------------------------------ */

static void op_update_envelope(ym3812_t *c, unsigned op_index) {
    ym_op_t *op = &c->op[op_index];
    const ym_channel_t *ch = &c->ch[op_channel[op_index]];
    uint8_t nonzero, rate, rate_hi, rate_lo, reg_rate = 0;
    uint8_t ks, eg_shift, shift;
    uint16_t eg_rout;
    int32_t  eg_inc;
    uint8_t  eg_off;
    uint8_t  reset = 0;

    if (op->eg_reset) {
        reset = 1;
        op->eg_reset = 0;
        reg_rate = op->ar;
    } else if (op->key && op->state == EG_RELEASE) {
        reset = 1;
        reg_rate = op->ar;
    } else {
        switch (op->state) {
        case EG_ATTACK:  reg_rate = op->ar; break;
        case EG_DECAY:   reg_rate = op->dr; break;
        case EG_SUSTAIN: if (!op->egt) reg_rate = op->rr; break;
        case EG_RELEASE: reg_rate = op->rr; break;
        }
    }

    if (reset) op->pg_reset = 1u;
    ks = (uint8_t)(ch->ksv >> ((op->ksr ^ 1) << 1));
    nonzero = (uint8_t)(reg_rate != 0);
    rate = (uint8_t)(ks + (reg_rate << 2));
    rate_hi = rate >> 2;
    rate_lo = rate & 0x03;
    if (rate_hi & 0x10) rate_hi = 0x0f;

    eg_shift = (uint8_t)(rate_hi + c->eg_add);
    shift = 0;
    if (nonzero) {
        if (rate_hi < 12) {
            if (c->eg_state) {
                switch (eg_shift) {
                case 12: shift = 1; break;
                case 13: shift = (rate_lo >> 1) & 0x01; break;
                case 14: shift = rate_lo & 0x01; break;
                default: break;
                }
            }
        } else {
            shift = (uint8_t)((rate_hi & 0x03)
                + eg_incstep[rate_lo][c->eg_timer_lo]);
            if (shift & 0x04) shift = 0x03;
            if (!shift) shift = c->eg_state;
        }
    }

    eg_rout = op->att;
    eg_inc = 0;
    eg_off = 0;

    if (reset && rate_hi == 0x0f) eg_rout = 0;
    if ((op->att & 0x1f8) == 0x1f8) eg_off = 1;

    op->eg_mute = (uint8_t)(op->state != EG_ATTACK && !reset && eg_off);
    if (op->eg_mute) eg_rout = 0x1ff;

    switch (op->state) {
    case EG_ATTACK:
        if (!op->att) op->state = EG_DECAY;
        else if (op->key && shift > 0 && rate_hi != 0x0f)
            eg_inc = (int32_t)(~op->att >> (4 - shift));
        break;
    case EG_DECAY:
        if ((op->att >> 4) == op->sl) op->state = EG_SUSTAIN;
        else if (!eg_off && !reset && shift > 0)
            eg_inc = 1 << (shift - 1);
        break;
    case EG_SUSTAIN:
    case EG_RELEASE:
        if (!eg_off && !reset && shift > 0)
            eg_inc = 1 << (shift - 1);
        break;
    }

    op->att = (uint16_t)(((int32_t)eg_rout + eg_inc) & 0x1ff);
    if (reset) op->state = EG_ATTACK;
    if (!op->key) op->state = EG_RELEASE;
}

/* ------------------------------------------------------------------ */
/* Rhythm noise                                                       */
/* ------------------------------------------------------------------ */

static uint8_t rhythm_xor(const ym3812_t *c) {
    return (uint8_t)((c->rm_hh_bit2 ^ c->rm_hh_bit7)
        | (c->rm_hh_bit3 ^ c->rm_tc_bit5)
        | (c->rm_tc_bit3 ^ c->rm_tc_bit5));
}

static void rhythm_update_bits(ym3812_t *c) {
    uint16_t hh = (uint16_t)((c->op[13].phase >> 22) & 0x03FFu);
    uint16_t tc = (uint16_t)((c->op[17].phase >> 22) & 0x03FFu);
    c->rm_hh_bit2 = (uint8_t)((hh >> 2) & 1u);
    c->rm_hh_bit3 = (uint8_t)((hh >> 3) & 1u);
    c->rm_hh_bit7 = (uint8_t)((hh >> 7) & 1u);
    c->rm_hh_bit8 = (uint8_t)((hh >> 8) & 1u);
    if (c->rhythm) {
        c->rm_tc_bit3 = (uint8_t)((tc >> 3) & 1u);
        c->rm_tc_bit5 = (uint8_t)((tc >> 5) & 1u);
    }
}

static uint16_t op_wave_index(const ym3812_t *c, unsigned op_index, uint32_t phase) {
    uint16_t index = (uint16_t)((phase >> 22) & 0x03FFu);
    if (c->rhythm) {
        switch (op_index) {
        case 13:
            index = (uint16_t)((rhythm_xor(c) << 9)
                | ((c->noise & 1u) ? 0x00D0u : 0x0034u));
            break;
        case 16:
            index = (uint16_t)((c->rm_hh_bit8 << 9)
                | ((c->rm_hh_bit8 ^ (c->noise & 1u)) << 8));
            break;
        case 17:
            index = (uint16_t)((rhythm_xor(c) << 9) | 0x0080u);
            break;
        default: break;
        }
    }
    return index;
}

/* ------------------------------------------------------------------ */
/* Operator generate                                                  */
/* ------------------------------------------------------------------ */

static int32_t op_generate(ym3812_t *c, unsigned op_index, uint32_t mod_phase) {
    ym_op_t *op = &c->op[op_index];
    uint32_t phase = op->phase + mod_phase;
    uint16_t index = op_wave_index(c, op_index, phase);
    uint8_t wf = c->wse ? op->wf : 0u;
    uint16_t att;
    int16_t  wave;
    int32_t  out;

    att = (uint16_t)(op->att
        + ((uint16_t)op->tl << 2)
        + (op->ksl_att >> ksl_shift[op->ksl & 3u]));
    if (op->am) att = (uint16_t)(att + c->trem_att);
    /* НЕ клампим — envelope_calc_exp сам обрабатывает level > 0x1fff */

    wave = envelope_sin[wf](index, att);
    out = (int32_t)wave * 8;  /* масштаб в Q15-подобный диапазон */

    op->prev_out = op->out;
    op->out = out;
    return out;
}

static void advance_op_phase(ym3812_t *c, unsigned op_index) {
    ym_op_t *op = &c->op[op_index];
    const ym_channel_t *ch = &c->ch[op_channel[op_index]];
    if (op->pg_reset) {
        op->phase = 0u;
        op->pg_reset = 0u;
    }
    op->phase += op_phase_increment(c, ch, op);
}

/* ------------------------------------------------------------------ */
/* Channel processing                                                 */
/* ------------------------------------------------------------------ */

static int32_t process_normal_channel(ym3812_t *c, unsigned ch_index) {
    ym_channel_t *ch = &c->ch[ch_index];
    ym_op_t *mod = &c->op[ch->op[0]];
    uint32_t fb_phase = 0u;
    int32_t mod_out, car_out;

    if (ch->fb != 0u) {
        int32_t avg = (mod->prev_out + mod->out) / 2;
        fb_phase = (uint32_t)((int64_t)avg * ((int64_t)1 << (ch->fb + 10)));
    }
    mod_out = op_generate(c, ch->op[0], fb_phase);

    if (ch->con == 0u) {
        uint32_t mp = (uint32_t)((int64_t)mod_out * ((int64_t)1 << 18));
        car_out = op_generate(c, ch->op[1], mp);
    } else {
        car_out = op_generate(c, ch->op[1], 0u);
        car_out += mod_out;
    }
    advance_op_phase(c, ch->op[0]);
    advance_op_phase(c, ch->op[1]);
    return car_out;
}

static int32_t process_rhythm_channel(ym3812_t *c, unsigned ch_index) {
    ym_channel_t *ch = &c->ch[ch_index];
    if (ch_index == 6u) return process_normal_channel(c, ch_index);

    if (ch_index == 7u) {
        int32_t hh = op_generate(c, ch->op[0], 0u);
        int32_t sd = op_generate(c, ch->op[1], 0u);
        advance_op_phase(c, ch->op[0]);
        advance_op_phase(c, ch->op[1]);
        return hh + sd;
    }
    {
        int32_t tom = op_generate(c, ch->op[0], 0u);
        int32_t tc  = op_generate(c, ch->op[1], 0u);
        advance_op_phase(c, ch->op[0]);
        advance_op_phase(c, ch->op[1]);
        return tom + tc;
    }
}

static void advance_noise(ym3812_t *c) {
    uint32_t n = c->noise;
    uint32_t bit = ((n >> 14) ^ n) & 1u;
    c->noise = (n >> 1) | (bit << 22);
}

/* ------------------------------------------------------------------ */
/* Timers                                                             */
/* ------------------------------------------------------------------ */

#define TIMER1_INC 16477u
#define TIMER2_INC 4119u

static void timer1_tick(ym3812_t *c) {
    unsigned period = 256u - c->timer1_preset;
    c->timer1_pos++;
    if (c->timer1_pos >= period) {
        c->timer1_pos = 0u;
        if ((c->regs[0x04] & 0x40u) == 0u) {
            c->t1_flag = 1u;
            if (c->csm) c->csm_trigger = 1u;
            c->irq = 1u;
        }
    }
}

static void timer2_tick(ym3812_t *c) {
    unsigned period = 256u - c->timer2_preset;
    c->timer2_pos++;
    if (c->timer2_pos >= period) {
        c->timer2_pos = 0u;
        if ((c->regs[0x04] & 0x20u) == 0u) {
            c->t2_flag = 1u;
            c->irq = 1u;
        }
    }
}

static void update_timers(ym3812_t *c) {
    if (c->timer1_running) {
        c->timer1_frac += TIMER1_INC;
        while (c->timer1_frac >= 65536u) {
            c->timer1_frac -= 65536u;
            timer1_tick(c);
        }
    }
    if (c->timer2_running) {
        c->timer2_frac += TIMER2_INC;
        while (c->timer2_frac >= 65536u) {
            c->timer2_frac -= 65536u;
            timer2_tick(c);
        }
    }
}

/* ------------------------------------------------------------------ */
/* Один нативный сэмпл                                                */
/* ------------------------------------------------------------------ */

static void csm_set_key_all(ym3812_t *c, int on) {
    unsigned i;
    for (i = 0; i < YM_OPS; i++) op_set_csm_key(&c->op[i], on);
}

static int16_t native_sample(ym3812_t *c) {
    unsigned i;
    unsigned shift;
    int32_t sum = 0;

    /* LFO (tremolo/vibrato) */
    if ((c->lfo_counter & 0x3Fu) == 0x3Fu)
        c->trem_pos = (uint8_t)((c->trem_pos + 1u) % 210u);
    if ((c->lfo_counter & 0x3FFu) == 0x3FFu)
        c->vib_pos = (uint8_t)((c->vib_pos + 1u) & 7u);
    c->lfo_counter++;

    shift = (c->am_depth != 0u) ? 2u : 4u;
    if (c->trem_pos < 105u)
        c->trem_att = (uint16_t)(c->trem_pos >> shift);
    else
        c->trem_att = (uint16_t)((210u - c->trem_pos) >> shift);

    if (c->rhythm) rhythm_update_bits(c);

    for (i = 0; i < YM_OPS; i++) op_update_envelope(c, i);

    for (i = 0; i < YM_CHANNELS; i++) {
        int32_t ch_out;
        if (c->rhythm && i >= 6u)
            ch_out = process_rhythm_channel(c, i);
        else
            ch_out = process_normal_channel(c, i);

        /* Пропускаем заглушённые каналы (грубая аппроксимация eg_mute
         * для каналов в FM-режиме: если carrier заглушён — канал молчит) */
        {
            unsigned car = c->ch[i].op[1];
            if (!c->op[car].eg_mute) sum += ch_out;
        }
    }

    advance_noise(c);

    /* CSM — один сэмпл key-on */
    if (c->csm_trigger) {
        c->csm_trigger = 0u;
        csm_set_key_all(c, 1);
    } else if (c->op[0].csm_key) {
        /* release на следующем сэмпле */
        csm_set_key_all(c, 0);
    }

    update_timers(c);

    /* EG timer (Nuked dithering) — обновляем в конце сэмпла */
    if (c->eg_state) {
        shift = 0;
        while (shift < 13 && ((c->eg_timer >> shift) & 1) == 0) shift++;
        if (shift > 12) c->eg_add = 0;
        else c->eg_add = (uint8_t)(shift + 1);
        c->eg_timer_lo = (uint8_t)(c->eg_timer & 0x3u);
        if (c->eg_timer == 0x3ffff) {
            c->eg_timer = 0;
            c->eg_timerrem = 1;
        } else {
            c->eg_timer++;
            c->eg_timer += c->eg_timerrem;
            c->eg_timerrem = 0;
        }
    }
    c->eg_state ^= 1;

    /*
     * Операторы внутри движка масштабированы в 8 раз (см. op_generate),
     * чтобы фазовая модуляция считалась в целых числах.  В Nuked в ЦАП
     * попадает сумма девяти каналов с амплитудой оператора около 4084,
     * а не 32672.  Без обратного сдвига сумма легко выходит за int16:
     * громкость упирается в 0 dBFS, а каждый громкий аккорд превращается
     * в жёсткий клиппинг.  Возвращаем масштаб Nuked; сдвиг точный, так как
     * все out кратны 8.
     */
    sum >>= 3;
    /* OutputCrush — как в Nuked, реальный 16-битный ЦАП может клиппить */
    return output_crush(sum);
}

/* ------------------------------------------------------------------ */
/* Public API                                                         */
/* ------------------------------------------------------------------ */

void ym3812_reset(ym3812_t *c) {
    unsigned i;
    if (!c) return;

    memset(c->ch, 0, sizeof(c->ch));
    memset(c->op, 0, sizeof(c->op));
    memset(c->regs, 0, sizeof(c->regs));

    c->wse = c->csm = c->note_sel = c->rhythm = 0u;
    c->am_depth = c->vib_depth = 0u;
    c->irq = c->t1_flag = c->t2_flag = 0u;
    c->timer1_preset = c->timer2_preset = 0u;
    c->timer1_running = c->timer2_running = 0u;
    c->timer1_pos = c->timer2_pos = 0u;
    c->timer1_frac = c->timer2_frac = 0u;
    c->lfo_counter = 0u;
    c->trem_pos = c->vib_pos = 0u;
    c->trem_att = 0u;
    c->noise = 1u;
    c->rm_hh_bit2 = c->rm_hh_bit3 = c->rm_hh_bit7 = c->rm_hh_bit8 = 0u;
    c->rm_tc_bit3 = c->rm_tc_bit5 = 0u;
    c->csm_trigger = 0u;

    c->eg_timer = 0u;
    c->eg_timerrem = 0u;
    c->eg_state = 0u;
    c->eg_add = 0u;
    c->eg_timer_lo = 0u;

    c->rs_primed = 0u;
    c->rs_prev = c->rs_cur = 0;
    c->rs_accum = 0u;

    for (i = 0; i < YM_CHANNELS; i++) {
        c->ch[i].op[0] = channel_op[i][0];
        c->ch[i].op[1] = channel_op[i][1];
    }
    for (i = 0; i < YM_OPS; i++) {
        c->op[i].att = 0x1ffu;
        c->op[i].state = EG_RELEASE;
        c->op[i].key = 0u;
        c->op[i].eg_mute = 1u;
        c->op[i].pg_reset = 0u;
        c->op[i].phase = 0u;
        c->op[i].out = c->op[i].prev_out = 0;
    }
    for (i = 0; i < YM_CHANNELS; i++)
        update_channel_frequency(c, &c->ch[i]);
}

ym3812_t *ym3812_create(uint32_t sample_rate) {
    ym3812_t *c = (ym3812_t *)calloc(1u, sizeof(*c));
    if (!c) return NULL;
    c->sample_rate = normalize_rate(sample_rate);
    ym3812_reset(c);
    return c;
}

void ym3812_destroy(ym3812_t *chip) { free(chip); }

void ym3812_set_sample_rate(ym3812_t *chip, uint32_t sample_rate) {
    if (!chip) return;
    uint32_t rate = normalize_rate(sample_rate);
    if (rate != chip->sample_rate) {
        chip->sample_rate = rate;
        chip->rs_primed = 0u;
        chip->rs_prev = chip->rs_cur = 0;
        chip->rs_accum = 0u;
    }
}

uint32_t ym3812_get_sample_rate(const ym3812_t *chip) {
    return chip ? chip->sample_rate : 0u;
}

static void rhythm_key(ym3812_t *c, unsigned op_index, int on) {
    op_set_rhythm_key(&c->op[op_index], on);
}

void ym3812_write(ym3812_t *c, uint8_t reg, uint8_t value) {
    uint8_t old;
    if (!c) return;
    old = c->regs[reg];
    c->regs[reg] = value;

    switch (reg) {
    case 0x01: c->wse = (value >> 5) & 1u; break;
    case 0x02: c->timer1_preset = value; c->timer1_pos = 0u; c->timer1_frac = 0u; break;
    case 0x03: c->timer2_preset = value; c->timer2_pos = 0u; c->timer2_frac = 0u; break;
    case 0x04: {
        uint8_t new_t1 = value & 1u, new_t2 = (value >> 1) & 1u;
        if (value & 0x80u) { c->irq = c->t1_flag = c->t2_flag = 0u; }
        if (new_t1 && !c->timer1_running) { c->timer1_pos = c->timer1_frac = 0u; }
        if (new_t2 && !c->timer2_running) { c->timer2_pos = c->timer2_frac = 0u; }
        c->timer1_running = new_t1;
        c->timer2_running = new_t2;
        break;
    }
    case 0x08: {
        unsigned i;
        c->csm = (value >> 7) & 1u;
        c->note_sel = (value >> 6) & 1u;
        for (i = 0; i < YM_CHANNELS; i++) update_channel_frequency(c, &c->ch[i]);
        break;
    }
    case 0xBD: {
        int was = (old >> 5) & 1, is_r = (value >> 5) & 1;
        uint8_t changed;
        unsigned i;
        c->am_depth = (value >> 7) & 1u;
        c->vib_depth = (value >> 6) & 1u;
        if (is_r && !was) for (i = 6u; i < YM_CHANNELS; i++) channel_key_off(c, i);
        if (!is_r && was) for (i = 12u; i < YM_OPS; i++) op_set_rhythm_key(&c->op[i], 0);
        c->rhythm = (uint8_t)(is_r ? 1u : 0u);
        if (is_r) {
            changed = (uint8_t)(value ^ (was ? old : 0u));
            if (changed & 0x01u) rhythm_key(c, 13u, (value & 0x01u) != 0u);
            if (changed & 0x02u) rhythm_key(c, 17u, (value & 0x02u) != 0u);
            if (changed & 0x04u) rhythm_key(c, 14u, (value & 0x04u) != 0u);
            if (changed & 0x08u) rhythm_key(c, 16u, (value & 0x08u) != 0u);
            if (changed & 0x10u) {
                rhythm_key(c, 12u, (value & 0x10u) != 0u);
                rhythm_key(c, 15u, (value & 0x10u) != 0u);
            }
        }
        break;
    }
    default:
        if (reg >= 0x20u && reg <= 0x35u) {
            int8_t s = slot_by_offset[reg - 0x20u];
            if (s >= 0) {
                ym_op_t *op = &c->op[s];
                op->am = (value >> 7) & 1u;
                op->vib = (value >> 6) & 1u;
                op->egt = (value >> 5) & 1u;
                op->ksr = (value >> 4) & 1u;
                op->mult = value & 0x0Fu;
            }
        } else if (reg >= 0x40u && reg <= 0x55u) {
            int8_t s = slot_by_offset[reg - 0x40u];
            if (s >= 0) {
                ym_op_t *op = &c->op[s];
                op->ksl = (value >> 6) & 3u;
                op->tl = value & 0x3Fu;
                update_op_ksl(c, op, &c->ch[op_channel[s]]);
            }
        } else if (reg >= 0x60u && reg <= 0x75u) {
            int8_t s = slot_by_offset[reg - 0x60u];
            if (s >= 0) {
                c->op[s].ar = (value >> 4) & 0x0Fu;
                c->op[s].dr = value & 0x0Fu;
            }
        } else if (reg >= 0x80u && reg <= 0x95u) {
            int8_t s = slot_by_offset[reg - 0x80u];
            if (s >= 0) {
                uint8_t sl = (value >> 4) & 0x0Fu;
                if (sl == 0x0Fu) sl = 0x1Fu;   /* Nuked: SL=15 → 31 */
                c->op[s].sl = sl;
                c->op[s].rr = value & 0x0Fu;
            }
        } else if (reg >= 0xA0u && reg <= 0xA8u) {
            unsigned chi = (unsigned)(reg - 0xA0u);
            ym_channel_t *ch = &c->ch[chi];
            ch->fnum = (uint16_t)((ch->fnum & 0x0300u) | value);
            update_channel_frequency(c, ch);
        } else if (reg >= 0xB0u && reg <= 0xB8u) {
            unsigned chi = (unsigned)(reg - 0xB0u);
            ym_channel_t *ch = &c->ch[chi];
            int new_key = (value >> 5) & 1;
            ch->fnum = (uint16_t)((ch->fnum & 0x00FFu)
                | ((uint16_t)(value & 0x03u) << 8));
            ch->block = (value >> 2) & 7u;
            update_channel_frequency(c, ch);
            if (!c->rhythm || chi < 6u) {
                if (new_key && !ch->key) channel_key_on(c, chi);
                else if (!new_key && ch->key) channel_key_off(c, chi);
                ch->key = (uint8_t)(new_key ? 1u : 0u);
            } else {
                ch->key = 0u;
            }
        } else if (reg >= 0xC0u && reg <= 0xC8u) {
            unsigned chi = (unsigned)(reg - 0xC0u);
            c->ch[chi].fb = (value >> 1) & 7u;
            c->ch[chi].con = value & 1u;
        } else if (reg >= 0xE0u && reg <= 0xF5u) {
            int8_t s = slot_by_offset[reg - 0xE0u];
            if (c->wse && s >= 0) c->op[s].wf = value & 3u;
        }
        break;
    }
}

uint8_t ym3812_read(ym3812_t *c) {
    if (!c) return 0x06u;
    /* Nuked: 0x06 в младших битах — реальное поведение YM3812 */
    return (uint8_t)(0x06u
        | (c->t1_flag ? 0xC0u : 0x00u)
        | (c->t2_flag ? 0xA0u : 0x00u));
}

void ym3812_generate(ym3812_t *c, int16_t *buffer, size_t frames) {
    size_t i;
    if (!c || !buffer || frames == 0u) return;

    if (c->sample_rate == YM3812_NATIVE_RATE) {
        for (i = 0; i < frames; i++) buffer[i] = native_sample(c);
        return;
    }
    if (!c->rs_primed) {
        int16_t first = native_sample(c);
        c->rs_prev = c->rs_cur = first;
        c->rs_primed = 1u;
    }
    for (i = 0; i < frames; i++) {
        int32_t delta;
        int64_t num;
        c->rs_accum += YM3812_NATIVE_RATE;
        while (c->rs_accum >= c->sample_rate) {
            c->rs_accum -= c->sample_rate;
            c->rs_prev = c->rs_cur;
            c->rs_cur = native_sample(c);
        }
        delta = (int32_t)c->rs_cur - (int32_t)c->rs_prev;
        num = (int64_t)delta * (int64_t)c->rs_accum;
        buffer[i] = (int16_t)((int32_t)c->rs_prev
            + (int32_t)(num / (int64_t)c->sample_rate));
    }
}

void ym3812_generate_float(ym3812_t *c, float *buffer, size_t frames) {
    int16_t tmp[256];
    if (!c || !buffer || frames == 0u) return;
    while (frames > 0u) {
        size_t n = (frames > 256u) ? 256u : frames;
        size_t i;
        ym3812_generate(c, tmp, n);
        for (i = 0; i < n; i++) buffer[i] = (float)tmp[i] * (1.0f / 32768.0f);
        buffer += n;
        frames -= n;
    }
}