/*
 * ysm_common.h -- shared utilities for ysm-dec executables.
 *
 * This is a header-only library.  All functions are static, so each
 * translation unit that #includes this header gets its own copy
 * without causing linker collisions.
 *
 * Required system headers (include before this header):
 *   <stdarg.h> <stdbool.h> <stdint.h> <stdio.h>
 *   <stdlib.h>  <string.h>  <wchar.h>
 *   On Windows: <direct.h> <windows.h>
 */
#ifndef YSM_COMMON_H
#define YSM_COMMON_H

#ifndef _WIN32
#include "ysm_compat.h"
#endif

/* ------------------------------------------------------------------ */
/*  Fatal error                                                        */
/* ------------------------------------------------------------------ */

static void die(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
    exit(1);
}

/* ------------------------------------------------------------------ */
/*  Checked allocators                                                 */
/* ------------------------------------------------------------------ */

static void *xmalloc(size_t size) {
    void *ptr = malloc(size ? size : 1);
    if (!ptr) die("out of memory");
    return ptr;
}

static void *xcalloc(size_t count, size_t size) {
    void *ptr = calloc(count ? count : 1, size ? size : 1);
    if (!ptr) die("out of memory");
    return ptr;
}

static void *xrealloc(void *ptr, size_t size) {
    void *next = realloc(ptr, size ? size : 1);
    if (!next) die("out of memory");
    return next;
}

static char *dup_str(const char *src) {
    size_t len;
    char *dst;
    if (!src) return NULL;
    len = strlen(src);
    dst = (char *)xmalloc(len + 1);
    memcpy(dst, src, len + 1);
    return dst;
}

static wchar_t *dup_wstr(const wchar_t *src) {
    size_t len;
    wchar_t *dst;
    if (!src) return NULL;
    len = wcslen(src);
    dst = (wchar_t *)xmalloc((len + 1) * sizeof(wchar_t));
    memcpy(dst, src, (len + 1) * sizeof(wchar_t));
    return dst;
}

/* ------------------------------------------------------------------ */
/*  Wide-char console / file output                                    */
/* ------------------------------------------------------------------ */

#ifdef _WIN32
static void write_wide_text_stream(FILE *stream, const wchar_t *text) {
    HANDLE handle;
    DWORD mode;

    if (!text) {
        return;
    }

    handle = stream == stderr ? GetStdHandle(STD_ERROR_HANDLE) : GetStdHandle(STD_OUTPUT_HANDLE);
    if (handle && handle != INVALID_HANDLE_VALUE && GetConsoleMode(handle, &mode)) {
        DWORD written = 0;
        WriteConsoleW(handle, text, (DWORD)wcslen(text), &written, NULL);
        return;
    }

    {
        int need = WideCharToMultiByte(CP_UTF8, 0, text, -1, NULL, 0, NULL, NULL);
        if (need > 0) {
            char *utf8 = (char *)malloc((size_t)need);
            if (utf8) {
                WideCharToMultiByte(CP_UTF8, 0, text, -1, utf8, need, NULL, NULL);
                if (handle && handle != INVALID_HANDLE_VALUE) {
                    size_t total = (size_t)(need - 1);
                    size_t offset = 0;
                    while (offset < total) {
                        DWORD chunk = 0;
                        DWORD want = (DWORD)(total - offset);
                        if (!WriteFile(handle, utf8 + offset, want, &chunk, NULL) || chunk == 0) {
                            break;
                        }
                        offset += chunk;
                    }
                } else {
                    fwrite(utf8, 1, (size_t)(need - 1), stream);
                    fflush(stream);
                }
                free(utf8);
                return;
            }
        }
    }

    fputws(text, stream);
    fflush(stream);
}
#else
static void write_wide_text_stream(FILE *stream, const wchar_t *text) {
    if (!text) {
        return;
    }
    fputws(text, stream);
    fflush(stream);
}
#endif

static void write_wide_streamf(FILE *stream, const wchar_t *fmt, ...) {
    va_list ap;
    va_list ap_copy;
    int needed;
    wchar_t *buffer;

    va_start(ap, fmt);
    va_copy(ap_copy, ap);
    needed = _vscwprintf(fmt, ap_copy);
    va_end(ap_copy);
    if (needed < 0) {
        va_end(ap);
        return;
    }

    buffer = (wchar_t *)xcalloc((size_t)needed + 1, sizeof(wchar_t));
    _vsnwprintf(buffer, (size_t)needed + 1, fmt, ap);
    va_end(ap);
    buffer[needed] = L'\0';
    write_wide_text_stream(stream, buffer);
    free(buffer);
}

