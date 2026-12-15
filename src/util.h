/*
 * util.h - small platform helpers shared by the player and the GUI.
 */
#ifndef VGMP_UTIL_H
#define VGMP_UTIL_H

#include <stddef.h>
#include <stdio.h>
#include <wchar.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Open a file using a UTF-8 path.  On Windows this goes through _wfopen()
 * so that Cyrillic and CJK file names work regardless of the ANSI code page. */
FILE *util_fopen_utf8(const char *path, const char *mode);

/* Convert between UTF-8 and UTF-16.  Both return heap memory or NULL. */
wchar_t *util_utf8_to_wide(const char *text);
char *util_wide_to_utf8(const wchar_t *text);

/* Trim leading/trailing ASCII whitespace in place. */
void util_trim(char *text);

/* Copy UTF-8 text into a fixed buffer, always NUL-terminating. */
void util_copy(char *dst, size_t cap, const char *src);

#ifdef __cplusplus
}
#endif

#endif /* VGMP_UTIL_H */
