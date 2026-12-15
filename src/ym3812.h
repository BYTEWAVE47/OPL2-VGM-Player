/*
 * ym3812.h - Yamaha YM3812 (OPL2) emulator
 *
 * C99, no external dependencies other than the standard library.
 *
 * The emulator renders the YM3812's native 49716 Hz mono output and
 * resamples it (linearly) to the requested host sample rate.
 *
 * Quick start:
 *
 *     ym3812_t *chip = ym3812_create(44100);
 *     if (!chip) { ... }
 *
 *     ym3812_write(chip, 0x20, 0x01); // operator 0: MULT=1
 *     ym3812_write(chip, 0x40, 0x10); // operator 0: TL=16
 *     ...
 *     ym3812_write(chip, 0xA0, 0x98); // channel 0: F-Number low
 *     ym3812_write(chip, 0xB0, 0x31); // channel 0: KEY-ON, block 4
 *
 *     int16_t frame[512];
 *     ym3812_generate(chip, frame, 512);
 *
 *     ym3812_destroy(chip);
 *
 * Register writes are the normal YM3812/AdLib register interface
 * (address 0x01..0xF5).  The address/data latch of the real bus is
 * intentionally not modelled: call ym3812_write(chip, reg, value).
 */

#ifndef YM3812_H
#define YM3812_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define YM3812_VERSION_MAJOR 1
#define YM3812_VERSION_MINOR 2
#define YM3812_VERSION_PATCH 0
#define YM3812_VERSION_STRING "1.2.0"

/* Master clock and native DAC rate of the real chip. */
#define YM3812_MASTER_CLOCK 3579545u
#define YM3812_NATIVE_RATE  49716u

/* Opaque emulator state. */
typedef struct ym3812 ym3812_t;

/*
 * Create an emulator instance.
 *
 * sample_rate is the host output rate in Hz.  Pass 0 for the native
 * 49716 Hz rate.  Values outside [8000, 192000] are clamped.
 * Returns NULL if memory allocation fails.
 */
ym3812_t *ym3812_create(uint32_t sample_rate);

/* Destroy an instance.  NULL is accepted. */
void ym3812_destroy(ym3812_t *chip);

/*
 * Reset the chip to its power-on state.  The configured host sample
 * rate and the internal lookup tables are preserved.
 */
void ym3812_reset(ym3812_t *chip);

/*
 * Change the host output sample rate without resetting the chip.
 * The resampler is re-primed; the emulated chip state is preserved.
 */
void ym3812_set_sample_rate(ym3812_t *chip, uint32_t sample_rate);

/* Return the current host output sample rate. */
uint32_t ym3812_get_sample_rate(const ym3812_t *chip);

/*
 * Write one byte to a YM3812 register.
 * reg is the register address (0x00..0xFF), value is the data byte.
 * Writes outside the implemented map are ignored by the chip logic
 * but are still stored for debugging/introspection.
 */
void ym3812_write(ym3812_t *chip, uint8_t reg, uint8_t value);

/*
 * Read the status register.
 *
 * bit 7: IRQ (either timer, unless masked)
 * bit 6: timer 1 overflow flag
 * bit 5: timer 2 overflow flag
 * bits 4..0: zero
 *
 * Reading the status register acknowledges and clears the IRQ and
 * both overflow flags, as commonly required by OPL2 drivers.
 */
uint8_t ym3812_read(ym3812_t *chip);

/*
 * Render frames mono signed 16-bit samples.
 * The buffer must hold at least frames elements.
 */
void ym3812_generate(ym3812_t *chip, int16_t *buffer, size_t frames);

/*
 * Render frames mono float samples in the range [-1.0, +1.0].
 * This is a convenience wrapper around ym3812_generate().
 */
void ym3812_generate_float(ym3812_t *chip, float *buffer, size_t frames);

#ifdef __cplusplus
}
#endif

#endif /* YM3812_H */