/* ------------------------------------------------------------------ */
/*  Dynamic byte buffer                                                */
/* ------------------------------------------------------------------ */

typedef struct {
    uint8_t *data;
    size_t size;
    size_t cap;
} Buffer;

static void buffer_reserve(Buffer *buf, size_t want) {
    if (buf->cap >= want) return;
    if (buf->cap == 0) buf->cap = 4096;
    while (buf->cap < want) buf->cap *= 2;
    buf->data = (uint8_t *)xrealloc(buf->data, buf->cap);
}

static void buffer_append(Buffer *buf, const void *data, size_t len) {
    if (!len) return;
    buffer_reserve(buf, buf->size + len);
    memcpy(buf->data + buf->size, data, len);
    buf->size += len;
}

static void buffer_append_u8(Buffer *buf, uint8_t value) {
    buffer_append(buf, &value, 1);
}

static void buffer_free(Buffer *buf) {
    free(buf->data);
    buf->data = NULL;
    buf->size = 0;
    buf->cap = 0;
}

/* ------------------------------------------------------------------ */
/*  Path utilities                                                     */
/* ------------------------------------------------------------------ */

static wchar_t *path_join(const wchar_t *left, const wchar_t *right) {
    size_t a = wcslen(left);
    size_t b = wcslen(right);
#ifdef _WIN32
    wchar_t sep = L'\\';
#else
    wchar_t sep = L'/';
#endif
    bool need_sep = a > 0 && left[a - 1] != L'\\' && left[a - 1] != L'/';
    wchar_t *out = (wchar_t *)xcalloc(a + b + (need_sep ? 2 : 1), sizeof(wchar_t));
    memcpy(out, left, a * sizeof(wchar_t));
    if (need_sep) out[a++] = sep;
    memcpy(out + a, right, (b + 1) * sizeof(wchar_t));
#ifndef _WIN32
    /* Normalize backslashes to forward slashes on Linux */
    {
        size_t i;
        for (i = 0; out[i]; ++i)
            if (out[i] == L'\\') out[i] = L'/';
    }
#endif
    return out;
}

static void ensure_dir(const wchar_t *path) {
    size_t len = wcslen(path);
    wchar_t *tmp = (wchar_t *)xmalloc((len + 1) * sizeof(wchar_t));
    size_t i;
    memcpy(tmp, path, (len + 1) * sizeof(wchar_t));
    for (i = 0; tmp[i] != 0; ++i) {
        if (tmp[i] == L'/' || tmp[i] == L'\\') {
            wchar_t old = tmp[i];
            if (i > 0 && tmp[i - 1] != L':') {
                tmp[i] = 0;
                _wmkdir(tmp);
                tmp[i] = old;
            }
        }
    }
    _wmkdir(tmp);
    free(tmp);
}

/* ------------------------------------------------------------------ */
/*  File I/O                                                           */
/* ------------------------------------------------------------------ */

static Buffer read_all_file(const wchar_t *path) {
    FILE *fp = _wfopen(path, L"rb");
    long len;
    Buffer out;
    memset(&out, 0, sizeof(out));
    if (!fp) {
        write_wide_streamf(stderr, L"failed to open: %ls\n", path);
        exit(1);
    }
    if (fseek(fp, 0, SEEK_END) != 0) die("fseek failed");
    len = ftell(fp);
    if (len < 0) die("ftell failed");
    if (fseek(fp, 0, SEEK_SET) != 0) die("fseek failed");
    out.size = (size_t)len;
    out.data = (uint8_t *)xmalloc(out.size ? out.size : 1);
    if (out.size && fread(out.data, 1, out.size, fp) != out.size) die("failed to read file");
    fclose(fp);
    return out;
}

static void write_all_file(const wchar_t *path, const void *data, size_t size) {
    FILE *fp = _wfopen(path, L"wb");
    if (!fp) {
        write_wide_streamf(stderr, L"failed to open output: %ls\n", path);
        exit(1);
    }
    if (size && fwrite(data, 1, size, fp) != size) {
        fclose(fp);
        die("failed to write file");
    }
    fclose(fp);
}

#endif /* YSM_COMMON_H */
