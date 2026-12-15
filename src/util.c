/*
 * util.c - UTF-8 file/path helpers.
 */
#include "util.h"

#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

FILE *util_fopen_utf8(const char *path, const char *mode)
{
    if (path == NULL || mode == NULL) {
        return NULL;
    }

#ifdef _WIN32
    {
        wchar_t *wpath = util_utf8_to_wide(path);
        wchar_t wmode[16];
        FILE *fp;
        size_t i;

        if (wpath == NULL) {
            return NULL;
        }
        for (i = 0; i < sizeof(wmode) / sizeof(wmode[0]) - 1u
                    && mode[i] != '\0'; i++) {
            wmode[i] = (wchar_t)(unsigned char)mode[i];
        }
        wmode[i] = L'\0';

        fp = _wfopen(wpath, wmode);
        free(wpath);
        return fp;
    }
#else
    return fopen(path, mode);
#endif
}

wchar_t *util_utf8_to_wide(const char *text)
{
    if (text == NULL) {
        return NULL;
    }

#ifdef _WIN32
    {
        int len = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
                                      text, -1, NULL, 0);
        wchar_t *out;

        if (len <= 0) {
            /* Be forgiving with paths coming from legacy sources. */
            len = MultiByteToWideChar(CP_ACP, 0, text, -1, NULL, 0);
            if (len <= 0) {
                return NULL;
            }
            out = (wchar_t *)malloc((size_t)len * sizeof(wchar_t));
            if (out == NULL) {
                return NULL;
            }
            if (MultiByteToWideChar(CP_ACP, 0, text, -1, out, len) <= 0) {
                free(out);
                return NULL;
            }
            return out;
        }

        out = (wchar_t *)malloc((size_t)len * sizeof(wchar_t));
        if (out == NULL) {
            return NULL;
        }
        if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
                                text, -1, out, len) <= 0) {
            free(out);
            return NULL;
        }
        return out;
    }
#else
    {
        size_t len = mbstowcs(NULL, text, 0);
        wchar_t *out;

        if (len == (size_t)-1) {
            return NULL;
        }
        out = (wchar_t *)malloc((len + 1u) * sizeof(wchar_t));
        if (out == NULL) {
            return NULL;
        }
        if (mbstowcs(out, text, len + 1u) == (size_t)-1) {
            free(out);
            return NULL;
        }
        return out;
    }
#endif
}

char *util_wide_to_utf8(const wchar_t *text)
{
    if (text == NULL) {
        return NULL;
    }

#ifdef _WIN32
    {
        int len = WideCharToMultiByte(CP_UTF8, 0, text, -1,
                                      NULL, 0, NULL, NULL);
        char *out;

        if (len <= 0) {
            return NULL;
        }
        out = (char *)malloc((size_t)len);
        if (out == NULL) {
            return NULL;
        }
        if (WideCharToMultiByte(CP_UTF8, 0, text, -1,
                                out, len, NULL, NULL) <= 0) {
            free(out);
            return NULL;
        }
        return out;
    }
#else
    {
        size_t len = wcstombs(NULL, text, 0);
        char *out;

        if (len == (size_t)-1) {
            return NULL;
        }
        out = (char *)malloc(len + 1u);
        if (out == NULL) {
            return NULL;
        }
        if (wcstombs(out, text, len + 1u) == (size_t)-1) {
            free(out);
            return NULL;
        }
        return out;
    }
#endif
}

void util_trim(char *text)
{
    size_t len;
    size_t start = 0;
    size_t end;

    if (text == NULL) {
        return;
    }

    len = strlen(text);
    while (start < len) {
        unsigned char c = (unsigned char)text[start];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n'
                || c == '\f' || c == '\v') {
            start++;
        } else {
            break;
        }
    }

    end = len;
    while (end > start) {
        unsigned char c = (unsigned char)text[end - 1u];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n'
                || c == '\f' || c == '\v') {
            end--;
        } else {
            break;
        }
    }

    if (start > 0 && end > start) {
        memmove(text, text + start, end - start);
    }
    text[end - start] = '\0';
}

void util_copy(char *dst, size_t cap, const char *src)
{
    if (dst == NULL || cap == 0u) {
        return;
    }
    if (src == NULL) {
        dst[0] = '\0';
        return;
    }
    strncpy(dst, src, cap - 1u);
    dst[cap - 1u] = '\0';
}
