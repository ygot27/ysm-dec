/*
 * ysm_compat.h -- Linux/POSIX compatibility shim for the YSM decoder.
 *
 * On Windows the code uses wchar_t paths and Win32 APIs throughout.
 * On Linux we keep the same wchar_t signatures but store UTF-8 bytes
 * inside wchar_t arrays (one byte per element).  This avoids rewriting
 * thousands of lines while producing identical algorithmic output.
 *
 * Include this header AFTER the standard headers and BEFORE ysm_common.h.
 */
#ifndef YSM_COMPAT_H
#define YSM_COMPAT_H

#ifndef _WIN32

#include <sys/stat.h>
#include <unistd.h>
#include <locale.h>
#include <stddef.h>

/* Windows type aliases */
typedef unsigned long DWORD;
typedef unsigned int UINT;

/* _stricmp → strcasecmp */
#include <strings.h>
#define _stricmp strcasecmp

/* ---------- wide-char ↔ UTF-8 helpers (store UTF-8 in wchar_t[]) ---------- */

/* Convert a C string to a wchar_t array (one byte per wchar_t element). */
static wchar_t *_compat_str_to_wide(const char *s) {
    size_t len, i;
    wchar_t *out;
    if (!s) return NULL;
    len = strlen(s);
    out = (wchar_t *)malloc((len + 1) * sizeof(wchar_t));
    if (!out) { fprintf(stderr, "out of memory\n"); exit(1); }
    for (i = 0; i <= len; ++i) out[i] = (wchar_t)(unsigned char)s[i];
    return out;
}

/* Convert a wchar_t array (UTF-8-in-wchar_t) back to a C string. */
static char *_compat_wide_to_str(const wchar_t *w) {
    size_t len, i;
    char *out;
    if (!w) return NULL;
    len = wcslen(w);
    out = (char *)malloc(len + 1);
    if (!out) { fprintf(stderr, "out of memory\n"); exit(1); }
    for (i = 0; i <= len; ++i) out[i] = (char)(unsigned char)w[i];
    return out;
}

/* ---------- _wfopen → fopen ------------------------------------------------ */
static FILE *_wfopen(const wchar_t *path, const wchar_t *mode) {
    char *p = _compat_wide_to_str(path);
    char *m = _compat_wide_to_str(mode);
    FILE *fp = fopen(p, m);
    free(p); free(m);
    return fp;
}

/* ---------- _wmkdir → mkdir ------------------------------------------------ */
static int _wmkdir(const wchar_t *path) {
    char *p = _compat_wide_to_str(path);
    int r = mkdir(p, 0755);
    free(p);
    return r;
}

/* ---------- _vscwprintf / _vsnwprintf → vswprintf -------------------------- */
static int _vscwprintf(const wchar_t *fmt, va_list ap) {
    /* vswprintf with NULL/0 doesn't work portably; use a large buffer. */
    wchar_t buf[8192];
    return vswprintf(buf, sizeof(buf) / sizeof(buf[0]), fmt, ap);
}

#define _vsnwprintf vswprintf

/* ---------- GetFileAttributesW → stat -------------------------------------- */
#define INVALID_FILE_ATTRIBUTES ((unsigned long)-1)
#define FILE_ATTRIBUTE_DIRECTORY 0x10

static unsigned long GetFileAttributesW(const wchar_t *path) {
    struct stat st;
    char *p = _compat_wide_to_str(path);
    int r = stat(p, &st);
    free(p);
    if (r != 0) return INVALID_FILE_ATTRIBUTES;
    if (S_ISDIR(st.st_mode)) return FILE_ATTRIBUTE_DIRECTORY;
    return 0; /* regular file */
}

/* ---------- MultiByteToWideChar / WideCharToMultiByte ---------------------- */
#define CP_UTF8 65001
#define CP_ACP  0

static int MultiByteToWideChar(unsigned int cp, unsigned long flags,
                               const char *src, int srclen,
                               wchar_t *dst, int dstlen) {
    (void)cp; (void)flags;
    size_t len = (srclen == -1) ? strlen(src) + 1 : (size_t)srclen;
    if (!dst || dstlen == 0) return (int)len;
    size_t copy = (size_t)dstlen < len ? (size_t)dstlen : len;
    for (size_t i = 0; i < copy; ++i) dst[i] = (wchar_t)(unsigned char)src[i];
    return (int)copy;
}

static int WideCharToMultiByte(unsigned int cp, unsigned long flags,
                               const wchar_t *src, int srclen,
                               char *dst, int dstlen,
                               const char *defchar, int *used) {
    (void)cp; (void)flags; (void)defchar; (void)used;
    size_t len = (srclen == -1) ? wcslen(src) + 1 : (size_t)srclen;
    if (!dst || dstlen == 0) return (int)len;
    size_t copy = (size_t)dstlen < len ? (size_t)dstlen : len;
    for (size_t i = 0; i < copy; ++i) dst[i] = (char)(unsigned char)src[i];
    return (int)copy;
}

/* ---------- COM stubs (WIC not available on Linux) ------------------------- */
typedef long HRESULT;
typedef void *HGLOBAL;
#define SUCCEEDED(hr) ((hr) >= 0)
#define FAILED(hr)    ((hr) < 0)
#define S_OK 0
#define RPC_E_CHANGED_MODE ((HRESULT)0x80010106L)
#define COINIT_MULTITHREADED 0
#define COINIT_APARTMENTTHREADED 0x2
#define GMEM_MOVEABLE 0x0002
#define CLSCTX_INPROC_SERVER 0x1

static HRESULT CoInitializeEx(void *r, unsigned long f) { (void)r; (void)f; return S_OK; }
static void CoUninitialize(void) {}
static HGLOBAL GlobalAlloc(unsigned int f, size_t s) { (void)f; return malloc(s ? s : 1); }
static void *GlobalLock(HGLOBAL h) { return h; }
static int GlobalUnlock(HGLOBAL h) { (void)h; return 1; }
static void GlobalFree(HGLOBAL h) { free(h); }
static HRESULT CreateStreamOnHGlobal(HGLOBAL h, int d, void **s) { (void)h; (void)d; (void)s; return -1; }

/* ---------- GUID stubs ----------------------------------------------------- */

/* ---------- wmain → main wrapper ------------------------------------------- */
/* On Linux, define wmain as a wrapper that converts char** argv to wchar_t**. */
#define wmain _compat_wmain
static int _compat_wmain(int argc, wchar_t **argv);

int main(int argc, char **argv) {
    int i, ret;
    wchar_t **wargv = (wchar_t **)malloc((size_t)(argc + 1) * sizeof(wchar_t *));
    if (!wargv) { fprintf(stderr, "out of memory\n"); exit(1); }
    for (i = 0; i < argc; ++i) wargv[i] = _compat_str_to_wide(argv[i]);
    wargv[argc] = NULL;
    setlocale(LC_ALL, "");
    ret = _compat_wmain(argc, wargv);
    for (i = 0; i < argc; ++i) free(wargv[i]);
    free(wargv);
    return ret;
}

#endif /* !_WIN32 */
#endif /* YSM_COMPAT_H */
