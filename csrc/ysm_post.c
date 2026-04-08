#define COBJMACROS
#define _CRT_SECURE_NO_WARNINGS
#include <ctype.h>
#include <errno.h>
#include <inttypes.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <stdarg.h>
#ifdef _WIN32
#include <direct.h>
#include <windows.h>
#include <objbase.h>
#include <objidl.h>
#include <wincodec.h>
#endif

typedef struct {
    uint8_t *data;
    size_t size;
    size_t cap;
} Buffer;

typedef struct {
    float normal[3];
    float verts[4][5];
} Face;

typedef struct {
    Face *faces;
    size_t face_count;
} Cube;

typedef struct {
    size_t offset;
    size_t end;
    char *name;
    char *alias;
    uint8_t flag;
    float transform[7];
    Cube *cubes;
    size_t cube_count;
} Node;

typedef struct {
    char *name;
    char *sha256;
    size_t offset;
    size_t size;
    char *rel_path;
    char *mode;
} ResourceRecord;

typedef struct {
    Node *main_nodes;
    size_t main_count;
    Node *arm_nodes;
    size_t arm_count;
    char main_mode[64];
    char arm_mode[64];
    size_t main_hash_offset;
    size_t main_node_scan_start;
    size_t arm_hash_offset;
    size_t arm_node_scan_start;
} ModelResolution;

typedef struct {
    char *key;
    char *value;
} KeyValue;

typedef struct {
    char *name;
    KeyValue *items;
    size_t count;
    size_t cap;
} LangRecord;

typedef struct {
    char *name;
    char *license_name;
    bool free_flag;
    bool has_free_flag;
    char *home;
    char *donate;
    char *tips;
} MetadataInfo;

typedef struct {
    int kind;
    float fvalue;
    char *svalue;
} AnimScalarValue;

typedef struct {
    float time;
    uint8_t lerp_mode;
    AnimScalarValue post[3];
    bool has_pre;
    AnimScalarValue pre[3];
} AnimKeyframe;

typedef struct {
    char *kind;
    AnimKeyframe *keys;
    size_t key_count;
} AnimTrack;

typedef struct {
    char *name;
    AnimTrack *tracks;
    size_t track_count;
} AnimBone;

typedef struct {
    char *name;
    size_t offset;
    size_t end_offset;
    float length;
    uint8_t loop_mode;
    uint32_t zero;
    uint8_t bone_count;
    AnimBone *bones;
    size_t parsed_bone_count;
} AnimationRecord;

static void die(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
    exit(1);
}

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

    buffer = (wchar_t *)calloc((size_t)needed + 1, sizeof(wchar_t));
    if (!buffer) {
        va_end(ap);
        die("out of memory");
    }
    _vsnwprintf(buffer, (size_t)needed + 1, fmt, ap);
    va_end(ap);
    buffer[needed] = L'\0';
    write_wide_text_stream(stream, buffer);
    free(buffer);
}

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

static wchar_t *path_join(const wchar_t *left, const wchar_t *right) {
    size_t a = wcslen(left);
    size_t b = wcslen(right);
    bool need_sep = a > 0 && left[a - 1] != L'\\' && left[a - 1] != L'/';
    wchar_t *out = (wchar_t *)xcalloc(a + b + (need_sep ? 2 : 1), sizeof(wchar_t));
    memcpy(out, left, a * sizeof(wchar_t));
    if (need_sep) out[a++] = L'\\';
    memcpy(out + a, right, (b + 1) * sizeof(wchar_t));
    return out;
}

static wchar_t *utf8_to_wide(const char *text) {
    int need;
    wchar_t *out;
    if (!text) return dup_wstr(L"");
    need = MultiByteToWideChar(CP_UTF8, 0, text, -1, NULL, 0);
    if (need <= 0) {
        need = MultiByteToWideChar(CP_ACP, 0, text, -1, NULL, 0);
        if (need <= 0) return dup_wstr(L"");
        out = (wchar_t *)xmalloc((size_t)need * sizeof(wchar_t));
        MultiByteToWideChar(CP_ACP, 0, text, -1, out, need);
        return out;
    }
    out = (wchar_t *)xmalloc((size_t)need * sizeof(wchar_t));
    MultiByteToWideChar(CP_UTF8, 0, text, -1, out, need);
    return out;
}

static void copy_file_w(const wchar_t *src, const wchar_t *dst) {
    Buffer data = read_all_file(src);
    wchar_t *parent = dup_wstr(dst);
    wchar_t *slash = wcsrchr(parent, L'\\');
    wchar_t *slash2 = wcsrchr(parent, L'/');
    if (slash2 && (!slash || slash2 > slash)) slash = slash2;
    if (slash) {
        *slash = 0;
        ensure_dir(parent);
    }
    write_all_file(dst, data.data, data.size);
    free(parent);
    buffer_free(&data);
}

static float read_f32_le(const uint8_t *p) {
    float out;
    memcpy(&out, p, sizeof(out));
    return out;
}

static void write_be32(Buffer *buf, uint32_t value) {
    uint8_t tmp[4];
    tmp[0] = (uint8_t)((value >> 24) & 0xff);
    tmp[1] = (uint8_t)((value >> 16) & 0xff);
    tmp[2] = (uint8_t)((value >> 8) & 0xff);
    tmp[3] = (uint8_t)(value & 0xff);
    buffer_append(buf, tmp, 4);
}

static uint32_t crc32_bytes(const uint8_t *data, size_t len) {
    static uint32_t table[256];
    static bool init = false;
    uint32_t crc = 0xffffffffu;
    size_t i;
    if (!init) {
        size_t j;
        for (i = 0; i < 256; ++i) {
            uint32_t c = (uint32_t)i;
            for (j = 0; j < 8; ++j) c = (c & 1u) ? (0xedb88320u ^ (c >> 1)) : (c >> 1);
            table[i] = c;
        }
        init = true;
    }
    for (i = 0; i < len; ++i) crc = table[(crc ^ data[i]) & 0xff] ^ (crc >> 8);
    return crc ^ 0xffffffffu;
}

static uint32_t adler32_bytes(const uint8_t *data, size_t len) {
    uint32_t s1 = 1, s2 = 0;
    size_t i;
    for (i = 0; i < len; ++i) {
        s1 = (s1 + data[i]) % 65521u;
        s2 = (s2 + s1) % 65521u;
    }
    return (s2 << 16) | s1;
}

static void append_png_chunk(Buffer *png, const char tag[4], const uint8_t *payload, size_t payload_size) {
    Buffer crc_buf;
    uint32_t crc;
    memset(&crc_buf, 0, sizeof(crc_buf));
    write_be32(png, (uint32_t)payload_size);
    buffer_append(png, tag, 4);
    buffer_append(png, payload, payload_size);
    buffer_append(&crc_buf, tag, 4);
    buffer_append(&crc_buf, payload, payload_size);
    crc = crc32_bytes(crc_buf.data, crc_buf.size);
    write_be32(png, crc);
    buffer_free(&crc_buf);
}

static Buffer make_png_rgba(int width, int height, const uint8_t *rgba) {
    static const uint8_t png_sig[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n'};
    Buffer raw, zlib, png;
    uint8_t ihdr[13];
    size_t y;
    memset(&raw, 0, sizeof(raw));
    memset(&zlib, 0, sizeof(zlib));
    memset(&png, 0, sizeof(png));
    for (y = 0; y < (size_t)height; ++y) {
        buffer_append_u8(&raw, 0);
        buffer_append(&raw, rgba + y * (size_t)width * 4, (size_t)width * 4);
    }
    buffer_append_u8(&zlib, 0x78);
    buffer_append_u8(&zlib, 0x01);
    {
        size_t pos = 0;
        while (pos < raw.size) {
            uint16_t block = (uint16_t)((raw.size - pos) > 65535 ? 65535 : (raw.size - pos));
            uint16_t nblock = (uint16_t)~block;
            bool final = pos + block >= raw.size;
            buffer_append_u8(&zlib, final ? 0x01 : 0x00);
            buffer_append_u8(&zlib, (uint8_t)(block & 0xff));
            buffer_append_u8(&zlib, (uint8_t)((block >> 8) & 0xff));
            buffer_append_u8(&zlib, (uint8_t)(nblock & 0xff));
            buffer_append_u8(&zlib, (uint8_t)((nblock >> 8) & 0xff));
            buffer_append(&zlib, raw.data + pos, block);
            pos += block;
        }
    }
    write_be32(&zlib, adler32_bytes(raw.data, raw.size));
    buffer_append(&png, png_sig, sizeof(png_sig));
    ihdr[0] = (uint8_t)((width >> 24) & 0xff);
    ihdr[1] = (uint8_t)((width >> 16) & 0xff);
    ihdr[2] = (uint8_t)((width >> 8) & 0xff);
    ihdr[3] = (uint8_t)(width & 0xff);
    ihdr[4] = (uint8_t)((height >> 24) & 0xff);
    ihdr[5] = (uint8_t)((height >> 16) & 0xff);
    ihdr[6] = (uint8_t)((height >> 8) & 0xff);
    ihdr[7] = (uint8_t)(height & 0xff);
    ihdr[8] = 8; ihdr[9] = 6; ihdr[10] = 0; ihdr[11] = 0; ihdr[12] = 0;
    append_png_chunk(&png, "IHDR", ihdr, sizeof(ihdr));
    append_png_chunk(&png, "IDAT", zlib.data, zlib.size);
    append_png_chunk(&png, "IEND", NULL, 0);
    buffer_free(&raw);
    buffer_free(&zlib);
    return png;
}

static bool decode_webp_to_png_wic(const uint8_t *payload, size_t payload_size, Buffer *out_png) {
#ifdef _WIN32
    HRESULT hr;
    bool need_uninit = false;
    bool ok = false;
    HGLOBAL mem = NULL;
    IStream *stream = NULL;
    IWICImagingFactory *factory = NULL;
    IWICBitmapDecoder *decoder = NULL;
    IWICBitmapFrameDecode *frame = NULL;
    IWICFormatConverter *converter = NULL;
    uint8_t *rgba = NULL;
    UINT width = 0, height = 0;
    size_t stride, rgba_size;

    memset(out_png, 0, sizeof(*out_png));
    hr = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    if (SUCCEEDED(hr)) need_uninit = true;
    else if (hr != RPC_E_CHANGED_MODE) return false;

    mem = GlobalAlloc(GMEM_MOVEABLE, payload_size ? payload_size : 1);
    if (!mem) goto cleanup;
    {
        void *dst = GlobalLock(mem);
        if (!dst) goto cleanup;
        if (payload_size) memcpy(dst, payload, payload_size);
        GlobalUnlock(mem);
    }
    hr = CreateStreamOnHGlobal(mem, TRUE, &stream);
    if (FAILED(hr)) goto cleanup;
    mem = NULL;

    hr = CoCreateInstance(&CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER, &IID_IWICImagingFactory, (void **)&factory);
    if (FAILED(hr)) goto cleanup;
    hr = IWICImagingFactory_CreateDecoderFromStream(factory, stream, NULL, WICDecodeMetadataCacheOnLoad, &decoder);
    if (FAILED(hr)) goto cleanup;
    hr = IWICBitmapDecoder_GetFrame(decoder, 0, &frame);
    if (FAILED(hr)) goto cleanup;
    hr = IWICImagingFactory_CreateFormatConverter(factory, &converter);
    if (FAILED(hr)) goto cleanup;
    hr = IWICFormatConverter_Initialize(
        converter,
        (IWICBitmapSource *)frame,
        &GUID_WICPixelFormat32bppRGBA,
        WICBitmapDitherTypeNone,
        NULL,
        0.0f,
        WICBitmapPaletteTypeCustom);
    if (FAILED(hr)) goto cleanup;
    hr = IWICBitmapSource_GetSize((IWICBitmapSource *)converter, &width, &height);
    if (FAILED(hr) || width == 0 || height == 0) goto cleanup;
    if ((size_t)width > SIZE_MAX / 4) goto cleanup;
    stride = (size_t)width * 4;
    if ((size_t)height > SIZE_MAX / stride) goto cleanup;
    rgba_size = stride * (size_t)height;
    rgba = (uint8_t *)xmalloc(rgba_size);
    hr = IWICBitmapSource_CopyPixels((IWICBitmapSource *)converter, NULL, (UINT)stride, (UINT)rgba_size, rgba);
    if (FAILED(hr)) goto cleanup;
    *out_png = make_png_rgba((int)width, (int)height, rgba);
    ok = true;

cleanup:
    free(rgba);
    if (converter) IWICFormatConverter_Release(converter);
    if (frame) IWICBitmapFrameDecode_Release(frame);
    if (decoder) IWICBitmapDecoder_Release(decoder);
    if (factory) IWICImagingFactory_Release(factory);
    if (stream) IStream_Release(stream);
    if (mem) GlobalFree(mem);
    if (need_uninit) CoUninitialize();
    return ok;
#else
    (void)payload;
    (void)payload_size;
    (void)out_png;
    return false;
#endif
}

static void write_placeholder_png(const wchar_t *path, int width, int height) {
    size_t pixels = (size_t)width * (size_t)height * 4;
    uint8_t *rgba = (uint8_t *)xmalloc(pixels);
    Buffer png;
    size_t i;
    for (i = 0; i < pixels; i += 4) {
        rgba[i] = 255; rgba[i + 1] = 255; rgba[i + 2] = 255; rgba[i + 3] = 255;
    }
    png = make_png_rgba(width, height, rgba);
    write_all_file(path, png.data, png.size);
    free(rgba);
    buffer_free(&png);
}

static bool parse_png_size(const wchar_t *path, int *out_w, int *out_h) {
    Buffer data = read_all_file(path);
    bool ok = false;
    if (data.size >= 24 && memcmp(data.data, "\x89PNG\r\n\x1a\n", 8) == 0) {
        *out_w = (int)((data.data[16] << 24) | (data.data[17] << 16) | (data.data[18] << 8) | data.data[19]);
        *out_h = (int)((data.data[20] << 24) | (data.data[21] << 16) | (data.data[22] << 8) | data.data[23]);
        ok = true;
    }
    buffer_free(&data);
    return ok;
}

static bool read_varint(const uint8_t *data, size_t size, size_t *pos, uint32_t *value) {
    uint32_t out = 0;
    unsigned shift = 0;
    while (*pos < size) {
        uint8_t b = data[(*pos)++];
        out |= (uint32_t)(b & 0x7f) << shift;
        if (b < 0x80) {
            *value = out;
            return true;
        }
        shift += 7;
        if (shift > 35) return false;
    }
    return false;
}

static char *read_varstr_dup(const uint8_t *data, size_t size, size_t *pos) {
    uint32_t len;
    char *out;
    if (!read_varint(data, size, pos, &len) || *pos + len > size) return NULL;
    out = (char *)xmalloc((size_t)len + 1);
    memcpy(out, data + *pos, len);
    out[len] = 0;
    *pos += len;
    return out;
}

static bool is_ascii_name_char(uint8_t ch) { return isalnum(ch) || ch == '_'; }
static bool is_ascii_name_char_ext(uint8_t ch) { return isalnum(ch) || ch == '_' || ch == '-'; }

static bool is_hex64_at(const uint8_t *data, size_t size, size_t pos) {
    size_t i;
    if (pos + 64 > size) return false;
    for (i = 0; i < 64; ++i) {
        uint8_t ch = data[pos + i];
        if (!(isdigit(ch) || (ch >= 'a' && ch <= 'f'))) return false;
    }
    return true;
}

static const uint8_t *find_ascii_bytes(const uint8_t *data, size_t size, const char *needle) {
    size_t needle_len = strlen(needle);
    size_t pos;
    if (needle_len == 0 || needle_len > size) return NULL;
    for (pos = 0; pos + needle_len <= size; ++pos) {
        if (memcmp(data + pos, needle, needle_len) == 0) return data + pos;
    }
    return NULL;
}

static bool buffer_contains_size_t(const size_t *items, size_t count, size_t value) {
    size_t i;
    for (i = 0; i < count; ++i) if (items[i] == value) return true;
    return false;
}

static void append_resource_record(ResourceRecord **items, size_t *count, size_t *cap, ResourceRecord *record) {
    if (*count == *cap) {
        *cap = *cap ? (*cap * 2) : 16;
        *items = (ResourceRecord *)xrealloc(*items, *cap * sizeof(ResourceRecord));
    }
    (*items)[*count] = *record;
    (*count)++;
}

static wchar_t *build_rel_wpath(const wchar_t *base, const char *rel_utf8) {
    wchar_t *rel = utf8_to_wide(rel_utf8);
    wchar_t *joined = path_join(base, rel);
    free(rel);
    return joined;
}

static char *sanitize_resource_name_utf8(const char *name) {
    size_t len = strlen(name), i, w = 0;
    char *out = (char *)xmalloc(len * 2 + 16);
    for (i = 0; i < len; ++i) {
        unsigned char ch = (unsigned char)name[i];
        if (ch == 0xc2 && i + 1 < len && (unsigned char)name[i + 1] == 0xa7) { i += 1; continue; }
        out[w++] = (isalnum(ch) || ch == '_' || ch == '-' || ch == '.' || ch == ' ') ? (char)ch : '_';
    }
    while (w > 0 && (out[w - 1] == '.' || out[w - 1] == ' ' || out[w - 1] == '_')) w--;
    if (w == 0) { memcpy(out, "texture", 8); w = 7; }
    out[w] = 0;
    return out;
}

static bool infer_square_texture_size(size_t byte_size, int *out_w, int *out_h) {
    int side;
    if (byte_size == 0 || (byte_size % 4) != 0) return false;
    side = (int)sqrt((double)(byte_size / 4));
    if ((size_t)side * (size_t)side * 4 != byte_size) return false;
    *out_w = side; *out_h = side;
    return true;
}
static void extract_named_hash_resources(const uint8_t *stage2, size_t stage2_size, const wchar_t *restored_dir, ResourceRecord **records, size_t *record_count, size_t *record_cap) {
    size_t *seen = NULL, seen_count = 0, seen_cap = 0, i;
    for (i = 0; i + 66 < stage2_size; ++i) {
        size_t name_len = 0, pos, payload_pos;
        uint32_t payload_size;
        const char *ext = NULL, *mode = NULL;
        const uint8_t *output_data = NULL;
        size_t output_size = 0;
        Buffer converted;
        char name[64], sha[65], rel[512];
        wchar_t *path;
        ResourceRecord record;
        memset(&converted, 0, sizeof(converted));
        while (i + name_len < stage2_size && name_len < 48 && is_ascii_name_char(stage2[i + name_len])) name_len++;
        if (name_len == 0 || i + name_len + 65 >= stage2_size || stage2[i + name_len] != '@') continue;
        if (!is_hex64_at(stage2, stage2_size, i + name_len + 1)) continue;
        memcpy(name, stage2 + i, name_len); name[name_len] = 0;
        memcpy(sha, stage2 + i + name_len + 1, 64); sha[64] = 0;
        pos = i + name_len + 65;
        if (!read_varint(stage2, stage2_size, &pos, &payload_size)) continue;
        payload_pos = pos;
        if (payload_pos + payload_size > stage2_size) continue;
        if (buffer_contains_size_t(seen, seen_count, payload_pos)) continue;
        if (payload_size >= 8 && memcmp(stage2 + payload_pos, "\x89PNG\r\n\x1a\n", 8) == 0) { ext = ".png"; mode = "png"; output_data = stage2 + payload_pos; output_size = payload_size; }
        else if (payload_size >= 4 && memcmp(stage2 + payload_pos, "OggS", 4) == 0) { ext = ".ogg"; mode = "ogg"; output_data = stage2 + payload_pos; output_size = payload_size; }
        else if (payload_size >= 12 && memcmp(stage2 + payload_pos, "RIFF", 4) == 0 && memcmp(stage2 + payload_pos + 8, "WEBP", 4) == 0) {
            if (decode_webp_to_png_wic(stage2 + payload_pos, payload_size, &converted)) {
                ext = ".png";
                mode = "webp_to_png";
                output_data = converted.data;
                output_size = converted.size;
            } else {
                ext = ".webp";
                mode = "webp";
                output_data = stage2 + payload_pos;
                output_size = payload_size;
            }
        }
        else continue;
        if (seen_count == seen_cap) { seen_cap = seen_cap ? seen_cap * 2 : 16; seen = (size_t *)xrealloc(seen, seen_cap * sizeof(size_t)); }
        seen[seen_count++] = payload_pos;
        snprintf(rel, sizeof(rel), "resources/%s%s", name, ext);
        path = build_rel_wpath(restored_dir, rel);
        { wchar_t *parent = path_join(restored_dir, L"resources"); ensure_dir(parent); free(parent); }
        write_all_file(path, output_data, output_size);
        free(path);
        memset(&record, 0, sizeof(record));
        record.name = dup_str(name); record.sha256 = dup_str(sha); record.offset = payload_pos; record.size = payload_size; record.rel_path = dup_str(rel); record.mode = dup_str(mode);
        append_resource_record(records, record_count, record_cap, &record);
        buffer_free(&converted);
        i = payload_pos;
    }
    free(seen);
}

static void extract_inline_raw_textures(const uint8_t *stage2, size_t stage2_size, const wchar_t *restored_dir, ResourceRecord **records, size_t *record_count, size_t *record_cap) {
    static const uint8_t marker[4] = {0x80, 0x80, 0x80, 0x02};
    size_t *seen = NULL, seen_count = 0, seen_cap = 0, cursor = 0;
    int variant = 0;
    while (cursor + 4 <= stage2_size) {
        size_t marker_pos = (size_t)-1, i;
        for (i = cursor; i + 4 <= stage2_size; ++i) if (memcmp(stage2 + i, marker, 4) == 0) { marker_pos = i; break; }
        if (marker_pos == (size_t)-1) break;
        cursor = marker_pos + 1;
        {
            ptrdiff_t start_best = -1;
            size_t start;
            for (start = marker_pos > 96 ? marker_pos - 96 : 0; start < marker_pos; ++start) {
                size_t len = marker_pos - start, j;
                bool has_sect = false, bad = false;
                if (len == 0 || len > 48) continue;
                for (j = 0; j < len; ++j) {
                    uint8_t ch = stage2[start + j];
                    if (ch < 32) { bad = true; break; }
                    if (ch == 0xa7) has_sect = true;
                }
                if (!bad && has_sect) start_best = (ptrdiff_t)start;
            }
            if (start_best >= 0) {
                size_t pos = marker_pos, data_pos, probe;
                uint32_t data_size;
                int width = 0, height = 0;
                if (!read_varint(stage2, stage2_size, &pos, &data_size)) continue;
                data_pos = pos;
                if (data_pos + data_size > stage2_size || buffer_contains_size_t(seen, seen_count, data_pos)) continue;
                for (probe = (size_t)start_best > 8 ? (size_t)start_best - 8 : 0; probe < (size_t)start_best; ++probe) {
                    size_t p = probe; uint32_t w, h;
                    if (!read_varint(stage2, stage2_size, &p, &w) || !read_varint(stage2, stage2_size, &p, &h)) continue;
                    if (p > (size_t)start_best) continue;
                    if (w >= 1 && h >= 1 && (size_t)w * (size_t)h * 4 == data_size) { width = (int)w; height = (int)h; }
                }
                if ((width == 0 || height == 0) && !infer_square_texture_size(data_size, &width, &height)) continue;
                {
                    char name_buf[96], *safe_name, rel[512];
                    wchar_t *path;
                    Buffer png;
                    ResourceRecord record;
                    size_t name_len = marker_pos - (size_t)start_best;
                    memcpy(name_buf, stage2 + (size_t)start_best, name_len); name_buf[name_len] = 0;
                    safe_name = sanitize_resource_name_utf8(name_buf);
                    snprintf(rel, sizeof(rel), "resources/texture_%02d_%s.png", variant++, safe_name);
                    free(safe_name);
                    path = build_rel_wpath(restored_dir, rel);
                    { wchar_t *parent = path_join(restored_dir, L"resources"); ensure_dir(parent); free(parent); }
                    png = make_png_rgba(width, height, stage2 + data_pos);
                    write_all_file(path, png.data, png.size);
                    buffer_free(&png);
                    free(path);
                    if (seen_count == seen_cap) { seen_cap = seen_cap ? seen_cap * 2 : 16; seen = (size_t *)xrealloc(seen, seen_cap * sizeof(size_t)); }
                    seen[seen_count++] = data_pos;
                    memset(&record, 0, sizeof(record));
                    record.name = dup_str(name_buf); record.offset = data_pos; record.size = data_size; record.rel_path = dup_str(rel); record.mode = dup_str("inline_raw_rgba");
                    append_resource_record(records, record_count, record_cap, &record);
                }
            }
        }
    }
    free(seen);
}

static void extract_inline_named_rgba_textures(const uint8_t *stage2, size_t stage2_size, const wchar_t *restored_dir, ResourceRecord **records, size_t *record_count, size_t *record_cap) {
    size_t *seen = NULL, seen_count = 0, seen_cap = 0, i;
    int variant = 0;
    for (i = 0; i < stage2_size; ++i) {
        size_t len = 0, pos, data_pos; uint32_t data_size; int width = 0, height = 0; size_t sample_count = 0, opaque_hits = 0;
        char name[64], *safe_name, rel[512]; wchar_t *path; Buffer png; ResourceRecord record;
        if (!isalnum(stage2[i]) && stage2[i] != '_') continue;
        while (i + len < stage2_size && len < 48 && is_ascii_name_char_ext(stage2[i + len])) len++;
        if (len == 0) continue;
        memcpy(name, stage2 + i, len); name[len] = 0;
        pos = i + len;
        if (!read_varint(stage2, stage2_size, &pos, &data_size)) continue;
        if (!infer_square_texture_size(data_size, &width, &height) || data_size < (uint32_t)(256 * 256 * 4)) continue;
        data_pos = pos;
        if (data_pos + data_size > stage2_size || buffer_contains_size_t(seen, seen_count, data_pos)) continue;
        { size_t j, limit = data_size < 4096 ? data_size : 4096; for (j = 3; j < limit; j += 4) { sample_count++; if (stage2[data_pos + j] == 0 || stage2[data_pos + j] == 255) opaque_hits++; } }
        if (sample_count == 0 || opaque_hits * 2 < sample_count) continue;
        safe_name = sanitize_resource_name_utf8(name);
        snprintf(rel, sizeof(rel), "resources/texture_%02d_%s.png", variant++, safe_name);
        free(safe_name);
        path = build_rel_wpath(restored_dir, rel);
        { wchar_t *parent = path_join(restored_dir, L"resources"); ensure_dir(parent); free(parent); }
        png = make_png_rgba(width, height, stage2 + data_pos);
        write_all_file(path, png.data, png.size);
        buffer_free(&png);
        free(path);
        if (seen_count == seen_cap) { seen_cap = seen_cap ? seen_cap * 2 : 16; seen = (size_t *)xrealloc(seen, seen_cap * sizeof(size_t)); }
        seen[seen_count++] = data_pos;
        memset(&record, 0, sizeof(record));
        record.name = dup_str(name); record.offset = data_pos; record.size = data_size; record.rel_path = dup_str(rel); record.mode = dup_str("inline_named_rgba");
        append_resource_record(records, record_count, record_cap, &record);
        i = data_pos;
    }
    free(seen);
}

static char *plausible_ascii_name_dup(const uint8_t *raw, size_t len, bool allow_symbols) {
    size_t i; char *out;
    if (len == 0) return allow_symbols ? dup_str("") : NULL;
    out = (char *)xmalloc(len + 1);
    for (i = 0; i < len; ++i) {
        char ch = (char)raw[i];
        if ((unsigned char)ch < 32 || (unsigned char)ch > 126) { free(out); return NULL; }
        if (!allow_symbols && !(isalnum((unsigned char)ch) || ch == '_' || ch == '-')) { free(out); return NULL; }
        out[i] = ch;
    }
    out[len] = 0;
    return out;
}

static void free_cube(Cube *cube) { free(cube->faces); cube->faces = NULL; cube->face_count = 0; }

static void free_node(Node *node) {
    size_t i;
    free(node->name); free(node->alias);
    for (i = 0; i < node->cube_count; ++i) free_cube(&node->cubes[i]);
    free(node->cubes);
    memset(node, 0, sizeof(*node));
}

static bool parse_node_at(const uint8_t *data, size_t size, size_t pos, Node *out) {
    size_t cursor, i; uint8_t name_len, alias_len; char *name, *alias;
    if (pos >= size) return false;
    name_len = data[pos];
    if (name_len < 1 || name_len > 32 || pos + 1 + name_len > size) return false;
    name = plausible_ascii_name_dup(data + pos + 1, name_len, false);
    if (!name) return false;
    cursor = pos + 1 + name_len;
    if (cursor + 29 > size) { free(name); return false; }
    if (data[cursor] != 0 && data[cursor] != 1) { free(name); return false; }
    memset(out, 0, sizeof(*out));
    out->offset = pos; out->name = name; out->flag = data[cursor++];
    for (i = 0; i < 7; ++i) {
        out->transform[i] = read_f32_le(data + cursor + i * 4);
        if (!(out->transform[i] == out->transform[i]) || fabs(out->transform[i]) > 100000.0f) { free_node(out); return false; }
    }
    cursor += 28;
    alias_len = data[cursor++];
    if (alias_len > 128 || cursor + alias_len > size) { free_node(out); return false; }
    alias = plausible_ascii_name_dup(data + cursor, alias_len, true);
    if (alias_len && !alias) { free_node(out); return false; }
    out->alias = alias ? alias : dup_str("");
    cursor += alias_len;
    out->end = cursor;
    return true;
}

static bool parse_cubes_variant(const uint8_t *data, size_t start, size_t end, bool padded, Cube **out_cubes, size_t *out_count) {
    size_t pos = start, cube_idx;
    uint8_t cube_count; Cube *cubes;
    if (start >= end) { *out_cubes = NULL; *out_count = 0; return true; }
    cube_count = data[pos++];
    if (cube_count == 0) return pos == end;
    if (cube_count > 96) return false;
    cubes = (Cube *)xcalloc(cube_count, sizeof(Cube));
    for (cube_idx = 0; cube_idx < cube_count; ++cube_idx) {
        uint8_t face_count; size_t face_idx;
        while (pos < end && data[pos] == 0) pos++;
        if (pos >= end) goto fail;
        face_count = data[pos++];
        if (face_count < 1 || face_count > 12) goto fail;
        cubes[cube_idx].faces = (Face *)xcalloc(face_count, sizeof(Face));
        cubes[cube_idx].face_count = face_count;
        for (face_idx = 0; face_idx < face_count; ++face_idx) {
            size_t k;
            if (pos + 92 > end) goto fail;
            for (k = 0; k < 3; ++k) cubes[cube_idx].faces[face_idx].normal[k] = read_f32_le(data + pos + k * 4);
            pos += 12;
            for (k = 0; k < 4; ++k) {
                size_t m;
                for (m = 0; m < 5; ++m) cubes[cube_idx].faces[face_idx].verts[k][m] = read_f32_le(data + pos + (k * 5 + m) * 4);
            }
            pos += 80;
        }
        if (padded) { if (pos + 3 > end) goto fail; pos += 3; }
    }
    if (pos != end) goto fail;
    *out_cubes = cubes; *out_count = cube_count; return true;
fail:
    for (cube_idx = 0; cube_idx < cube_count; ++cube_idx) free_cube(&cubes[cube_idx]);
    free(cubes); return false;
}

static bool parse_cubes_between(const uint8_t *data, size_t start, size_t end, Cube **out_cubes, size_t *out_count) {
    if (parse_cubes_variant(data, start, end, false, out_cubes, out_count)) return true;
    return parse_cubes_variant(data, start, end, true, out_cubes, out_count);
}

static bool scan_nodes(const uint8_t *data, size_t start, size_t end, Node **out_nodes, size_t *out_count) {
    Node *headers = NULL, *nodes = NULL; size_t header_count = 0, header_cap = 0, node_count = 0, node_cap = 0, pos; ptrdiff_t last_header_end = -1;
    for (pos = start; pos < end; ++pos) {
        Node node;
        if (!parse_node_at(data, end, pos, &node)) continue;
        if ((ptrdiff_t)node.offset < last_header_end) { free_node(&node); continue; }
        last_header_end = (ptrdiff_t)node.end;
        if (header_count == header_cap) { header_cap = header_cap ? header_cap * 2 : 32; headers = (Node *)xrealloc(headers, header_cap * sizeof(Node)); }
        headers[header_count++] = node;
    }
    for (pos = 0; pos < header_count; ++pos) {
        Node node; memset(&node, 0, sizeof(node));
        node.offset = headers[pos].offset; node.end = headers[pos].end; node.name = dup_str(headers[pos].name); node.alias = dup_str(headers[pos].alias); node.flag = headers[pos].flag; memcpy(node.transform, headers[pos].transform, sizeof(node.transform));
        if (pos > 0 && !parse_cubes_between(data, headers[pos - 1].end, headers[pos].offset, &node.cubes, &node.cube_count)) {
            size_t i; for (i = 0; i < header_count; ++i) free_node(&headers[i]); free(headers); for (i = 0; i < node_count; ++i) free_node(&nodes[i]); free(nodes); return false;
        }
        if (node_count == node_cap) { node_cap = node_cap ? node_cap * 2 : 32; nodes = (Node *)xrealloc(nodes, node_cap * sizeof(Node)); }
        nodes[node_count++] = node;
    }
    { size_t i; for (i = 0; i < header_count; ++i) free_node(&headers[i]); }
    free(headers);
    *out_nodes = nodes; *out_count = node_count; return true;
}

typedef struct {
    char hash_hex[65];
    size_t hash_offset;
    size_t node_scan_start;
    char first_node_name[64];
    char first_node_alias[128];
} ModelCandidate;

typedef struct {
    Node *nodes;
    size_t count;
} NodeChain;

static void free_nodes(Node *nodes, size_t count);

static void node_clone_header(const Node *src, Node *dst) {
    memset(dst, 0, sizeof(*dst));
    dst->offset = src->offset;
    dst->end = src->end;
    dst->name = dup_str(src->name);
    dst->alias = dup_str(src->alias);
    dst->flag = src->flag;
    memcpy(dst->transform, src->transform, sizeof(dst->transform));
}

static void move_node(Node *dst, Node *src) {
    *dst = *src;
    memset(src, 0, sizeof(*src));
}

static void clone_cube_data(const Cube *src, Cube *dst) {
    memset(dst, 0, sizeof(*dst));
    dst->face_count = src->face_count;
    if (src->face_count) {
        dst->faces = (Face *)xcalloc(src->face_count, sizeof(Face));
        memcpy(dst->faces, src->faces, src->face_count * sizeof(Face));
    }
}

static void clone_node_deep(const Node *src, Node *dst) {
    size_t i;
    node_clone_header(src, dst);
    dst->cube_count = src->cube_count;
    if (src->cube_count) {
        dst->cubes = (Cube *)xcalloc(src->cube_count, sizeof(Cube));
        for (i = 0; i < src->cube_count; ++i) clone_cube_data(&src->cubes[i], &dst->cubes[i]);
    }
}

static bool node_name_exists(const Node *nodes, size_t count, const char *name) {
    size_t i;
    for (i = 0; i < count; ++i) if (strcmp(nodes[i].name, name) == 0) return true;
    return false;
}

static bool name_matches_token(const char *name, const char *token) {
    size_t len = strlen(token), pos = len;
    if (strncmp(name, token, len) != 0) return false;
    if (name[len] == 0) return true;
    while (name[pos]) {
        if (!isdigit((unsigned char)name[pos])) return false;
        pos++;
    }
    return true;
}

static bool has_leg_markers(const Node *nodes, size_t count) {
    size_t i;
    for (i = 0; i < count; ++i) {
        const char *name = nodes[i].name;
        if (name_matches_token(name, "Leg") || name_matches_token(name, "LeftLeg") || name_matches_token(name, "RightLeg") ||
            name_matches_token(name, "LeftLowerLeg") || name_matches_token(name, "RightLowerLeg") ||
            name_matches_token(name, "LeftFoot") || name_matches_token(name, "RightFoot")) return true;
    }
    return false;
}

static void append_unique_node_clones(Node **io_nodes, size_t *io_count, const Node *src_nodes, size_t src_count, size_t start_idx) {
    size_t reserve, i, cursor;
    Node *next;
    reserve = src_count > start_idx ? (src_count - start_idx) : 0;
    if (!reserve) return;
    next = (Node *)xrealloc(*io_nodes, (*io_count + reserve) * sizeof(Node));
    *io_nodes = next;
    cursor = *io_count;
    for (i = start_idx; i < src_count; ++i) {
        if (node_name_exists(*io_nodes, cursor, src_nodes[i].name)) continue;
        clone_node_deep(&src_nodes[i], &(*io_nodes)[cursor++]);
    }
    *io_count = cursor;
}

static bool collect_nonoverlap_candidates(const uint8_t *data, size_t start, size_t end, Node **out_nodes, size_t *out_count) {
    Node *headers = NULL;
    size_t count = 0, cap = 0, pos;
    ptrdiff_t last_header_end = -1;
    for (pos = start; pos < end; ++pos) {
        Node node;
        if (!parse_node_at(data, end, pos, &node)) continue;
        if ((ptrdiff_t)node.offset < last_header_end) {
            free_node(&node);
            continue;
        }
        last_header_end = (ptrdiff_t)node.end;
        if (count == cap) {
            cap = cap ? cap * 2 : 64;
            headers = (Node *)xrealloc(headers, cap * sizeof(Node));
        }
        headers[count++] = node;
    }
    *out_nodes = headers;
    *out_count = count;
    return true;
}

static void free_node_chains(NodeChain *chains, size_t count) {
    size_t i;
    if (!chains) return;
    for (i = 0; i < count; ++i) free_nodes(chains[i].nodes, chains[i].count);
    free(chains);
}

static bool flatten_node_chains(NodeChain *chains, size_t chain_count, Node **out_nodes, size_t *out_count) {
    Node *flat;
    size_t total = 0, i, j, cursor = 0;
    for (i = 0; i < chain_count; ++i) total += chains[i].count;
    flat = (Node *)xcalloc(total ? total : 1, sizeof(Node));
    for (i = 0; i < chain_count; ++i) {
        for (j = 0; j < chains[i].count; ++j) move_node(&flat[cursor++], &chains[i].nodes[j]);
        free(chains[i].nodes);
        chains[i].nodes = NULL;
        chains[i].count = 0;
    }
    free(chains);
    *out_nodes = flat;
    *out_count = total;
    return true;
}

static void take_chain_nodes(NodeChain *chain, Node **out_nodes, size_t *out_count) {
    *out_nodes = chain->nodes;
    *out_count = chain->count;
    chain->nodes = NULL;
    chain->count = 0;
}

static bool prepend_compatible_headers(const uint8_t *stage2, size_t search_start, Node **io_nodes, size_t *io_count, size_t max_prepend) {
    size_t prepend_count = 0;
    while (*io_count > 0 && prepend_count < max_prepend) {
        Node *candidates = NULL;
        size_t candidate_count = 0;
        bool found = false;
        size_t first_offset = (*io_nodes)[0].offset;
        size_t i;
        if (search_start >= first_offset) break;
        collect_nonoverlap_candidates(stage2, search_start, first_offset, &candidates, &candidate_count);
        for (i = candidate_count; i-- > 0;) {
            Cube *trial_cubes = NULL;
            size_t trial_count = 0, j;
            Node *next_nodes;
            if (!parse_cubes_between(stage2, candidates[i].end, first_offset, &trial_cubes, &trial_count)) continue;
            next_nodes = (Node *)xcalloc(*io_count + 1, sizeof(Node));
            node_clone_header(&candidates[i], &next_nodes[0]);
            for (j = 0; j < *io_count; ++j) move_node(&next_nodes[j + 1], &(*io_nodes)[j]);
            free((*io_nodes));
            *io_nodes = next_nodes;
            (*io_nodes)[1].cubes = trial_cubes;
            (*io_nodes)[1].cube_count = trial_count;
            (*io_count)++;
            prepend_count++;
            found = true;
            break;
        }
        free_nodes(candidates, candidate_count);
        if (!found) break;
    }
    return true;
}

static bool partition_node_chains(const uint8_t *stage2, size_t size, size_t start, size_t end, size_t min_nodes, size_t max_chains, NodeChain **out_chains, size_t *out_count) {
    static const size_t search_windows[] = {5000, 20000, 100000, 500000, 0};
    Node *candidates = NULL;
    NodeChain *chains = NULL;
    size_t candidate_count = 0, chain_count = 0, chain_cap = 0, cursor = 0;
    if (end > size) end = size;
    collect_nonoverlap_candidates(stage2, start, end, &candidates, &candidate_count);
    while (cursor < candidate_count) {
        size_t chain_idx[1024];
        size_t chain_len = 1;
        size_t tail_idx = cursor;
        bool done = false;
        chain_idx[0] = cursor;
        while (!done) {
            size_t found_idx = (size_t)-1;
            size_t next_start = tail_idx + 1;
            size_t window_idx;
            for (window_idx = 0; window_idx < sizeof(search_windows) / sizeof(search_windows[0]); ++window_idx) {
                size_t cand_idx;
                size_t stop = search_windows[window_idx] == 0 ? candidate_count : next_start + search_windows[window_idx];
                if (stop > candidate_count) stop = candidate_count;
                for (cand_idx = next_start; cand_idx < stop; ++cand_idx) {
                    Cube *trial_cubes = NULL;
                    size_t trial_count = 0;
                    if (!parse_cubes_between(stage2, candidates[tail_idx].end, candidates[cand_idx].offset, &trial_cubes, &trial_count)) continue;
                    {
                        size_t cube_idx;
                        for (cube_idx = 0; cube_idx < trial_count; ++cube_idx) free_cube(&trial_cubes[cube_idx]);
                    }
                    free(trial_cubes);
                    found_idx = cand_idx;
                    break;
                }
                if (found_idx != (size_t)-1) break;
            }
            if (found_idx == (size_t)-1 || chain_len >= sizeof(chain_idx) / sizeof(chain_idx[0])) done = true;
            else {
                tail_idx = found_idx;
                chain_idx[chain_len++] = tail_idx;
            }
        }
        if (chain_len >= min_nodes) {
            NodeChain chain;
            size_t chain_pos;
            memset(&chain, 0, sizeof(chain));
            chain.nodes = (Node *)xcalloc(chain_len, sizeof(Node));
            chain.count = chain_len;
            for (chain_pos = 0; chain_pos < chain_len; ++chain_pos) {
                node_clone_header(&candidates[chain_idx[chain_pos]], &chain.nodes[chain_pos]);
                if (chain_pos > 0) {
                    if (!parse_cubes_between(stage2, candidates[chain_idx[chain_pos - 1]].end, candidates[chain_idx[chain_pos]].offset, &chain.nodes[chain_pos].cubes, &chain.nodes[chain_pos].cube_count)) {
                        free_nodes(candidates, candidate_count);
                        free_node_chains(chains, chain_count);
                        free_nodes(chain.nodes, chain.count);
                        return false;
                    }
                }
            }
            if (chain_count == chain_cap) {
                chain_cap = chain_cap ? chain_cap * 2 : 8;
                chains = (NodeChain *)xrealloc(chains, chain_cap * sizeof(NodeChain));
            }
            chains[chain_count++] = chain;
            if (max_chains != 0 && chain_count >= max_chains) break;
        }
        cursor = tail_idx + 1;
    }
    free_nodes(candidates, candidate_count);
    *out_chains = chains;
    *out_count = chain_count;
    return true;
}

static void free_cubes_array(Cube *cubes, size_t count) {
    size_t i;
    for (i = 0; i < count; ++i) free_cube(&cubes[i]);
    free(cubes);
}

static void find_named_node_offsets(const uint8_t *stage2, size_t size, const char *name, size_t **out_offsets, size_t *out_count) {
    size_t *items = NULL, count = 0, cap = 0, pos, name_len = strlen(name);
    if (name_len == 0 || name_len > 255) {
        *out_offsets = NULL;
        *out_count = 0;
        return;
    }
    for (pos = 0; pos + 1 + name_len <= size; ++pos) {
        Node probe;
        if (stage2[pos] != (uint8_t)name_len) continue;
        if (memcmp(stage2 + pos + 1, name, name_len) != 0) continue;
        if (!parse_node_at(stage2, size, pos, &probe)) continue;
        if (strcmp(probe.name, name) != 0) { free_node(&probe); continue; }
        free_node(&probe);
        if (count == cap) {
            cap = cap ? cap * 2 : 8;
            items = (size_t *)xrealloc(items, cap * sizeof(size_t));
        }
        items[count++] = pos;
        pos += name_len;
    }
    *out_offsets = items;
    *out_count = count;
}

static bool build_chain_from_seed(const uint8_t *stage2, size_t size, size_t seed_offset, size_t scan_limit, Node **out_nodes, size_t *out_count) {
    static const size_t search_windows[] = {5000, 20000, 100000, 500000, 0};
    Node *candidates = NULL, *nodes = NULL;
    size_t candidate_count = 0, idx = 0, prev_idx = 0, node_count = 0, node_cap = 0, end, window_idx;
    bool found_seed = false;
    end = seed_offset + scan_limit < size ? seed_offset + scan_limit : size;
    collect_nonoverlap_candidates(stage2, seed_offset, end, &candidates, &candidate_count);
    for (idx = 0; idx < candidate_count; ++idx) {
        if (candidates[idx].offset == seed_offset) { found_seed = true; break; }
    }
    if (!found_seed) {
        free_nodes(candidates, candidate_count);
        return false;
    }
    while (idx < candidate_count) {
        Node node;
        size_t next_idx = (size_t)-1;
        size_t cand_idx;
        node_cap = node_cap ? node_cap : 32;
        if (node_count == node_cap) {
            node_cap *= 2;
            nodes = (Node *)xrealloc(nodes, node_cap * sizeof(Node));
        } else if (!nodes) {
            nodes = (Node *)xcalloc(node_cap, sizeof(Node));
        }
        clone_node_deep(&candidates[idx], &node);
        if (node_count > 0) {
            free_cubes_array(node.cubes, node.cube_count);
            node.cubes = NULL;
            node.cube_count = 0;
            if (!parse_cubes_between(stage2, candidates[prev_idx].end, candidates[idx].offset, &node.cubes, &node.cube_count)) {
                free_node(&node);
                break;
            }
        }
        nodes[node_count++] = node;
        for (window_idx = 0; window_idx < sizeof(search_windows) / sizeof(search_windows[0]); ++window_idx) {
            size_t stop = search_windows[window_idx] == 0 ? candidate_count : idx + 1 + search_windows[window_idx];
            if (stop > candidate_count) stop = candidate_count;
            for (cand_idx = idx + 1; cand_idx < stop; ++cand_idx) {
                Cube *trial = NULL;
                size_t trial_count = 0;
                if (!parse_cubes_between(stage2, candidates[idx].end, candidates[cand_idx].offset, &trial, &trial_count)) continue;
                free_cubes_array(trial, trial_count);
                next_idx = cand_idx;
                break;
            }
            if (next_idx != (size_t)-1) break;
        }
        if (next_idx == (size_t)-1) break;
        prev_idx = idx;
        idx = next_idx;
        if (node_count >= 128) break;
    }
    free_nodes(candidates, candidate_count);
    *out_nodes = nodes;
    *out_count = node_count;
    return node_count > 0;
}

static bool chain_contains_exact(const Node *nodes, size_t count, const char *name) {
    size_t i;
    for (i = 0; i < count; ++i) if (strcmp(nodes[i].name, name) == 0) return true;
    return false;
}

static bool try_graft_seeded_chain(const uint8_t *stage2, size_t size, ModelResolution *out, const char **seed_names, size_t seed_name_count, const char *required_leg, const char *required_foot, size_t scan_limit) {
    size_t seed_idx;
    for (seed_idx = 0; seed_idx < seed_name_count; ++seed_idx) {
        size_t *offsets = NULL, offset_count = 0, i;
        find_named_node_offsets(stage2, size, seed_names[seed_idx], &offsets, &offset_count);
        for (i = 0; i < offset_count; ++i) {
            Node *chain = NULL;
            size_t chain_count = 0, start_idx = 0;
            if (!build_chain_from_seed(stage2, size, offsets[i], scan_limit, &chain, &chain_count)) continue;
            if (!chain_contains_exact(chain, chain_count, required_leg) || !chain_contains_exact(chain, chain_count, required_foot)) {
                free_nodes(chain, chain_count);
                continue;
            }
            while (start_idx < chain_count) {
                if ((chain[start_idx].alias && chain[start_idx].alias[0] && node_name_exists(out->main_nodes, out->main_count, chain[start_idx].alias) &&
                    (strstr(chain[start_idx].name, "Locator") || strstr(chain[start_idx].name, "Waist") || strcmp(chain[start_idx].name, "DownBody") == 0)) ||
                    strcmp(chain[start_idx].name, "DownBody") == 0 || strcmp(chain[start_idx].name, "Leg") == 0 || strcmp(chain[start_idx].name, required_leg) == 0) break;
                start_idx++;
            }
            append_unique_node_clones(&out->main_nodes, &out->main_count, chain, chain_count, start_idx < chain_count ? start_idx : 0);
            free_nodes(chain, chain_count);
            free(offsets);
            return true;
        }
        free(offsets);
    }
    return false;
}

static void maybe_graft_leg_chains(const uint8_t *stage2, size_t size, ModelResolution *out) {
    static const char *right_seeds[] = {"LeftWaistLocator3", "LeftWaistLocator", "ElytraLocator", "RifleLocator", "BackpackLocator", "PistolLocator", "RightWaistLocator", "DownBody", "Leg", "RightLeg"};
    static const char *left_seeds[] = {"LeftLeg"};
    if (has_leg_markers(out->main_nodes, out->main_count) || has_leg_markers(out->arm_nodes, out->arm_count)) return;
    try_graft_seeded_chain(stage2, size, out, right_seeds, sizeof(right_seeds) / sizeof(right_seeds[0]), "RightLeg", "RightFoot", 1200000);
    if (!chain_contains_exact(out->main_nodes, out->main_count, "LeftLeg")) {
        try_graft_seeded_chain(stage2, size, out, left_seeds, sizeof(left_seeds) / sizeof(left_seeds[0]), "LeftLeg", "LeftFoot", 800000);
    }
}

static void detect_model_ranges(const uint8_t *stage2, size_t size, ModelCandidate **out_items, size_t *out_count) {
    ModelCandidate *items = NULL; size_t count = 0, cap = 0, pos;
    for (pos = 0; pos + 64 < size; ++pos) {
        size_t cursor, node_pos; uint32_t payload_size; Node probe;
        if (!is_hex64_at(stage2, size, pos)) continue;
        cursor = pos + 64;
        if (!read_varint(stage2, size, &cursor, &payload_size)) continue;
        { int zero_skip = 0; while (cursor < size && stage2[cursor] == 0 && zero_skip < 8) { cursor++; zero_skip++; } }
        node_pos = (size_t)-1;
        { size_t probe_end = cursor + 65536 < size ? cursor + 65536 : size; for (; cursor < probe_end; ++cursor) if (parse_node_at(stage2, size, cursor, &probe)) { node_pos = cursor; break; } }
        if (node_pos == (size_t)-1) continue;
        if (count == cap) { cap = cap ? cap * 2 : 32; items = (ModelCandidate *)xrealloc(items, cap * sizeof(ModelCandidate)); }
        memset(&items[count], 0, sizeof(items[count]));
        memcpy(items[count].hash_hex, stage2 + pos, 64); items[count].hash_hex[64] = 0;
        items[count].hash_offset = pos; items[count].node_scan_start = node_pos;
        snprintf(items[count].first_node_name, sizeof(items[count].first_node_name), "%s", probe.name);
        snprintf(items[count].first_node_alias, sizeof(items[count].first_node_alias), "%s", probe.alias ? probe.alias : "");
        free_node(&probe); count++; pos += 63;
    }
    *out_items = items; *out_count = count;
}

static int score_main_candidate(const ModelCandidate *item) {
    int score = 0;
    if (strcmp(item->first_node_name, "X_Root") == 0 || strcmp(item->first_node_name, "MRoot") == 0 || strcmp(item->first_node_name, "Root") == 0 || strcmp(item->first_node_name, "GuiRoot") == 0) score += 100;
    if (strstr(item->first_node_name, "Root")) score += 50;
    if (!strstr(item->first_node_name, "Arm")) score += 10;
    return score;
}

static int score_arm_candidate(const ModelCandidate *item) {
    int score = 0;
    if (strcmp(item->first_node_name, "Arm") == 0 || strcmp(item->first_node_name, "RightArm") == 0 || strcmp(item->first_node_name, "LeftArm") == 0) score += 100;
    if (strstr(item->first_node_name, "Arm")) score += 50;
    return score;
}

static void resolve_main_arm_nodes(const uint8_t *stage2, size_t size, ModelResolution *out) {
    const char *main_hash = "1441338ddc76a830a82529b5e5d952317220830a84c231b4dd8d0efbcc6c0572";
    const char *arm_hash = "7ded38d630b32b356788fab54be9f963357e130bd67156c0184bc6a0871a1a45";
    const uint8_t *main_pos = find_ascii_bytes(stage2, size, main_hash);
    const uint8_t *arm_pos = find_ascii_bytes(stage2, size, arm_hash);
    memset(out, 0, sizeof(*out));
    if (main_pos && arm_pos) {
        size_t main_cursor = (size_t)(main_pos - stage2) + 64, arm_cursor = (size_t)(arm_pos - stage2) + 64; uint32_t tmp;
        if (read_varint(stage2, size, &main_cursor, &tmp) && read_varint(stage2, size, &arm_cursor, &tmp)) {
            int zero_skip = 0;
            bool main_ok = false, arm_ok = false;
            while (main_cursor < size && stage2[main_cursor] == 0 && zero_skip < 8) { main_cursor++; zero_skip++; }
            zero_skip = 0;
            while (arm_cursor < size && stage2[arm_cursor] == 0 && zero_skip < 8) { arm_cursor++; zero_skip++; }
            main_ok = scan_nodes(stage2, main_cursor, (size_t)(arm_pos - stage2) > 2 ? (size_t)(arm_pos - stage2) - 2 : size, &out->main_nodes, &out->main_count);
            if (!main_ok) {
                NodeChain *main_chains = NULL;
                size_t main_chain_count = 0;
                if (partition_node_chains(stage2, size, main_cursor, (size_t)(arm_pos - stage2) > 2 ? (size_t)(arm_pos - stage2) - 2 : size, 2, 0, &main_chains, &main_chain_count) && main_chain_count > 0) {
                    flatten_node_chains(main_chains, main_chain_count, &out->main_nodes, &out->main_count);
                    strcpy(out->main_mode, "fixed_hash_chain_fallback");
                    main_ok = true;
                } else {
                    free_node_chains(main_chains, main_chain_count);
                }
            } else {
                strcpy(out->main_mode, "fixed_hash");
            }
            arm_ok = scan_nodes(stage2, arm_cursor, size, &out->arm_nodes, &out->arm_count);
            if (!arm_ok) {
                NodeChain *arm_chains = NULL;
                size_t arm_chain_count = 0;
                if (partition_node_chains(stage2, size, arm_cursor, size, 2, 0, &arm_chains, &arm_chain_count) && arm_chain_count > 0) {
                    flatten_node_chains(arm_chains, arm_chain_count, &out->arm_nodes, &out->arm_count);
                    strcpy(out->arm_mode, "fixed_hash_chain_fallback");
                    arm_ok = true;
                } else {
                    free_node_chains(arm_chains, arm_chain_count);
                }
            } else {
                strcpy(out->arm_mode, "fixed_hash");
            }
            if (main_ok && arm_ok) {
                out->main_hash_offset = (size_t)(main_pos - stage2); out->main_node_scan_start = main_cursor; out->arm_hash_offset = (size_t)(arm_pos - stage2); out->arm_node_scan_start = arm_cursor; return;
            }
            free_nodes(out->main_nodes, out->main_count); out->main_nodes = NULL; out->main_count = 0;
            free_nodes(out->arm_nodes, out->arm_count); out->arm_nodes = NULL; out->arm_count = 0;
        }
    }
    {
        ModelCandidate *items = NULL; size_t count = 0, main_idx = (size_t)-1, arm_idx = (size_t)-1, i;
        detect_model_ranges(stage2, size, &items, &count);
        if (count >= 2) {
            size_t a = count - 2;
            size_t b = count - 1;
            main_idx = score_main_candidate(&items[a]) >= score_main_candidate(&items[b]) ? a : b;
            arm_idx = score_arm_candidate(&items[a]) >= score_arm_candidate(&items[b]) ? a : b;
            if (main_idx == arm_idx) arm_idx = (main_idx == a) ? b : a;
        }
        if (main_idx == (size_t)-1) {
            for (i = 0; i < count; ++i) if (main_idx == (size_t)-1 || score_main_candidate(&items[i]) > score_main_candidate(&items[main_idx])) main_idx = i;
        }
        if (arm_idx == (size_t)-1) {
            for (i = 0; i < count; ++i) if (i != main_idx && (arm_idx == (size_t)-1 || score_arm_candidate(&items[i]) > score_arm_candidate(&items[arm_idx]))) arm_idx = i;
        }
        if (main_idx != (size_t)-1 && arm_idx != (size_t)-1) {
            size_t main_end = items[main_idx].hash_offset < items[arm_idx].hash_offset ? items[arm_idx].hash_offset - 2 : size;
            bool main_ok = false, arm_ok = false;
            main_ok = scan_nodes(stage2, items[main_idx].node_scan_start, main_end, &out->main_nodes, &out->main_count);
            if (!main_ok) {
                NodeChain *main_chains = NULL;
                size_t main_chain_count = 0;
                if (partition_node_chains(stage2, size, items[main_idx].node_scan_start, main_end, 2, 0, &main_chains, &main_chain_count) && main_chain_count > 0) {
                    flatten_node_chains(main_chains, main_chain_count, &out->main_nodes, &out->main_count);
                    strcpy(out->main_mode, "hash_scan_chain_fallback");
                    main_ok = true;
                } else {
                    free_node_chains(main_chains, main_chain_count);
                }
            } else {
                strcpy(out->main_mode, "hash_scan");
            }
            arm_ok = scan_nodes(stage2, items[arm_idx].node_scan_start, size, &out->arm_nodes, &out->arm_count);
            if (!arm_ok) {
                NodeChain *arm_chains = NULL;
                size_t arm_chain_count = 0;
                if (partition_node_chains(stage2, size, items[arm_idx].node_scan_start, size, 2, 0, &arm_chains, &arm_chain_count) && arm_chain_count > 0) {
                    flatten_node_chains(arm_chains, arm_chain_count, &out->arm_nodes, &out->arm_count);
                    strcpy(out->arm_mode, "hash_scan_chain_fallback");
                    arm_ok = true;
                } else {
                    free_node_chains(arm_chains, arm_chain_count);
                }
            } else {
                strcpy(out->arm_mode, "hash_scan");
            }
            if (main_ok && arm_ok) {
                out->main_hash_offset = items[main_idx].hash_offset; out->main_node_scan_start = items[main_idx].node_scan_start; out->arm_hash_offset = items[arm_idx].hash_offset; out->arm_node_scan_start = items[arm_idx].node_scan_start; free(items); return;
            }
            free_nodes(out->main_nodes, out->main_count); out->main_nodes = NULL; out->main_count = 0;
            free_nodes(out->arm_nodes, out->arm_count); out->arm_nodes = NULL; out->arm_count = 0;
        }
        if (count > 0) {
            for (i = count; i-- > 0;) {
                if (scan_nodes(stage2, items[i].node_scan_start, size, &out->main_nodes, &out->main_count)) {
                    strcpy(out->main_mode, "last_candidate_fallback");
                    out->main_hash_offset = items[i].hash_offset;
                    out->main_node_scan_start = items[i].node_scan_start;
                    break;
                }
            }
            if (out->main_nodes && count > 1) {
                for (i = count - 1; i-- > 0;) {
                    if (items[i].hash_offset == out->main_hash_offset) continue;
                    if (scan_nodes(stage2, items[i].node_scan_start, size, &out->arm_nodes, &out->arm_count)) {
                        strcpy(out->arm_mode, "last_candidate_fallback");
                        out->arm_hash_offset = items[i].hash_offset;
                        out->arm_node_scan_start = items[i].node_scan_start;
                        break;
                    }
                }
            }
            if (out->main_nodes) {
                if (!out->arm_nodes) {
                    strcpy(out->arm_mode, "empty_fallback");
                    out->arm_hash_offset = 0;
                    out->arm_node_scan_start = 0;
                }
                free(items);
                return;
            }
        }
        free(items);
    }
    {
        NodeChain *chains = NULL;
        size_t chain_count = 0;
        if (partition_node_chains(stage2, size, 0, size, 8, 4, &chains, &chain_count) && chain_count >= 2) {
            take_chain_nodes(&chains[0], &out->main_nodes, &out->main_count);
            take_chain_nodes(&chains[1], &out->arm_nodes, &out->arm_count);
            prepend_compatible_headers(stage2, out->main_count && out->main_nodes[0].offset > 65536 ? out->main_nodes[0].offset - 65536 : 0, &out->main_nodes, &out->main_count, 2);
            prepend_compatible_headers(stage2, out->arm_count && out->arm_nodes[0].offset > 65536 ? out->arm_nodes[0].offset - 65536 : 0, &out->arm_nodes, &out->arm_count, 4);
            strcpy(out->main_mode, "chain_fallback");
            strcpy(out->arm_mode, "chain_fallback");
            out->main_hash_offset = 0;
            out->main_node_scan_start = out->main_count ? out->main_nodes[0].offset : 0;
            out->arm_hash_offset = 0;
            out->arm_node_scan_start = out->arm_count ? out->arm_nodes[0].offset : 0;
            if (chain_count > 2) {
                size_t i;
                for (i = 2; i < chain_count; ++i) free_nodes(chains[i].nodes, chains[i].count);
            }
            free(chains);
            return;
        }
        free_node_chains(chains, chain_count);
    }
    out->main_nodes = (Node *)xcalloc(1, sizeof(Node));
    out->main_count = 0;
    out->arm_nodes = (Node *)xcalloc(1, sizeof(Node));
    out->arm_count = 0;
    strcpy(out->main_mode, "empty_fallback");
    strcpy(out->arm_mode, "empty_fallback");
}
static void stage2_to_model_vertex(float x, float y, float z, float *ox, float *oy, float *oz) { *ox = -x * 16.0f; *oy = y * 16.0f; *oz = z * 16.0f; }
static void stage2_to_model_normal(const float normal[3], float *ox, float *oy, float *oz) { *ox = -normal[0]; *oy = normal[1]; *oz = normal[2]; }

static void write_mtl(const wchar_t *path, const char *material_name, const char *texture_name) {
    FILE *fp = _wfopen(path, L"wb");
    if (!fp) die("failed to open mtl");
    fprintf(fp, "newmtl %s\nKa 1.0 1.0 1.0\nKd 1.0 1.0 1.0\nKs 0.0 0.0 0.0\nd 1.0\nmap_Kd %s\n", material_name, texture_name);
    fclose(fp);
}

typedef struct {
    size_t nodes_with_geometry;
    size_t quads;
    size_t vertices_written;
    size_t texcoords_written;
    size_t normals_written;
    size_t face_vertices_written;
} ObjStats;

static ObjStats write_obj(const Node *nodes, size_t node_count, const wchar_t *path, const char *mtl_name, const char *material_name) {
    FILE *fp = _wfopen(path, L"wb");
    ObjStats stats; size_t vertex_index = 1, tex_index = 1, norm_index = 1, i;
    memset(&stats, 0, sizeof(stats));
    if (!fp) die("failed to open obj");
    fprintf(fp, "mtllib %s\nusemtl %s\n", mtl_name, material_name);
    for (i = 0; i < node_count; ++i) {
        size_t cube_idx;
        if (nodes[i].cube_count == 0) continue;
        stats.nodes_with_geometry++;
        fprintf(fp, "g %s_%zx\n", nodes[i].name, nodes[i].offset);
        for (cube_idx = 0; cube_idx < nodes[i].cube_count; ++cube_idx) {
            size_t face_idx;
            fprintf(fp, "o %s_%zu\n", nodes[i].name, cube_idx);
            for (face_idx = 0; face_idx < nodes[i].cubes[cube_idx].face_count; ++face_idx) {
                float nx, ny, nz; char refs[4][64]; size_t vert_idx;
                stage2_to_model_normal(nodes[i].cubes[cube_idx].faces[face_idx].normal, &nx, &ny, &nz);
                fprintf(fp, "vn %.6f %.6f %.6f\n", nx, ny, nz);
                for (vert_idx = 0; vert_idx < 4; ++vert_idx) {
                    float vx, vy, vz; float *vert = nodes[i].cubes[cube_idx].faces[face_idx].verts[vert_idx];
                    stage2_to_model_vertex(vert[0], vert[1], vert[2], &vx, &vy, &vz);
                    fprintf(fp, "v %.6f %.6f %.6f\n", vx, vy, vz);
                    fprintf(fp, "vt %.6f %.6f\n", vert[3], 1.0f - vert[4]);
                    snprintf(refs[vert_idx], sizeof(refs[vert_idx]), "%zu/%zu/%zu", vertex_index++, tex_index++, norm_index);
                    stats.face_vertices_written++;
                }
                fprintf(fp, "f %s %s %s %s\n", refs[3], refs[2], refs[1], refs[0]);
                norm_index++; stats.quads++;
            }
        }
    }
    fclose(fp);
    stats.vertices_written = vertex_index - 1; stats.texcoords_written = tex_index - 1; stats.normals_written = norm_index - 1;
    return stats;
}

static void cube_bounds(const Cube *cube, float mins[3], float maxs[3]) {
    size_t face_idx; bool first = true;
    for (face_idx = 0; face_idx < cube->face_count; ++face_idx) {
        size_t v;
        for (v = 0; v < 4; ++v) {
            float x, y, z;
            stage2_to_model_vertex(cube->faces[face_idx].verts[v][0], cube->faces[face_idx].verts[v][1], cube->faces[face_idx].verts[v][2], &x, &y, &z);
            if (first) { mins[0] = maxs[0] = x; mins[1] = maxs[1] = y; mins[2] = maxs[2] = z; first = false; }
            else {
                if (x < mins[0]) mins[0] = x; if (y < mins[1]) mins[1] = y; if (z < mins[2]) mins[2] = z;
                if (x > maxs[0]) maxs[0] = x; if (y > maxs[1]) maxs[1] = y; if (z > maxs[2]) maxs[2] = z;
            }
        }
    }
}

static void json_write_string(FILE *fp, const char *text) {
    const unsigned char *p = (const unsigned char *)(text ? text : "");
    fputc('"', fp);
    while (*p) {
        unsigned char ch = *p++;
        switch (ch) {
            case '\\': fputs("\\\\", fp); break; case '"': fputs("\\\"", fp); break; case '\b': fputs("\\b", fp); break; case '\f': fputs("\\f", fp); break; case '\n': fputs("\\n", fp); break; case '\r': fputs("\\r", fp); break; case '\t': fputs("\\t", fp); break;
            default: if (ch < 0x20) fprintf(fp, "\\u%04x", ch); else fputc(ch, fp); break;
        }
    }
    fputc('"', fp);
}

static void free_anim_scalar(AnimScalarValue *value) {
    free(value->svalue);
    value->svalue = NULL;
}

static void free_animation_record(AnimationRecord *record) {
    size_t i, j, k;
    free(record->name);
    for (i = 0; i < record->parsed_bone_count; ++i) {
        free(record->bones[i].name);
        for (j = 0; j < record->bones[i].track_count; ++j) {
            free(record->bones[i].tracks[j].kind);
            for (k = 0; k < record->bones[i].tracks[j].key_count; ++k) {
                size_t c;
                for (c = 0; c < 3; ++c) {
                    free_anim_scalar(&record->bones[i].tracks[j].keys[k].post[c]);
                    free_anim_scalar(&record->bones[i].tracks[j].keys[k].pre[c]);
                }
            }
            free(record->bones[i].tracks[j].keys);
        }
        free(record->bones[i].tracks);
    }
    free(record->bones);
    memset(record, 0, sizeof(*record));
}

static bool anim_read_u8(const uint8_t *data, size_t size, size_t *pos, uint8_t *out) {
    if (*pos >= size) return false;
    *out = data[(*pos)++];
    return true;
}

static bool anim_read_u32(const uint8_t *data, size_t size, size_t *pos, uint32_t *out) {
    if (*pos + 4 > size) return false;
    *out = (uint32_t)data[*pos] | ((uint32_t)data[*pos + 1] << 8) | ((uint32_t)data[*pos + 2] << 16) | ((uint32_t)data[*pos + 3] << 24);
    *pos += 4;
    return true;
}

static bool anim_read_f32(const uint8_t *data, size_t size, size_t *pos, float *out) {
    if (*pos + 4 > size) return false;
    *out = read_f32_le(data + *pos);
    *pos += 4;
    return true;
}

static bool plausible_utf8_name(const uint8_t *raw, size_t len) {
    size_t i;
    if (len == 0) return false;
    for (i = 0; i < len; ++i) {
        if (raw[i] < 0x20) return false;
    }
    return true;
}

static bool anim_read_name(const uint8_t *data, size_t size, size_t *pos, char **out) {
    uint8_t len;
    if (!anim_read_u8(data, size, pos, &len) || len == 0 || *pos + len > size) return false;
    if (!plausible_utf8_name(data + *pos, len)) return false;
    *out = (char *)xmalloc((size_t)len + 1);
    memcpy(*out, data + *pos, len);
    (*out)[len] = 0;
    *pos += len;
    return true;
}

static bool anim_read_scalar(const uint8_t *data, size_t size, size_t *pos, AnimScalarValue *out) {
    uint8_t tag;
    memset(out, 0, sizeof(*out));
    if (!anim_read_u8(data, size, pos, &tag)) return false;
    if (tag == 1) {
        out->kind = 1;
        return anim_read_f32(data, size, pos, &out->fvalue);
    }
    if (tag == 2) {
        uint32_t len;
        if (!read_varint(data, size, pos, &len) || *pos + len > size) return false;
        out->kind = 2;
        out->svalue = (char *)xmalloc((size_t)len + 1);
        memcpy(out->svalue, data + *pos, len);
        out->svalue[len] = 0;
        *pos += len;
        return true;
    }
    return false;
}

static bool anim_read_vec3(const uint8_t *data, size_t size, size_t *pos, AnimScalarValue out[3]) {
    size_t i;
    for (i = 0; i < 3; ++i) {
        if (!anim_read_scalar(data, size, pos, &out[i])) return false;
    }
    return true;
}

static bool looks_like_animation_header(const uint8_t *data, size_t pos, size_t end) {
    uint8_t name_len, loop_mode, bone_count;
    uint32_t zero;
    float length;
    if (pos >= end) return false;
    name_len = data[pos];
    if (name_len < 1 || name_len > 64) return false;
    if (pos + 1 + name_len + 9 > end) return false;
    if (!plausible_utf8_name(data + pos + 1, name_len)) return false;
    length = read_f32_le(data + pos + 1 + name_len);
    loop_mode = data[pos + 1 + name_len + 4];
    zero = (uint32_t)data[pos + 1 + name_len + 5] |
           ((uint32_t)data[pos + 1 + name_len + 6] << 8) |
           ((uint32_t)data[pos + 1 + name_len + 7] << 16) |
           ((uint32_t)data[pos + 1 + name_len + 8] << 24);
    bone_count = data[pos + 1 + name_len + 9];
    if (!(loop_mode == 1 || loop_mode == 2 || loop_mode == 3)) return false;
    if (!(zero == 0 || zero == 1)) return false;
    if (bone_count > 96) return false;
    if (!(length == length)) return false;
    if (!(length == INFINITY || (length >= 0.0f && length <= 1000000000.0f))) return false;
    return true;
}

static bool parse_track_with_count(const uint8_t *data, size_t size, size_t *pos, const char *kind, uint32_t key_count, AnimTrack *out) {
    size_t i;
    memset(out, 0, sizeof(*out));
    if (key_count == 0) return true;
    out->kind = dup_str(kind);
    out->keys = (AnimKeyframe *)xcalloc(key_count, sizeof(AnimKeyframe));
    out->key_count = key_count;
    for (i = 0; i < key_count; ++i) {
        uint8_t has_pre;
        if (!anim_read_f32(data, size, pos, &out->keys[i].time)) return false;
        if (!anim_read_u8(data, size, pos, &out->keys[i].lerp_mode)) return false;
        if (!anim_read_vec3(data, size, pos, out->keys[i].post)) return false;
        if (!anim_read_u8(data, size, pos, &has_pre)) return false;
        if (has_pre) {
            out->keys[i].has_pre = true;
            if (!anim_read_vec3(data, size, pos, out->keys[i].pre)) return false;
        }
    }
    return true;
}

static bool parse_track(const uint8_t *data, size_t size, size_t *pos, const char *kind, AnimTrack *out, bool *present) {
    size_t saved = *pos;
    uint8_t key_count8;
    uint32_t dense_count;
    *present = false;
    memset(out, 0, sizeof(*out));
    if (!anim_read_u8(data, size, pos, &key_count8)) return false;
    if (key_count8 == 0) return true;
    if (key_count8 < 0x80) {
        size_t trial = *pos;
        if (parse_track_with_count(data, size, &trial, kind, key_count8, out)) {
            *pos = trial;
            *present = true;
            return true;
        }
        free(out->kind);
        free(out->keys);
        memset(out, 0, sizeof(*out));
    }
    *pos = saved;
    if (!read_varint(data, size, pos, &dense_count)) return false;
    if (!parse_track_with_count(data, size, pos, kind, dense_count, out)) return false;
    *present = dense_count != 0;
    return true;
}

static bool parse_animation_at(const uint8_t *data, size_t size, size_t start, size_t end, AnimationRecord *out) {
    size_t pos = start;
    uint8_t bone_count;
    size_t bone_idx;
    memset(out, 0, sizeof(*out));
    out->offset = start;
    if (!anim_read_name(data, size, &pos, &out->name)) return false;
    if (!anim_read_f32(data, size, &pos, &out->length)) return false;
    if (!anim_read_u8(data, size, &pos, &out->loop_mode)) return false;
    if (!anim_read_u32(data, size, &pos, &out->zero)) return false;
    if (!anim_read_u8(data, size, &pos, &bone_count)) return false;
    out->bone_count = bone_count;
    out->bones = (AnimBone *)xcalloc(bone_count ? bone_count : 1, sizeof(AnimBone));
    for (bone_idx = 0; bone_idx < bone_count; ++bone_idx) {
        AnimTrack track;
        bool present;
        if (bone_idx > 0 && looks_like_animation_header(data, pos, end)) break;
        if (!anim_read_name(data, size, &pos, &out->bones[bone_idx].name)) return false;
        out->bones[bone_idx].tracks = (AnimTrack *)xcalloc(3, sizeof(AnimTrack));
        out->bones[bone_idx].track_count = 0;
        if (!parse_track(data, size, &pos, "rotation", &track, &present)) return false;
        if (present) out->bones[bone_idx].tracks[out->bones[bone_idx].track_count++] = track;
        if (!parse_track(data, size, &pos, "position", &track, &present)) return false;
        if (present) out->bones[bone_idx].tracks[out->bones[bone_idx].track_count++] = track;
        if (!parse_track(data, size, &pos, "scale", &track, &present)) return false;
        if (present) out->bones[bone_idx].tracks[out->bones[bone_idx].track_count++] = track;
        out->parsed_bone_count++;
        if (pos > end) return false;
        if (looks_like_animation_header(data, pos, end)) break;
    }
    out->end_offset = pos;
    return true;
}

static bool offset_in_ranges(size_t offset, const size_t *starts, const size_t *ends, size_t count) {
    size_t i;
    for (i = 0; i < count; ++i) {
        if (starts[i] <= offset && offset < ends[i]) return true;
    }
    return false;
}

static void write_anim_scalar(FILE *fp, const AnimScalarValue *value) {
    if (value->kind == 2 && value->svalue) json_write_string(fp, value->svalue);
    else fprintf(fp, "%.6g", value->fvalue);
}

static bool scalar_vec_single_key(const AnimTrack *track, double outv[3]) {
    size_t i;
    if (track->key_count != 1 || track->keys[0].time != 0.0f || track->keys[0].has_pre) return false;
    for (i = 0; i < 3; ++i) {
        if (track->keys[0].post[i].kind != 1) return false;
        outv[i] = track->keys[0].post[i].fvalue;
    }
    return true;
}

static void write_bedrock_track(FILE *fp, const AnimTrack *track) {
    static const char *lerp_map[] = {"", "linear", "catmullrom", "step"};
    double values[3];
    size_t i;
    if (scalar_vec_single_key(track, values)) {
        if (strcmp(track->kind, "scale") == 0 && values[0] == values[1] && values[1] == values[2]) {
            fprintf(fp, "%.6g", values[0]);
        } else {
            fprintf(fp, "[%.6g, %.6g, %.6g]", values[0], values[1], values[2]);
        }
        return;
    }
    fprintf(fp, "{\n");
    for (i = 0; i < track->key_count; ++i) {
        char tbuf[32];
        if (floor(track->keys[i].time) == track->keys[i].time) snprintf(tbuf, sizeof(tbuf), "%.1f", track->keys[i].time);
        else snprintf(tbuf, sizeof(tbuf), "%.4f", track->keys[i].time);
        fprintf(fp, "          ");
        json_write_string(fp, tbuf);
        fprintf(fp, ": ");
        if (!track->keys[i].has_pre && track->keys[i].lerp_mode == 0 &&
            track->keys[i].post[0].kind == 1 && track->keys[i].post[1].kind == 1 && track->keys[i].post[2].kind == 1) {
            fprintf(fp, "[%.6g, %.6g, %.6g]", track->keys[i].post[0].fvalue, track->keys[i].post[1].fvalue, track->keys[i].post[2].fvalue);
        } else {
            size_t c;
            fprintf(fp, "{ \"post\": [");
            for (c = 0; c < 3; ++c) {
                write_anim_scalar(fp, &track->keys[i].post[c]);
                if (c + 1 < 3) fprintf(fp, ", ");
            }
            fprintf(fp, "]");
            if (track->keys[i].has_pre) {
                fprintf(fp, ", \"pre\": [");
                for (c = 0; c < 3; ++c) {
                    write_anim_scalar(fp, &track->keys[i].pre[c]);
                    if (c + 1 < 3) fprintf(fp, ", ");
                }
                fprintf(fp, "]");
            }
            if (track->keys[i].lerp_mode > 0 && track->keys[i].lerp_mode < 4) {
                fprintf(fp, ", \"lerp_mode\": ");
                json_write_string(fp, lerp_map[track->keys[i].lerp_mode]);
            }
            fprintf(fp, " }");
        }
        fprintf(fp, "%s\n", i + 1 < track->key_count ? "," : "");
    }
    fprintf(fp, "        }");
}

static void write_animation_outputs(const wchar_t *section_dir, const AnimationRecord *records, size_t record_count, const char *section_name, size_t section_start, size_t section_end) {
    wchar_t *raw_path = path_join(section_dir, L"raw.json");
    wchar_t *bedrock_path = path_join(section_dir, L"bedrock.animation.json");
    wchar_t *manifest_path = path_join(section_dir, L"manifest.json");
    FILE *fp;
    size_t i, j, k;
    fp = _wfopen(raw_path, L"wb");
    if (!fp) die("failed to open raw animation json");
    fprintf(fp, "{\n");
    for (i = 0; i < record_count; ++i) {
        fprintf(fp, "  ");
        json_write_string(fp, records[i].name);
        fprintf(fp, ": {\n    \"offset\": %zu,\n    \"end_offset\": %zu,\n    \"length\": %.6g,\n    \"loop_mode\": %u,\n    \"bone_count\": %u,\n    \"bones\": [\n", records[i].offset, records[i].end_offset, records[i].length, records[i].loop_mode, records[i].bone_count);
        for (j = 0; j < records[i].parsed_bone_count; ++j) {
            fprintf(fp, "      {\n        \"name\": ");
            json_write_string(fp, records[i].bones[j].name);
            fprintf(fp, ",\n        \"tracks\": {\n");
            for (k = 0; k < records[i].bones[j].track_count; ++k) {
                size_t m;
                fprintf(fp, "          ");
                json_write_string(fp, records[i].bones[j].tracks[k].kind);
                fprintf(fp, ": [\n");
                for (m = 0; m < records[i].bones[j].tracks[k].key_count; ++m) {
                    size_t c;
                    fprintf(fp, "            { \"time\": %.6g, \"lerp_mode\": %u, \"post\": [", records[i].bones[j].tracks[k].keys[m].time, records[i].bones[j].tracks[k].keys[m].lerp_mode);
                    for (c = 0; c < 3; ++c) {
                        write_anim_scalar(fp, &records[i].bones[j].tracks[k].keys[m].post[c]);
                        if (c + 1 < 3) fprintf(fp, ", ");
                    }
                    fprintf(fp, "], \"pre\": ");
                    if (records[i].bones[j].tracks[k].keys[m].has_pre) {
                        fprintf(fp, "[");
                        for (c = 0; c < 3; ++c) {
                            write_anim_scalar(fp, &records[i].bones[j].tracks[k].keys[m].pre[c]);
                            if (c + 1 < 3) fprintf(fp, ", ");
                        }
                        fprintf(fp, "]");
                    } else {
                        fprintf(fp, "null");
                    }
                    fprintf(fp, " }%s\n", m + 1 < records[i].bones[j].tracks[k].key_count ? "," : "");
                }
                fprintf(fp, "          ]%s\n", k + 1 < records[i].bones[j].track_count ? "," : "");
            }
            fprintf(fp, "        }\n      }%s\n", j + 1 < records[i].parsed_bone_count ? "," : "");
        }
        fprintf(fp, "    ]\n  }%s\n", i + 1 < record_count ? "," : "");
    }
    fprintf(fp, "}\n");
    fclose(fp);

    fp = _wfopen(bedrock_path, L"wb");
    if (!fp) die("failed to open bedrock animation json");
    fprintf(fp, "{\n  \"format_version\": \"1.8.0\",\n  \"animations\": {\n");
    for (i = 0; i < record_count; ++i) {
        fprintf(fp, "    ");
        json_write_string(fp, records[i].name);
        fprintf(fp, ": {\n");
        if (records[i].loop_mode == 1) fprintf(fp, "      \"loop\": true,\n");
        else if (records[i].loop_mode == 3) fprintf(fp, "      \"loop\": \"hold_on_last_frame\",\n");
        if (!isinf(records[i].length)) fprintf(fp, "      \"animation_length\": %.6g,\n", records[i].length);
        fprintf(fp, "      \"bones\": {\n");
        for (j = 0; j < records[i].parsed_bone_count; ++j) {
            fprintf(fp, "        ");
            json_write_string(fp, records[i].bones[j].name);
            fprintf(fp, ": {\n");
            for (k = 0; k < records[i].bones[j].track_count; ++k) {
                fprintf(fp, "          ");
                json_write_string(fp, records[i].bones[j].tracks[k].kind);
                fprintf(fp, ": ");
                write_bedrock_track(fp, &records[i].bones[j].tracks[k]);
                fprintf(fp, "%s\n", k + 1 < records[i].bones[j].track_count ? "," : "");
            }
            fprintf(fp, "        }%s\n", j + 1 < records[i].parsed_bone_count ? "," : "");
        }
        fprintf(fp, "      }\n    }%s\n", i + 1 < record_count ? "," : "");
    }
    fprintf(fp, "  }\n}\n");
    fclose(fp);

    fp = _wfopen(manifest_path, L"wb");
    if (!fp) die("failed to open animation manifest");
    fprintf(fp, "{\n  \"section_name\": ");
    json_write_string(fp, section_name);
    fprintf(fp, ",\n  \"section_start\": %zu,\n  \"section_end\": %zu,\n  \"parsed_count\": %zu,\n  \"parsed_names\": [", section_start, section_end, record_count);
    for (i = 0; i < record_count; ++i) {
        if (i) fprintf(fp, ", ");
        json_write_string(fp, records[i].name);
    }
    fprintf(fp, "]\n}\n");
    fclose(fp);
    free(raw_path);
    free(bedrock_path);
    free(manifest_path);
}

static size_t recover_stage2_animations(const uint8_t *stage2, size_t size, const wchar_t *out_dir) {
    struct { const char *name; const char *hash; } sections[] = {
        {"main", "77747b1980f2b9102031479f1b13ada98ff93993f95fc67cc68a71b0ef62edfc"},
        {"arm", "32dd47611a7ffd0c98835afcc329d2e4a96815871e56d38758a7ff9954e5a627"},
        {"tlm", "f16b6b7bb5f6e4bb7b0c5b1a44abbb8e0ae43e019759df04fdfc3585bab164cc"},
        {"extra", "c1afd615baf7ec957abcf4e9414ab5272eb276f6d2f57c3b1cd29ffc248acaa5"},
        {"fp_arm", "17b10e3b6c163069d61c4e26cf778b2d9d5f9fa3b90265866dd09426252e13a2"},
        {"tac", "e9974ac928f41654021cb2510be9a4d9d5ca2806dccee38d807cef6e17bc1e5a"},
        {"carryon", "5371aee783c07a9d441d3b9a88666c349e692c2461bd07037ecf274423ca376e"},
        {"iss", "de5dea57950271fdbaaf242f371bc1741d1d57457123c0dc0ffec6e25764a278"},
    };
    size_t starts[8], indices[8], found = 0, total_records = 0, i, j;
    wchar_t *manifest_path = path_join(out_dir, L"manifest.json");
    FILE *manifest_fp;
    ensure_dir(out_dir);
    for (i = 0; i < sizeof(sections) / sizeof(sections[0]); ++i) {
        const uint8_t *hit = find_ascii_bytes(stage2, size, sections[i].hash);
        if (hit) {
            starts[found] = (size_t)(hit - stage2);
            indices[found] = i;
            found++;
        }
    }
    for (i = 0; i < found; ++i) {
        for (j = i + 1; j < found; ++j) {
            if (starts[j] < starts[i]) {
                size_t ts = starts[i], ti = indices[i];
                starts[i] = starts[j]; indices[i] = indices[j];
                starts[j] = ts; indices[j] = ti;
            }
        }
    }
    for (i = 0; i < found; ++i) {
        size_t section_start = starts[i] + 64;
        size_t section_end = (i + 1 < found) ? starts[i + 1] : size;
        size_t pos = section_start;
        size_t probe;
        AnimationRecord *records = NULL;
        size_t record_count = 0, record_cap = 0;
        size_t *range_starts = NULL, *range_ends = NULL;
        size_t range_count = 0, range_cap = 0;
        wchar_t *section_dir;
        if (section_start >= section_end) continue;
        while (pos < section_end && stage2[pos] == 0) pos++;
        while (pos < section_end) {
            AnimationRecord rec;
            if (!parse_animation_at(stage2, size, pos, section_end, &rec)) break;
            if (record_count == record_cap) {
                record_cap = record_cap ? record_cap * 2 : 8;
                records = (AnimationRecord *)xrealloc(records, record_cap * sizeof(AnimationRecord));
            }
            records[record_count++] = rec;
            if (range_count == range_cap) {
                range_cap = range_cap ? range_cap * 2 : 8;
                range_starts = (size_t *)xrealloc(range_starts, range_cap * sizeof(size_t));
                range_ends = (size_t *)xrealloc(range_ends, range_cap * sizeof(size_t));
            }
            range_starts[range_count] = rec.offset;
            range_ends[range_count] = rec.end_offset;
            range_count++;
            pos = rec.end_offset;
        }
        for (probe = section_start; probe + 12 < section_end; ++probe) {
            AnimationRecord rec;
            bool duplicate = false;
            size_t k;
            if (!looks_like_animation_header(stage2, probe, section_end)) continue;
            if (offset_in_ranges(probe, range_starts, range_ends, range_count)) continue;
            if (!parse_animation_at(stage2, size, probe, section_end, &rec)) continue;
            for (k = 0; k < record_count; ++k) {
                if (strcmp(records[k].name, rec.name) == 0) {
                    duplicate = true;
                    break;
                }
            }
            if (duplicate) {
                free_animation_record(&rec);
                continue;
            }
            if (record_count == record_cap) {
                record_cap = record_cap ? record_cap * 2 : 8;
                records = (AnimationRecord *)xrealloc(records, record_cap * sizeof(AnimationRecord));
            }
            records[record_count++] = rec;
        }
        section_dir = utf8_to_wide(sections[indices[i]].name);
        {
            wchar_t *joined = path_join(out_dir, section_dir);
            free(section_dir);
            section_dir = joined;
        }
        ensure_dir(section_dir);
        write_animation_outputs(section_dir, records, record_count, sections[indices[i]].name, section_start, section_end);
        total_records += record_count;
        for (j = 0; j < record_count; ++j) free_animation_record(&records[j]);
        free(records);
        free(range_starts);
        free(range_ends);
        free(section_dir);
    }
    manifest_fp = _wfopen(manifest_path, L"wb");
    if (!manifest_fp) die("failed to open animations manifest");
    fprintf(manifest_fp, "{\n  \"sections\": [");
    for (i = 0; i < found; ++i) {
        if (i) fprintf(manifest_fp, ", ");
        json_write_string(manifest_fp, sections[indices[i]].name);
    }
    fprintf(manifest_fp, "],\n  \"section_count\": %zu,\n  \"animation_count\": %zu\n}\n", found, total_records);
    fclose(manifest_fp);
    free(manifest_path);
    return total_records;
}

static char *swap_side_name(const char *name) {
    const char *pairs[][2] = {{"Left", "Right"}, {"Right", "Left"}, {"left", "right"}, {"right", "left"}}; size_t i;
    for (i = 0; i < sizeof(pairs) / sizeof(pairs[0]); ++i) {
        const char *hit = strstr(name, pairs[i][0]);
        if (hit) {
            Buffer buf; memset(&buf, 0, sizeof(buf));
            buffer_append(&buf, name, (size_t)(hit - name)); buffer_append(&buf, pairs[i][1], strlen(pairs[i][1])); buffer_append(&buf, hit + strlen(pairs[i][0]), strlen(hit + strlen(pairs[i][0]))); buffer_append_u8(&buf, 0);
            return (char *)buf.data;
        }
    }
    return NULL;
}

static bool same_pivot(const Node *a, const Node *b) {
    float pa[3] = {-a->transform[1], a->transform[2], a->transform[3]};
    float pb[3] = {-b->transform[1], b->transform[2], b->transform[3]};
    return fabs(pa[0] - pb[0]) <= 1e-5f && fabs(pa[1] - pb[1]) <= 1e-5f && fabs(pa[2] - pb[2]) <= 1e-5f;
}

static const char *infer_parent_name(const Node *nodes, size_t count, size_t index, char **parents) {
    const Node *node = &nodes[index]; size_t j;
    (void)count;
    if (index == 0) return NULL;
    if (nodes[index - 1].name[0] == 'M' && strcmp(nodes[index - 1].name + 1, node->name) == 0 && same_pivot(&nodes[index - 1], node)) return nodes[index - 1].name;
    if (strstr(node->name, "Locator")) for (j = index; j-- > 0;) if (same_pivot(&nodes[j], node) && !strstr(nodes[j].name, "Locator")) return nodes[j].name;
    for (j = index; j-- > 0;) if (same_pivot(&nodes[j], node)) return nodes[j].name;
    if (node->alias && node->alias[0] && strcmp(node->alias, node->name) != 0 && strcmp(node->alias, "geometry.unknown") != 0) for (j = 0; j < index; ++j) if (strcmp(nodes[j].name, node->alias) == 0) return nodes[j].name;
    {
        size_t len = strlen(node->name), split = len;
        while (split > 0 && isdigit((unsigned char)node->name[split - 1])) split--;
        if (split < len) {
            int num = atoi(node->name + split);
            if (num > 1) {
                char prev_name[128];
                snprintf(prev_name, sizeof(prev_name), "%.*s%d", (int)split, node->name, num - 1);
                for (j = 0; j < index; ++j) if (strcmp(nodes[j].name, prev_name) == 0) return nodes[j].name;
            }
        }
    }
    {
        char *sibling = swap_side_name(node->name);
        if (sibling) {
            for (j = 0; j < index; ++j) if (strcmp(nodes[j].name, sibling) == 0 && parents[j]) { const char *parent = parents[j]; free(sibling); return parent; }
            free(sibling);
        }
    }
    if (node->name[0] == 'M') {
        const char *best_name = NULL; double best_score = 0.0; bool have = false; float pivot[3] = {-node->transform[1], node->transform[2], node->transform[3]};
        for (j = index; j-- > 0;) {
            float cand[3]; double score;
            if (nodes[j].name[0] == 'M' || strstr(nodes[j].name, "Locator")) continue;
            cand[0] = -nodes[j].transform[1]; cand[1] = nodes[j].transform[2]; cand[2] = nodes[j].transform[3];
            score = (cand[0] - pivot[0]) * (cand[0] - pivot[0]) + (cand[1] - pivot[1]) * (cand[1] - pivot[1]) + (cand[2] - pivot[2]) * (cand[2] - pivot[2]);
            if (strstr(nodes[j].name, "Body") || strstr(nodes[j].name, "Head") || strstr(nodes[j].name, "Hair") || strstr(nodes[j].name, "Hat") || strstr(nodes[j].name, "Arm") || strstr(nodes[j].name, "Leg") || strstr(nodes[j].name, "Root")) score *= 0.8;
            if (!have || score < best_score) { have = true; best_score = score; best_name = nodes[j].name; }
        }
        if (best_name) return best_name;
    }
    for (j = index; j-- > 0;) if (!strstr(nodes[j].name, "Locator")) return nodes[j].name;
    return nodes[index - 1].name;
}

static void write_geometry_json(const Node *nodes, size_t node_count, const wchar_t *path, const char *identifier) {
    FILE *fp = _wfopen(path, L"wb"); char **parents; size_t i;
    if (!fp) die("failed to open geometry json");
    parents = (char **)xcalloc(node_count ? node_count : 1, sizeof(char *));
    fprintf(fp, "{\n  \"format_version\": \"1.12.0\",\n  \"minecraft:geometry\": [\n    {\n      \"description\": {\n        \"identifier\": "); json_write_string(fp, identifier); fprintf(fp, ",\n        \"texture_width\": 128,\n        \"texture_height\": 128,\n        \"visible_bounds_width\": 32,\n        \"visible_bounds_height\": 32,\n        \"visible_bounds_offset\": [0, 16, 0]\n      },\n      \"bones\": [\n");
    for (i = 0; i < node_count; ++i) {
        const char *parent = infer_parent_name(nodes, node_count, i, parents); float px = -nodes[i].transform[1], py = nodes[i].transform[2], pz = nodes[i].transform[3]; float rx = -nodes[i].transform[4] * (180.0f / 3.14159265358979323846f), ry = -nodes[i].transform[5] * (180.0f / 3.14159265358979323846f), rz = nodes[i].transform[6] * (180.0f / 3.14159265358979323846f); size_t cube_idx;
        parents[i] = parent ? dup_str(parent) : NULL;
        fprintf(fp, "        {\n          \"name\": "); json_write_string(fp, nodes[i].name); fprintf(fp, ",\n          \"pivot\": [%.6f, %.6f, %.6f]", px, py, pz);
        if (parent) { fprintf(fp, ",\n          \"parent\": "); json_write_string(fp, parent); }
        if (fabs(rx) > 1e-4f || fabs(ry) > 1e-4f || fabs(rz) > 1e-4f) fprintf(fp, ",\n          \"rotation\": [%.6f, %.6f, %.6f]", rx, ry, rz);
        if (nodes[i].cube_count > 0) {
            fprintf(fp, ",\n          \"cubes\": [\n");
            for (cube_idx = 0; cube_idx < nodes[i].cube_count; ++cube_idx) {
                float mins[3], maxs[3];
                cube_bounds(&nodes[i].cubes[cube_idx], mins, maxs);
                fprintf(fp, "            {\n              \"origin\": [%.6f, %.6f, %.6f],\n              \"size\": [%.6f, %.6f, %.6f]\n            }%s\n", mins[0], mins[1], mins[2], maxs[0] - mins[0], maxs[1] - mins[1], maxs[2] - mins[2], cube_idx + 1 < nodes[i].cube_count ? "," : "");
            }
            fprintf(fp, "          ]\n        }");
        } else fprintf(fp, "\n        }");
        fprintf(fp, "%s\n", i + 1 < node_count ? "," : "");
    }
    fprintf(fp, "      ]\n    }\n  ],\n  \"_analysis\": {\n    \"note\": \"Recovered approximate geometry JSON synthesized from parsed stage2 nodes. OBJ and bbmodel remain the most faithful exports.\"\n  }\n}\n");
    fclose(fp); for (i = 0; i < node_count; ++i) free(parents[i]); free(parents);
}

static void base64_encode(const uint8_t *data, size_t len, Buffer *out) {
    static const char tbl[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/"; size_t i;
    for (i = 0; i < len; i += 3) {
        uint32_t chunk = (uint32_t)data[i] << 16; int rem = (int)(len - i);
        chunk |= rem > 1 ? (uint32_t)data[i + 1] << 8 : 0; chunk |= rem > 2 ? (uint32_t)data[i + 2] : 0;
        buffer_append_u8(out, (uint8_t)tbl[(chunk >> 18) & 63]); buffer_append_u8(out, (uint8_t)tbl[(chunk >> 12) & 63]); buffer_append_u8(out, rem > 1 ? (uint8_t)tbl[(chunk >> 6) & 63] : (uint8_t)'='); buffer_append_u8(out, rem > 2 ? (uint8_t)tbl[chunk & 63] : (uint8_t)'=');
    }
}

static void make_uuid_string(const char *name, char out[37]) {
    uint64_t h1 = 1469598103934665603ull, h2 = 1099511628211ull; size_t i;
    for (i = 0; name[i]; ++i) { h1 ^= (unsigned char)name[i]; h1 *= 1099511628211ull; h2 ^= (unsigned char)name[i] + (unsigned char)(i * 13); h2 *= 1469598103934665603ull; }
    snprintf(out, 37, "%08x-%04x-%04x-%04x-%012llx", (unsigned)(h1 >> 32), (unsigned)((h1 >> 16) & 0xffff), (unsigned)(h1 & 0xffff), (unsigned)((h2 >> 48) & 0xffff), (unsigned long long)(h2 & 0xffffffffffffull));
}

static void write_bbmodel(const Node *nodes, size_t node_count, const wchar_t *texture_path, const wchar_t *out_path, const char *model_tag, const char *identifier) {
    FILE *fp; Buffer texture_bytes, base64; int tex_w = 128, tex_h = 128; char **parents, *texture_name_utf8 = NULL; wchar_t *fname_w; const wchar_t *slash; size_t i;
    parse_png_size(texture_path, &tex_w, &tex_h);
    texture_bytes = read_all_file(texture_path); memset(&base64, 0, sizeof(base64)); base64_encode(texture_bytes.data, texture_bytes.size, &base64); buffer_append_u8(&base64, 0); buffer_free(&texture_bytes);
    fp = _wfopen(out_path, L"wb"); if (!fp) die("failed to open bbmodel");
    parents = (char **)xcalloc(node_count ? node_count : 1, sizeof(char *));
    fname_w = dup_wstr(texture_path); slash = wcsrchr(fname_w, L'\\'); if (!slash) slash = wcsrchr(fname_w, L'/'); texture_name_utf8 = (char *)malloc(1024); WideCharToMultiByte(CP_UTF8, 0, slash ? slash + 1 : fname_w, -1, texture_name_utf8, 1024, NULL, NULL);
    fprintf(fp, "{\n  \"meta\": {\n    \"format_version\": \"5.0\",\n    \"model_format\": \"free\",\n    \"box_uv\": false\n  },\n  \"name\": "); json_write_string(fp, identifier); fprintf(fp, ",\n  \"resolution\": {\n    \"width\": %d,\n    \"height\": %d\n  },\n  \"textures\": [\n    {\n      \"uuid\": ", tex_w, tex_h);
    { char uuid[37]; make_uuid_string(model_tag, uuid); json_write_string(fp, uuid); }
    fprintf(fp, ",\n      \"name\": "); json_write_string(fp, texture_name_utf8); fprintf(fp, ",\n      \"width\": %d,\n      \"height\": %d,\n      \"uv_width\": %d,\n      \"uv_height\": %d,\n      \"mode\": \"bitmap\",\n      \"particle\": false,\n      \"use_as_default\": true,\n      \"saved\": true,\n      \"visible\": true,\n      \"internal\": true,\n      \"source\": ", tex_w, tex_h, tex_w, tex_h);
    { Buffer data_url; memset(&data_url, 0, sizeof(data_url)); buffer_append(&data_url, "data:image/png;base64,", 22); buffer_append(&data_url, base64.data, strlen((char *)base64.data)); buffer_append_u8(&data_url, 0); json_write_string(fp, (char *)data_url.data); buffer_free(&data_url); }
    fprintf(fp, "\n    }\n  ],\n  \"elements\": [\n");
    {
        bool first_element = true;
        for (i = 0; i < node_count; ++i) {
            size_t cube_idx, face_idx, vertex_counter = 0, face_counter = 0;
            char mesh_id[256], mesh_uuid[37];
            if (nodes[i].cube_count == 0) continue;
            if (!first_element) fprintf(fp, ",\n"); first_element = false;
            snprintf(mesh_id, sizeof(mesh_id), "%s:mesh:%s", model_tag, nodes[i].name); make_uuid_string(mesh_id, mesh_uuid);
            fprintf(fp, "    {\n      \"uuid\": "); json_write_string(fp, mesh_uuid); fprintf(fp, ",\n      \"type\": \"mesh\",\n      \"name\": ");
            { char mesh_name[192]; snprintf(mesh_name, sizeof(mesh_name), "%s_mesh", nodes[i].name); json_write_string(fp, mesh_name); }
            fprintf(fp, ",\n      \"origin\": [0, 0, 0],\n      \"rotation\": [0, 0, 0],\n      \"shading\": \"flat\",\n      \"export\": true,\n      \"visibility\": true,\n      \"vertices\": {\n");
            {
                bool first_vertex = true;
                for (cube_idx = 0; cube_idx < nodes[i].cube_count; ++cube_idx) for (face_idx = 0; face_idx < nodes[i].cubes[cube_idx].face_count; ++face_idx) {
                    size_t v;
                    for (v = 0; v < 4; ++v) {
                        float vx, vy, vz; char vkey[32];
                        if (!first_vertex) fprintf(fp, ",\n"); first_vertex = false;
                        stage2_to_model_vertex(nodes[i].cubes[cube_idx].faces[face_idx].verts[v][0], nodes[i].cubes[cube_idx].faces[face_idx].verts[v][1], nodes[i].cubes[cube_idx].faces[face_idx].verts[v][2], &vx, &vy, &vz);
                        snprintf(vkey, sizeof(vkey), "v%zu", vertex_counter++);
                        fprintf(fp, "        "); json_write_string(fp, vkey); fprintf(fp, ": [%.6f, %.6f, %.6f]", vx, vy, vz);
                    }
                }
                if (!first_vertex) fprintf(fp, "\n");
            }
            fprintf(fp, "      },\n      \"faces\": {\n");
            {
                bool first_face = true; size_t vertex_base = 0;
                for (cube_idx = 0; cube_idx < nodes[i].cube_count; ++cube_idx) for (face_idx = 0; face_idx < nodes[i].cubes[cube_idx].face_count; ++face_idx) {
                    char fkey[32]; size_t v;
                    if (!first_face) fprintf(fp, ",\n"); first_face = false;
                    snprintf(fkey, sizeof(fkey), "f%zu", face_counter++);
                    fprintf(fp, "        "); json_write_string(fp, fkey); fprintf(fp, ": {\n          \"texture\": 0,\n          \"vertices\": [");
                    for (v = 0; v < 4; ++v) { char vkey[32]; snprintf(vkey, sizeof(vkey), "v%zu", vertex_base + (3 - v)); json_write_string(fp, vkey); if (v + 1 < 4) fprintf(fp, ", "); }
                    fprintf(fp, "],\n          \"uv\": {\n");
                    for (v = 0; v < 4; ++v) {
                        char vkey[32]; float *vert = nodes[i].cubes[cube_idx].faces[face_idx].verts[v];
                        fprintf(fp, "            "); snprintf(vkey, sizeof(vkey), "v%zu", vertex_base + v); json_write_string(fp, vkey); fprintf(fp, ": [%.6f, %.6f]%s\n", vert[3] * tex_w, vert[4] * tex_h, v + 1 < 4 ? "," : "");
                    }
                    fprintf(fp, "          }\n        }"); vertex_base += 4;
                }
                if (!first_face) fprintf(fp, "\n");
            }
            fprintf(fp, "      }\n    }");
        }
        fprintf(fp, "\n  ],\n  \"groups\": [\n");
    }
    for (i = 0; i < node_count; ++i) {
        char gid_seed[256], gid[37]; const char *parent = infer_parent_name(nodes, node_count, i, parents);
        snprintf(gid_seed, sizeof(gid_seed), "%s:group:%s", model_tag, nodes[i].name); make_uuid_string(gid_seed, gid); parents[i] = parent ? dup_str(parent) : NULL;
        fprintf(fp, "    {\n      \"uuid\": "); json_write_string(fp, gid); fprintf(fp, ",\n      \"name\": "); json_write_string(fp, nodes[i].name); fprintf(fp, ",\n      \"origin\": [0, 0, 0],\n      \"rotation\": [0, 0, 0],\n      \"export\": true,\n      \"visibility\": true,\n      \"isOpen\": true,\n      \"color\": 0\n    }%s\n", i + 1 < node_count ? "," : "");
    }
    fprintf(fp, "  ],\n  \"outliner\": [\n");
    {
        bool first_root = true;
        for (i = 0; i < node_count; ++i) {
            size_t j;
            if (parents[i]) continue;
            if (!first_root) fprintf(fp, ",\n"); first_root = false;
            fprintf(fp, "    {\n      \"uuid\": ");
            { char gid_seed[256], gid[37]; snprintf(gid_seed, sizeof(gid_seed), "%s:group:%s", model_tag, nodes[i].name); make_uuid_string(gid_seed, gid); json_write_string(fp, gid); }
            fprintf(fp, ",\n      \"isOpen\": true,\n      \"children\": [");
            {
                bool first_child = true;
                if (nodes[i].cube_count > 0) { char mesh_seed[256], mesh_uuid[37]; snprintf(mesh_seed, sizeof(mesh_seed), "%s:mesh:%s", model_tag, nodes[i].name); make_uuid_string(mesh_seed, mesh_uuid); json_write_string(fp, mesh_uuid); first_child = false; }
                for (j = 0; j < node_count; ++j) if (parents[j] && strcmp(parents[j], nodes[i].name) == 0) {
                    char gid_seed[256], gid[37]; if (!first_child) fprintf(fp, ", "); snprintf(gid_seed, sizeof(gid_seed), "%s:group:%s", model_tag, nodes[j].name); make_uuid_string(gid_seed, gid); fprintf(fp, "{\"uuid\": "); json_write_string(fp, gid); fprintf(fp, ", \"isOpen\": true, \"children\": []}"); first_child = false;
                }
            }
            fprintf(fp, "]\n    }");
        }
        fprintf(fp, "\n  ]\n}\n");
    }
    fclose(fp); free(texture_name_utf8); free(fname_w); for (i = 0; i < node_count; ++i) free(parents[i]); free(parents); buffer_free(&base64);
}

static void free_resources(ResourceRecord *items, size_t count) { size_t i; for (i = 0; i < count; ++i) { free(items[i].name); free(items[i].sha256); free(items[i].rel_path); free(items[i].mode); } free(items); }
static void free_nodes(Node *nodes, size_t count) { size_t i; for (i = 0; i < count; ++i) free_node(&nodes[i]); free(nodes); }
static void parse_available_lang_records(const uint8_t *stage2, size_t size, LangRecord **out_langs, size_t *out_count) {
    LangRecord *langs = NULL; size_t lang_count = 0, lang_cap = 0, i;
    for (i = 0; i + 70 < size; ++i) {
        if (!(islower(stage2[i]) && islower(stage2[i + 1]) && stage2[i + 2] == '_' && islower(stage2[i + 3]) && islower(stage2[i + 4]) && stage2[i + 5] == '@' && is_hex64_at(stage2, size, i + 6))) continue;
        {
            char lang_name[6]; size_t pos = i + 70, j; uint32_t count; bool exists = false;
            memcpy(lang_name, stage2 + i, 5); lang_name[5] = 0;
            for (j = 0; j < lang_count; ++j) if (strcmp(langs[j].name, lang_name) == 0) { exists = true; break; }
            if (exists || !read_varint(stage2, size, &pos, &count)) continue;
            if (lang_count == lang_cap) { lang_cap = lang_cap ? lang_cap * 2 : 8; langs = (LangRecord *)xrealloc(langs, lang_cap * sizeof(LangRecord)); }
            memset(&langs[lang_count], 0, sizeof(LangRecord)); langs[lang_count].name = dup_str(lang_name);
            for (j = 0; j < count; ++j) {
                char *key = read_varstr_dup(stage2, size, &pos), *value = read_varstr_dup(stage2, size, &pos);
                if (!key || !value) { free(key); free(value); break; }
                if (langs[lang_count].count == langs[lang_count].cap) { langs[lang_count].cap = langs[lang_count].cap ? langs[lang_count].cap * 2 : 16; langs[lang_count].items = (KeyValue *)xrealloc(langs[lang_count].items, langs[lang_count].cap * sizeof(KeyValue)); }
                langs[lang_count].items[langs[lang_count].count].key = key; langs[lang_count].items[langs[lang_count].count].value = value; langs[lang_count].count++;
            }
            lang_count++; i += 69;
        }
    }
    *out_langs = langs; *out_count = lang_count;
}

static void free_langs(LangRecord *langs, size_t count) { size_t i, j; for (i = 0; i < count; ++i) { free(langs[i].name); for (j = 0; j < langs[i].count; ++j) { free(langs[i].items[j].key); free(langs[i].items[j].value); } free(langs[i].items); } free(langs); }
static LangRecord *find_lang(LangRecord *langs, size_t count, const char *name) { size_t i; for (i = 0; i < count; ++i) if (strcmp(langs[i].name, name) == 0) return &langs[i]; return NULL; }

static bool extract_direct_png_marker(const uint8_t *stage2, size_t size, const char *marker, Buffer *out) {
    size_t marker_len = strlen(marker);
    size_t start;
    for (start = 0; start + marker_len < size; ++start) {
        size_t pos = start + marker_len;
        uint32_t payload_size;
        size_t available;
        if (memcmp(stage2 + start, marker, marker_len) != 0) continue;
        if (!read_varint(stage2, size, &pos, &payload_size) || pos >= size) continue;
        available = size - pos;
        if (payload_size > available) payload_size = (uint32_t)available;
        if (payload_size < 8 || memcmp(stage2 + pos, "\x89PNG\r\n\x1a\n", 8) != 0) continue;
        memset(out, 0, sizeof(*out));
        buffer_append(out, stage2 + pos, payload_size);
        return true;
    }
    return false;
}

static bool parse_animation_controller_to_json(const uint8_t *stage2, size_t size, char **record_name_out, Buffer *json_out) {
    size_t pos;
    char *record_name;
    size_t i;
    for (i = 0; i + 80 < size; ++i) {
        size_t start = i;
        size_t len = 0;
        uint32_t controller_count;
        Buffer json;
        if (!(isalnum(stage2[i]) || stage2[i] == '_')) continue;
        while (start + len < size && len < 80) {
            uint8_t ch = stage2[start + len];
            if (!(isalnum(ch) || ch == '_' || ch == '.' || ch == ':' || ch == '-')) break;
            len++;
        }
        if (len <= strlen(".animation_controllers")) continue;
        if (memcmp(stage2 + start + len - strlen(".animation_controllers"), ".animation_controllers", strlen(".animation_controllers")) != 0) continue;
        if (start + len >= size || stage2[start + len] != '@' || !is_hex64_at(stage2, size, start + len + 1)) continue;
        record_name = (char *)xmalloc(len + 1);
        memcpy(record_name, stage2 + start, len);
        record_name[len] = 0;
        pos = start + len + 65;
        if (!read_varint(stage2, size, &pos, &controller_count)) {
            free(record_name);
            continue;
        }
        memset(&json, 0, sizeof(json));
        buffer_append(&json, "{\n  \"format_version\": \"1.19.0\",\n  \"animation_controllers\": {\n", 61);
        {
            uint32_t cidx;
            bool ok = true;
            for (cidx = 0; cidx < controller_count; ++cidx) {
                char *controller_name = read_varstr_dup(stage2, size, &pos);
                char *initial_state = read_varstr_dup(stage2, size, &pos);
                uint32_t state_count;
                uint32_t sidx;
                if (!controller_name || !initial_state || !read_varint(stage2, size, &pos, &state_count)) {
                    free(controller_name);
                    free(initial_state);
                    ok = false;
                    break;
                }
                buffer_append(&json, "    ", 4);
                {
                    FILE *tmp = tmpfile();
                    if (!tmp) die("tmpfile failed");
                    json_write_string(tmp, controller_name);
                    fflush(tmp);
                    {
                        long sz;
                        Buffer tmpbuf;
                        memset(&tmpbuf, 0, sizeof(tmpbuf));
                        fseek(tmp, 0, SEEK_END);
                        sz = ftell(tmp);
                        fseek(tmp, 0, SEEK_SET);
                        buffer_reserve(&tmpbuf, (size_t)sz + 1);
                        fread(tmpbuf.data, 1, (size_t)sz, tmp);
                        tmpbuf.size = (size_t)sz;
                        buffer_append(&json, tmpbuf.data, tmpbuf.size);
                        buffer_free(&tmpbuf);
                    }
                    fclose(tmp);
                }
                buffer_append(&json, ": {\n      \"initial_state\": ", 27);
                {
                    FILE *tmp = tmpfile();
                    long sz;
                    Buffer tmpbuf;
                    if (!tmp) die("tmpfile failed");
                    json_write_string(tmp, initial_state);
                    fflush(tmp);
                    memset(&tmpbuf, 0, sizeof(tmpbuf));
                    fseek(tmp, 0, SEEK_END);
                    sz = ftell(tmp);
                    fseek(tmp, 0, SEEK_SET);
                    buffer_reserve(&tmpbuf, (size_t)sz + 1);
                    fread(tmpbuf.data, 1, (size_t)sz, tmp);
                    tmpbuf.size = (size_t)sz;
                    buffer_append(&json, tmpbuf.data, tmpbuf.size);
                    buffer_free(&tmpbuf);
                    fclose(tmp);
                }
                buffer_append(&json, ",\n      \"states\": {\n", 21);
                for (sidx = 0; sidx < state_count; ++sidx) {
                    char *state_name = read_varstr_dup(stage2, size, &pos);
                    uint32_t animation_count, particle_count, transition_count, on_entry_count, on_exit_count, has_blend_transition, sound_count, script_count;
                    uint32_t aidx;
                    if (!state_name || !read_varint(stage2, size, &pos, &animation_count)) { free(state_name); ok = false; break; }
                    buffer_append(&json, "        ", 8);
                    {
                        FILE *tmp = tmpfile(); long sz; Buffer tmpbuf; if (!tmp) die("tmpfile failed");
                        json_write_string(tmp, state_name); fflush(tmp); memset(&tmpbuf, 0, sizeof(tmpbuf)); fseek(tmp, 0, SEEK_END); sz = ftell(tmp); fseek(tmp, 0, SEEK_SET); buffer_reserve(&tmpbuf, (size_t)sz + 1); fread(tmpbuf.data, 1, (size_t)sz, tmp); tmpbuf.size = (size_t)sz; buffer_append(&json, tmpbuf.data, tmpbuf.size); buffer_free(&tmpbuf); fclose(tmp);
                    }
                    buffer_append(&json, ": {\n          \"animations\": [", 29);
                    for (aidx = 0; aidx < animation_count; ++aidx) {
                        char *item = read_varstr_dup(stage2, size, &pos);
                        FILE *tmp; long sz; Buffer tmpbuf;
                        if (!item) { ok = false; break; }
                        if (aidx) buffer_append(&json, ", ", 2);
                        tmp = tmpfile(); if (!tmp) die("tmpfile failed");
                        json_write_string(tmp, item); fflush(tmp);
                        memset(&tmpbuf, 0, sizeof(tmpbuf)); fseek(tmp, 0, SEEK_END); sz = ftell(tmp); fseek(tmp, 0, SEEK_SET); buffer_reserve(&tmpbuf, (size_t)sz + 1); fread(tmpbuf.data, 1, (size_t)sz, tmp); tmpbuf.size = (size_t)sz; buffer_append(&json, tmpbuf.data, tmpbuf.size); buffer_free(&tmpbuf); fclose(tmp); free(item);
                    }
                    if (!ok) { free(state_name); break; }
                    buffer_append(&json, "]", 1);
                    if (!read_varint(stage2, size, &pos, &particle_count)) { free(state_name); ok = false; break; }
                    if (particle_count) {
                        uint32_t pidx;
                        buffer_append(&json, ",\n          \"particle_effects\": [", 34);
                        for (pidx = 0; pidx < particle_count; ++pidx) {
                            char *item = read_varstr_dup(stage2, size, &pos);
                            FILE *tmp; long sz; Buffer tmpbuf;
                            if (!item) { ok = false; break; }
                            if (pidx) buffer_append(&json, ", ", 2);
                            tmp = tmpfile(); if (!tmp) die("tmpfile failed");
                            json_write_string(tmp, item); fflush(tmp);
                            memset(&tmpbuf, 0, sizeof(tmpbuf)); fseek(tmp, 0, SEEK_END); sz = ftell(tmp); fseek(tmp, 0, SEEK_SET); buffer_reserve(&tmpbuf, (size_t)sz + 1); fread(tmpbuf.data, 1, (size_t)sz, tmp); tmpbuf.size = (size_t)sz; buffer_append(&json, tmpbuf.data, tmpbuf.size); buffer_free(&tmpbuf); fclose(tmp); free(item);
                        }
                        buffer_append(&json, "]", 1);
                    }
                    if (!ok || !read_varint(stage2, size, &pos, &transition_count)) { free(state_name); ok = false; break; }
                    if (transition_count) {
                        uint32_t tidx;
                        buffer_append(&json, ",\n          \"transitions\": [", 29);
                        for (tidx = 0; tidx < transition_count; ++tidx) {
                            char *target = read_varstr_dup(stage2, size, &pos);
                            char *cond = read_varstr_dup(stage2, size, &pos);
                            FILE *tmp; long sz; Buffer tmpbuf;
                            if (!target || !cond) { free(target); free(cond); ok = false; break; }
                            if (tidx) buffer_append(&json, ", ", 2);
                            buffer_append(&json, "{", 1);
                            tmp = tmpfile(); if (!tmp) die("tmpfile failed");
                            json_write_string(tmp, target); fflush(tmp);
                            memset(&tmpbuf, 0, sizeof(tmpbuf)); fseek(tmp, 0, SEEK_END); sz = ftell(tmp); fseek(tmp, 0, SEEK_SET); buffer_reserve(&tmpbuf, (size_t)sz + 1); fread(tmpbuf.data, 1, (size_t)sz, tmp); tmpbuf.size = (size_t)sz; buffer_append(&json, tmpbuf.data, tmpbuf.size); buffer_free(&tmpbuf); fclose(tmp);
                            buffer_append(&json, ": ", 2);
                            tmp = tmpfile(); if (!tmp) die("tmpfile failed");
                            json_write_string(tmp, cond); fflush(tmp);
                            memset(&tmpbuf, 0, sizeof(tmpbuf)); fseek(tmp, 0, SEEK_END); sz = ftell(tmp); fseek(tmp, 0, SEEK_SET); buffer_reserve(&tmpbuf, (size_t)sz + 1); fread(tmpbuf.data, 1, (size_t)sz, tmp); tmpbuf.size = (size_t)sz; buffer_append(&json, tmpbuf.data, tmpbuf.size); buffer_free(&tmpbuf); fclose(tmp);
                            buffer_append(&json, "}", 1);
                            free(target);
                            free(cond);
                        }
                        buffer_append(&json, "]", 1);
                    }
                    if (!ok || !read_varint(stage2, size, &pos, &on_entry_count)) { free(state_name); ok = false; break; }
                    if (on_entry_count) {
                        uint32_t eidx;
                        buffer_append(&json, ",\n          \"on_entry\": [", 25);
                        for (eidx = 0; eidx < on_entry_count; ++eidx) {
                            char *item = read_varstr_dup(stage2, size, &pos);
                            FILE *tmp; long sz; Buffer tmpbuf;
                            if (!item) { ok = false; break; }
                            if (eidx) buffer_append(&json, ", ", 2);
                            tmp = tmpfile(); if (!tmp) die("tmpfile failed");
                            json_write_string(tmp, item); fflush(tmp);
                            memset(&tmpbuf, 0, sizeof(tmpbuf)); fseek(tmp, 0, SEEK_END); sz = ftell(tmp); fseek(tmp, 0, SEEK_SET); buffer_reserve(&tmpbuf, (size_t)sz + 1); fread(tmpbuf.data, 1, (size_t)sz, tmp); tmpbuf.size = (size_t)sz; buffer_append(&json, tmpbuf.data, tmpbuf.size); buffer_free(&tmpbuf); fclose(tmp); free(item);
                        }
                        buffer_append(&json, "]", 1);
                    }
                    if (!ok || !read_varint(stage2, size, &pos, &on_exit_count)) { free(state_name); ok = false; break; }
                    if (on_exit_count) {
                        uint32_t eidx;
                        buffer_append(&json, ",\n          \"on_exit\": [", 24);
                        for (eidx = 0; eidx < on_exit_count; ++eidx) {
                            char *item = read_varstr_dup(stage2, size, &pos);
                            FILE *tmp; long sz; Buffer tmpbuf;
                            if (!item) { ok = false; break; }
                            if (eidx) buffer_append(&json, ", ", 2);
                            tmp = tmpfile(); if (!tmp) die("tmpfile failed");
                            json_write_string(tmp, item); fflush(tmp);
                            memset(&tmpbuf, 0, sizeof(tmpbuf)); fseek(tmp, 0, SEEK_END); sz = ftell(tmp); fseek(tmp, 0, SEEK_SET); buffer_reserve(&tmpbuf, (size_t)sz + 1); fread(tmpbuf.data, 1, (size_t)sz, tmp); tmpbuf.size = (size_t)sz; buffer_append(&json, tmpbuf.data, tmpbuf.size); buffer_free(&tmpbuf); fclose(tmp); free(item);
                        }
                        buffer_append(&json, "]", 1);
                    }
                    if (!ok || !read_varint(stage2, size, &pos, &has_blend_transition)) { free(state_name); ok = false; break; }
                    if (has_blend_transition) {
                        float blend;
                        if (!anim_read_f32(stage2, size, &pos, &blend)) { free(state_name); ok = false; break; }
                        {
                            char numbuf[64];
                            snprintf(numbuf, sizeof(numbuf), "%.6g", blend);
                            buffer_append(&json, ",\n          \"blend_transition\": ", 33);
                            buffer_append(&json, numbuf, strlen(numbuf));
                        }
                    }
                    if (!ok || !read_varint(stage2, size, &pos, &sound_count)) { free(state_name); ok = false; break; }
                    if (sound_count) {
                        uint32_t sfx;
                        buffer_append(&json, ",\n          \"sound_effects\": [", 31);
                        for (sfx = 0; sfx < sound_count; ++sfx) {
                            char *item = read_varstr_dup(stage2, size, &pos);
                            FILE *tmp; long sz; Buffer tmpbuf;
                            if (!item) { ok = false; break; }
                            if (sfx) buffer_append(&json, ", ", 2);
                            tmp = tmpfile(); if (!tmp) die("tmpfile failed");
                            json_write_string(tmp, item); fflush(tmp);
                            memset(&tmpbuf, 0, sizeof(tmpbuf)); fseek(tmp, 0, SEEK_END); sz = ftell(tmp); fseek(tmp, 0, SEEK_SET); buffer_reserve(&tmpbuf, (size_t)sz + 1); fread(tmpbuf.data, 1, (size_t)sz, tmp); tmpbuf.size = (size_t)sz; buffer_append(&json, tmpbuf.data, tmpbuf.size); buffer_free(&tmpbuf); fclose(tmp); free(item);
                        }
                        buffer_append(&json, "]", 1);
                    }
                    if (!ok || !read_varint(stage2, size, &pos, &script_count)) { free(state_name); ok = false; break; }
                    if (script_count) {
                        uint32_t scidx;
                        buffer_append(&json, ",\n          \"scripts\": [", 25);
                        for (scidx = 0; scidx < script_count; ++scidx) {
                            char *item = read_varstr_dup(stage2, size, &pos);
                            FILE *tmp; long sz; Buffer tmpbuf;
                            if (!item) { ok = false; break; }
                            if (scidx) buffer_append(&json, ", ", 2);
                            tmp = tmpfile(); if (!tmp) die("tmpfile failed");
                            json_write_string(tmp, item); fflush(tmp);
                            memset(&tmpbuf, 0, sizeof(tmpbuf)); fseek(tmp, 0, SEEK_END); sz = ftell(tmp); fseek(tmp, 0, SEEK_SET); buffer_reserve(&tmpbuf, (size_t)sz + 1); fread(tmpbuf.data, 1, (size_t)sz, tmp); tmpbuf.size = (size_t)sz; buffer_append(&json, tmpbuf.data, tmpbuf.size); buffer_free(&tmpbuf); fclose(tmp); free(item);
                        }
                        buffer_append(&json, "]", 1);
                    }
                    buffer_append(&json, "\n        }", 10);
                    if (sidx + 1 < state_count) buffer_append(&json, ",", 1);
                    buffer_append(&json, "\n", 1);
                    free(state_name);
                    if (!ok) break;
                }
                free(controller_name);
                free(initial_state);
                if (!ok) {
                    free(record_name);
                    buffer_free(&json);
                    break;
                }
                buffer_append(&json, "      }\n    }", 12);
                if (cidx + 1 < controller_count) buffer_append(&json, ",", 1);
                buffer_append(&json, "\n", 1);
            }
            if (!ok) continue;
        }
        buffer_append(&json, "  }\n}\n", 6);
        *record_name_out = record_name;
        *json_out = json;
        return true;
    }
    return false;
}

static void write_lang_json(const wchar_t *path, const LangRecord *lang) {
    FILE *fp = _wfopen(path, L"wb"); size_t i;
    if (!fp) die("failed to open lang json");
    fprintf(fp, "{\n");
    for (i = 0; i < (lang ? lang->count : 0); ++i) { fprintf(fp, "  "); json_write_string(fp, lang->items[i].key); fprintf(fp, ": "); json_write_string(fp, lang->items[i].value); fprintf(fp, "%s\n", i + 1 < lang->count ? "," : ""); }
    fprintf(fp, "}\n"); fclose(fp);
}

static void metadata_info_init(MetadataInfo *info) { memset(info, 0, sizeof(*info)); }
static void metadata_info_free(MetadataInfo *info) { free(info->name); free(info->license_name); free(info->home); free(info->donate); free(info->tips); }

static char *trim_dup(const char *src) {
    const char *start = src, *end = src + strlen(src); char *out;
    while (*start && isspace((unsigned char)*start)) start++; while (end > start && isspace((unsigned char)end[-1])) end--;
    out = (char *)xmalloc((size_t)(end - start) + 1); memcpy(out, start, (size_t)(end - start)); out[end - start] = 0; return out;
}

static void parse_outer_metadata_text(const char *text, MetadataInfo *info) {
    char *copy = dup_str(text), *line = strtok(copy, "\r\n"); enum { SEC_NONE, SEC_META, SEC_TIPS } sec = SEC_NONE; Buffer tips; memset(&tips, 0, sizeof(tips));
    while (line) {
        char *trim = trim_dup(line);
        if (strstr(trim, "[ Metadata ]")) sec = SEC_META;
        else if (strstr(trim, "[ Tips ]")) sec = SEC_TIPS;
        else if (trim[0] == '<') {
            char *end = strchr(trim, '>');
            if (end) {
                *end = 0;
                if (sec == SEC_META) {
                    char *key = trim + 1, *value = trim_dup(end + 1);
                    if (strcmp(key, "name") == 0) { free(info->name); info->name = value; }
                    else if (strcmp(key, "license") == 0) { free(info->license_name); info->license_name = value; }
                    else if (strcmp(key, "free") == 0) { info->free_flag = _stricmp(value, "true") == 0; info->has_free_flag = true; free(value); }
                    else if (strcmp(key, "link-home") == 0) { free(info->home); info->home = value; }
                    else if (strcmp(key, "link-donate") == 0) { free(info->donate); info->donate = value; }
                    else free(value);
                }
            }
        } else if (sec == SEC_TIPS && trim[0]) {
            if (tips.size) buffer_append(&tips, "\n", 1);
            buffer_append(&tips, trim, strlen(trim));
        }
        free(trim); line = strtok(NULL, "\r\n");
    }
    if (tips.size) { buffer_append_u8(&tips, 0); info->tips = (char *)tips.data; }
    free(copy);
}

static void write_metadata_recovered(const wchar_t *path, const MetadataInfo *info) {
    FILE *fp = _wfopen(path, L"wb");
    if (!fp) die("failed to open metadata json");
    fprintf(fp, "{\n  \"metadata\": {\n    \"name\": "); json_write_string(fp, info->name ? info->name : ""); fprintf(fp, ",\n    \"license\": "); json_write_string(fp, info->license_name ? info->license_name : ""); fprintf(fp, ",\n    \"free\": %s", info->has_free_flag ? (info->free_flag ? "true" : "false") : "true");
    if (info->home || info->donate || info->tips) {
        fprintf(fp, ",\n    \"link\": {\n      \"home\": "); json_write_string(fp, info->home ? info->home : ""); fprintf(fp, ",\n      \"donate\": "); json_write_string(fp, info->donate ? info->donate : ""); fprintf(fp, "\n    },\n    \"tips\": "); json_write_string(fp, info->tips ? info->tips : ""); fprintf(fp, "\n  }\n}\n");
    } else fprintf(fp, "\n  }\n}\n");
    fclose(fp);
}

static const ResourceRecord *pick_texture_resource(const ResourceRecord *records, size_t count) {
    size_t i; for (i = 0; i < count; ++i) if (_stricmp(records[i].name, "skin") == 0 && strstr(records[i].rel_path, ".png")) return &records[i];
    for (i = 0; i < count; ++i) if (strstr(records[i].rel_path, ".png")) return &records[i];
    return NULL;
}

static void write_restore_manifest(const wchar_t *path, size_t stage2_size, const ResourceRecord *resources, size_t resource_count, const ModelResolution *models, const ObjStats *main_stats, const ObjStats *arm_stats) {
    FILE *fp = _wfopen(path, L"wb"); size_t i;
    if (!fp) die("failed to open restore manifest");
    fprintf(fp, "{\n  \"stage2_size\": %zu,\n  \"resource_count\": %zu,\n  \"resources\": [\n", stage2_size, resource_count);
    for (i = 0; i < resource_count; ++i) {
        fprintf(fp, "    {\n      \"name\": "); json_write_string(fp, resources[i].name); fprintf(fp, ",\n      \"sha256\": "); json_write_string(fp, resources[i].sha256 ? resources[i].sha256 : ""); fprintf(fp, ",\n      \"offset\": %zu,\n      \"size\": %zu,\n      \"path\": ", resources[i].offset, resources[i].size); json_write_string(fp, resources[i].rel_path); fprintf(fp, ",\n      \"resource_mode\": "); json_write_string(fp, resources[i].mode ? resources[i].mode : ""); fprintf(fp, "\n    }%s\n", i + 1 < resource_count ? "," : "");
    }
    fprintf(fp, "  ],\n  \"model_ranges\": {\n    \"main\": {\n      \"hash_offset\": %zu,\n      \"node_scan_start\": %zu,\n      \"mode\": ", models->main_hash_offset, models->main_node_scan_start); json_write_string(fp, models->main_mode); fprintf(fp, ",\n      \"node_count\": %zu,\n      \"obj\": \"restored/meshes/player_main.obj\",\n      \"json\": \"restored/main.json\",\n      \"stats\": {\n        \"nodes_with_geometry\": %zu,\n        \"quads\": %zu,\n        \"vertices_written\": %zu,\n        \"texcoords_written\": %zu,\n        \"normals_written\": %zu,\n        \"face_vertices_written\": %zu\n      }\n    },\n    \"arm\": {\n      \"hash_offset\": %zu,\n      \"node_scan_start\": %zu,\n      \"mode\": ", models->main_count, main_stats->nodes_with_geometry, main_stats->quads, main_stats->vertices_written, main_stats->texcoords_written, main_stats->normals_written, main_stats->face_vertices_written, models->arm_hash_offset, models->arm_node_scan_start); json_write_string(fp, models->arm_mode); fprintf(fp, ",\n      \"node_count\": %zu,\n      \"obj\": \"restored/meshes/player_arm.obj\",\n      \"json\": \"restored/arm.json\",\n      \"stats\": {\n        \"nodes_with_geometry\": %zu,\n        \"quads\": %zu,\n        \"vertices_written\": %zu,\n        \"texcoords_written\": %zu,\n        \"normals_written\": %zu,\n        \"face_vertices_written\": %zu\n      }\n    }\n  },\n  \"detected_model_candidates\": []\n}\n", models->arm_count, arm_stats->nodes_with_geometry, arm_stats->quads, arm_stats->vertices_written, arm_stats->texcoords_written, arm_stats->normals_written, arm_stats->face_vertices_written);
    fclose(fp);
}

static void write_pack_ysm_json(const wchar_t *path, const MetadataInfo *meta, bool have_skin, bool have_main_mesh, bool have_arm_mesh, bool have_animations, bool have_controller, bool have_gui_fg, bool have_gui_bg) {
    FILE *fp = _wfopen(path, L"wb");
    if (!fp) die("failed to open recovered ysm json");
    fprintf(fp, "{\n  \"spec\": 2,\n  \"metadata\": {\n    \"name\": "); json_write_string(fp, meta->name ? meta->name : ""); fprintf(fp, ",\n    \"license\": "); json_write_string(fp, meta->license_name ? meta->license_name : ""); fprintf(fp, ",\n    \"free\": %s\n  },\n  \"properties\": {\n    \"preview_animation\": \"gui\",\n    \"default_texture\": \"skin\",\n    \"free\": %s", meta->has_free_flag ? (meta->free_flag ? "true" : "false") : "true", meta->has_free_flag ? (meta->free_flag ? "true" : "false") : "true");
    if (have_gui_fg) fprintf(fp, ",\n    \"gui_foreground\": \"textures/gui/foreground.png\"");
    if (have_gui_bg) fprintf(fp, ",\n    \"gui_background\": \"textures/gui/background.png\"");
    fprintf(fp, "\n  },\n  \"files\": {\n    \"player\": {\n      \"model\": {\n        \"main\": \"main.json\",\n        \"arm\": \"arm.json\"\n      }");
    if (have_skin) fprintf(fp, ",\n      \"texture\": [\"textures/skin.png\"]");
    if (have_animations) fprintf(fp, ",\n      \"animation\": {\n        \"main\": \"animations/main.animation.json\",\n        \"arm\": \"animations/arm.animation.json\",\n        \"extra\": \"animations/extra.animation.json\",\n        \"tac\": \"animations/tac.animation.json\",\n        \"carryon\": \"animations/carryon.animation.json\",\n        \"tlm\": \"animations/tlm.animation.json\",\n        \"fp_arm\": \"animations/fp.arm.animation.json\",\n        \"iss\": \"animations/iss.animation.json\"\n      }");
    if (have_controller) fprintf(fp, ",\n      \"animation_controllers\": [\"controller/main.animation_controllers.json\"]");
    fprintf(fp, "\n    },\n    \"sound_path\": \"sounds\"\n  },\n  \"_analysis\": {\n    \"note\": \"Recovered C-side bundle. Mesh bbmodel/OBJ outputs are the primary geometry recovery artifacts.\",\n    \"obj_model\": {\n      \"main\": \"meshes/player_main.obj\",\n      \"arm\": \"meshes/player_arm.obj\"\n    }");
    if (have_main_mesh || have_arm_mesh) {
        fprintf(fp, ",\n    \"bbmodel\": {"); if (have_main_mesh) { fprintf(fp, "\n      \"main\": \"main_mesh.bbmodel\""); if (have_arm_mesh) fprintf(fp, ","); } if (have_arm_mesh) fprintf(fp, "\n      \"arm\": \"arm_mesh.bbmodel\""); fprintf(fp, "\n    }");
    }
    fprintf(fp, "\n  }\n}\n"); fclose(fp);
}

static void write_pack_manifest(const wchar_t *path, const char **warnings, size_t warning_count, bool have_main_mesh, bool have_arm_mesh, bool have_animations, const char *controller_record_name, bool have_controller, bool have_gui_fg, bool have_gui_bg, LangRecord *langs, size_t lang_count) {
    FILE *fp = _wfopen(path, L"wb"); size_t i;
    if (!fp) die("failed to open pack manifest");
    fprintf(fp, "{\n  \"languages\": {\n    \"en_us\": \"pack_recovered/lang/en_us.json\",\n    \"zh_cn\": \"pack_recovered/lang/zh_cn.json\"\n  },\n  \"available_languages\": [");
    for (i = 0; i < lang_count; ++i) {
        if (i) fprintf(fp, ", ");
        json_write_string(fp, langs[i].name);
    }
    fprintf(fp, "],\n  \"controller_record_name\": ");
    if (controller_record_name) json_write_string(fp, controller_record_name); else fprintf(fp, "null");
    fprintf(fp, ",\n  \"controller\": ");
    if (have_controller) json_write_string(fp, "pack_recovered/controller/main.animation_controllers.json"); else fprintf(fp, "null");
    fprintf(fp, ",\n  \"gui_textures\": {\n    \"foreground\": ");
    if (have_gui_fg) json_write_string(fp, "pack_recovered/textures/gui/foreground.png"); else fprintf(fp, "null");
    fprintf(fp, ",\n    \"background\": ");
    if (have_gui_bg) json_write_string(fp, "pack_recovered/textures/gui/background.png"); else fprintf(fp, "null");
    fprintf(fp, "\n  },\n  \"animations\": ");
    if (have_animations) json_write_string(fp, "pack_recovered/animations/manifest.json"); else fprintf(fp, "null");
    fprintf(fp, ",\n  \"metadata\": \"pack_recovered/metadata.recovered.json\",\n  \"recovered_ysm_json\": \"pack_recovered/ysm.recovered.json\",\n  \"recovered_models\": {\n    \"main_json\": \"pack_recovered/main.json\",\n    \"arm_json\": \"pack_recovered/arm.json\",\n    \"main_obj\": \"pack_recovered/meshes/player_main.obj\",\n    \"arm_obj\": \"pack_recovered/meshes/player_arm.obj\"\n  },\n  \"bbmodel\": {\n    \"main\": "); if (have_main_mesh) json_write_string(fp, "pack_recovered/main_mesh.bbmodel"); else fprintf(fp, "null"); fprintf(fp, ",\n    \"arm\": "); if (have_arm_mesh) json_write_string(fp, "pack_recovered/arm_mesh.bbmodel"); else fprintf(fp, "null"); fprintf(fp, "\n  },\n  \"readme\": \"pack_recovered/BLOCKBENCH_IMPORT.txt\",\n  \"warnings\": [\n");
    for (i = 0; i < warning_count; ++i) { fprintf(fp, "    "); json_write_string(fp, warnings[i]); fprintf(fp, "%s\n", i + 1 < warning_count ? "," : ""); }
    fprintf(fp, "  ]\n}\n"); fclose(fp);
}

static void write_text_file_utf8(const wchar_t *path, const char *text) { write_all_file(path, text, strlen(text)); }

int wmain(int argc, wchar_t **argv) {
    wchar_t *root_dir, *stage2_path, *metadata_path, *restored_dir, *pack_dir, *mesh_dir, *resources_dir, *lang_dir, *sounds_dir, *textures_dir, *meshes_out_dir, *animations_dir, *pack_animations_dir, *controller_dir;
    Buffer stage2, metadata_text; ResourceRecord *resources = NULL; size_t resource_count = 0, resource_cap = 0; const ResourceRecord *texture_record; wchar_t *skin_src = NULL, *skin_mesh = NULL, *skin_pack = NULL; ModelResolution models; ObjStats main_stats, arm_stats; MetadataInfo meta; LangRecord *langs = NULL; size_t lang_count = 0; const char *warnings[6]; size_t warning_count = 0; size_t animation_count = 0; bool have_controller = false, have_gui_fg = false, have_gui_bg = false; char *controller_record_name = NULL; Buffer controller_json, gui_fg_png, gui_bg_png;
    if (argc != 2) { write_wide_streamf(stderr, L"usage: ysm-post-c <decoder-output-dir>\n"); return 1; }
    memset(&controller_json, 0, sizeof(controller_json));
    memset(&gui_fg_png, 0, sizeof(gui_fg_png));
    memset(&gui_bg_png, 0, sizeof(gui_bg_png));
    root_dir = argv[1]; stage2_path = path_join(root_dir, L"stage2_stream.bin"); metadata_path = path_join(root_dir, L"metadata.txt"); restored_dir = path_join(root_dir, L"restored"); pack_dir = path_join(root_dir, L"pack_recovered"); mesh_dir = path_join(restored_dir, L"meshes"); resources_dir = path_join(restored_dir, L"resources"); animations_dir = path_join(restored_dir, L"animations"); lang_dir = path_join(pack_dir, L"lang"); sounds_dir = path_join(pack_dir, L"sounds"); textures_dir = path_join(pack_dir, L"textures"); meshes_out_dir = path_join(pack_dir, L"meshes"); pack_animations_dir = path_join(pack_dir, L"animations"); controller_dir = path_join(pack_dir, L"controller");
    ensure_dir(restored_dir); ensure_dir(mesh_dir); ensure_dir(resources_dir); ensure_dir(animations_dir); ensure_dir(pack_dir); ensure_dir(lang_dir); ensure_dir(sounds_dir); ensure_dir(textures_dir); ensure_dir(meshes_out_dir); ensure_dir(pack_animations_dir); ensure_dir(controller_dir);
    stage2 = read_all_file(stage2_path); metadata_text = read_all_file(metadata_path);
    have_gui_fg = extract_direct_png_marker(stage2.data, stage2.size, "gui_foreground", &gui_fg_png);
    have_gui_bg = extract_direct_png_marker(stage2.data, stage2.size, "gui_background", &gui_bg_png);
    if (gui_fg_png.size || gui_bg_png.size) {
        wchar_t *gui_dir = path_join(textures_dir, L"gui");
        ensure_dir(gui_dir);
        if (gui_fg_png.size) {
            wchar_t *fg_path = path_join(gui_dir, L"foreground.png");
            write_all_file(fg_path, gui_fg_png.data, gui_fg_png.size);
            free(fg_path);
        }
        if (gui_bg_png.size) {
            wchar_t *bg_path = path_join(gui_dir, L"background.png");
            write_all_file(bg_path, gui_bg_png.data, gui_bg_png.size);
            free(bg_path);
        }
        free(gui_dir);
    }
    have_controller = parse_animation_controller_to_json(stage2.data, stage2.size, &controller_record_name, &controller_json);
    extract_named_hash_resources(stage2.data, stage2.size, restored_dir, &resources, &resource_count, &resource_cap); if (resource_count == 0) extract_inline_raw_textures(stage2.data, stage2.size, restored_dir, &resources, &resource_count, &resource_cap); if (resource_count == 0) extract_inline_named_rgba_textures(stage2.data, stage2.size, restored_dir, &resources, &resource_count, &resource_cap);
    texture_record = pick_texture_resource(resources, resource_count);
    if (texture_record) {
        skin_src = build_rel_wpath(restored_dir, texture_record->rel_path); skin_mesh = path_join(mesh_dir, L"skin.png"); skin_pack = path_join(textures_dir, L"skin.png"); copy_file_w(skin_src, skin_mesh); copy_file_w(skin_src, skin_pack);
    } else {
        skin_mesh = path_join(mesh_dir, L"skin.png"); skin_pack = path_join(textures_dir, L"skin.png"); write_placeholder_png(skin_mesh, 128, 128); write_placeholder_png(skin_pack, 128, 128); warnings[warning_count++] = "No parseable PNG texture was found in stage2; a placeholder skin.png was synthesized.";
    }
    animation_count = recover_stage2_animations(stage2.data, stage2.size, animations_dir);
    resolve_main_arm_nodes(stage2.data, stage2.size, &models);
    maybe_graft_leg_chains(stage2.data, stage2.size, &models);
    {
        wchar_t *main_obj = path_join(mesh_dir, L"player_main.obj"), *main_mtl = path_join(mesh_dir, L"player_main.mtl"), *arm_obj = path_join(mesh_dir, L"player_arm.obj"), *arm_mtl = path_join(mesh_dir, L"player_arm.mtl"), *main_json = path_join(restored_dir, L"main.json"), *arm_json = path_join(restored_dir, L"arm.json"), *restore_manifest = path_join(restored_dir, L"restore_manifest.json");
        write_mtl(main_mtl, "skin", "skin.png"); write_mtl(arm_mtl, "skin", "skin.png"); main_stats = write_obj(models.main_nodes, models.main_count, main_obj, "player_main.mtl", "skin"); arm_stats = write_obj(models.arm_nodes, models.arm_count, arm_obj, "player_arm.mtl", "skin"); write_geometry_json(models.main_nodes, models.main_count, main_json, "geometry.recovered_main"); write_geometry_json(models.arm_nodes, models.arm_count, arm_json, "geometry.recovered_arm"); write_restore_manifest(restore_manifest, stage2.size, resources, resource_count, &models, &main_stats, &arm_stats); free(main_obj); free(main_mtl); free(arm_obj); free(arm_mtl); free(main_json); free(arm_json); free(restore_manifest);
    }
    parse_available_lang_records(stage2.data, stage2.size, &langs, &lang_count);
    { LangRecord *en = find_lang(langs, lang_count, "en_us"), *zh = find_lang(langs, lang_count, "zh_cn"); wchar_t *en_path = path_join(lang_dir, L"en_us.json"), *zh_path = path_join(lang_dir, L"zh_cn.json"); write_lang_json(en_path, en); write_lang_json(zh_path, zh); free(en_path); free(zh_path); }
    {
        wchar_t *fg_path = path_join(textures_dir, L"gui\\foreground.png");
        wchar_t *bg_path = path_join(textures_dir, L"gui\\background.png");
        DWORD fg_attr = GetFileAttributesW(fg_path);
        DWORD bg_attr = GetFileAttributesW(bg_path);
        have_gui_fg = fg_attr != INVALID_FILE_ATTRIBUTES && !(fg_attr & FILE_ATTRIBUTE_DIRECTORY);
        have_gui_bg = bg_attr != INVALID_FILE_ATTRIBUTES && !(bg_attr & FILE_ATTRIBUTE_DIRECTORY);
        free(fg_path);
        free(bg_path);
    }
    metadata_info_init(&meta); { Buffer nul; memset(&nul, 0, sizeof(nul)); buffer_append(&nul, metadata_text.data, metadata_text.size); buffer_append_u8(&nul, 0); parse_outer_metadata_text((char *)nul.data, &meta); buffer_free(&nul); }
    {
        wchar_t *meta_json = path_join(pack_dir, L"metadata.recovered.json"), *ysm_json = path_join(pack_dir, L"ysm.recovered.json"), *readme = path_join(pack_dir, L"BLOCKBENCH_IMPORT.txt"), *pack_manifest = path_join(pack_dir, L"pack_manifest.json"), *main_json_src = path_join(restored_dir, L"main.json"), *arm_json_src = path_join(restored_dir, L"arm.json"), *main_json_dst = path_join(pack_dir, L"main.json"), *arm_json_dst = path_join(pack_dir, L"arm.json"), *main_obj_src = path_join(mesh_dir, L"player_main.obj"), *main_obj_dst = path_join(meshes_out_dir, L"player_main.obj"), *main_mtl_src = path_join(mesh_dir, L"player_main.mtl"), *main_mtl_dst = path_join(meshes_out_dir, L"player_main.mtl"), *arm_obj_src = path_join(mesh_dir, L"player_arm.obj"), *arm_obj_dst = path_join(meshes_out_dir, L"player_arm.obj"), *arm_mtl_src = path_join(mesh_dir, L"player_arm.mtl"), *arm_mtl_dst = path_join(meshes_out_dir, L"player_arm.mtl"), *mesh_skin_dst = path_join(meshes_out_dir, L"skin.png"), *main_bb = path_join(pack_dir, L"main_mesh.bbmodel"), *arm_bb = path_join(pack_dir, L"arm_mesh.bbmodel"); size_t i;
        copy_file_w(main_json_src, main_json_dst); copy_file_w(arm_json_src, arm_json_dst); copy_file_w(main_obj_src, main_obj_dst); copy_file_w(main_mtl_src, main_mtl_dst); copy_file_w(arm_obj_src, arm_obj_dst); copy_file_w(arm_mtl_src, arm_mtl_dst); copy_file_w(skin_mesh, mesh_skin_dst);
        for (i = 0; i < resource_count; ++i) {
            if (resources[i].rel_path && strstr(resources[i].rel_path, ".ogg")) {
                wchar_t *src = build_rel_wpath(restored_dir, resources[i].rel_path), *name = utf8_to_wide(resources[i].name), *dst = path_join(sounds_dir, name); size_t len; free(name); len = wcslen(dst); dst = (wchar_t *)xrealloc(dst, (len + 5) * sizeof(wchar_t)); wcscat(dst, L".ogg"); copy_file_w(src, dst); free(src); free(dst);
            } else if (resources[i].rel_path && strstr(resources[i].rel_path, ".png")) {
                wchar_t *src = build_rel_wpath(restored_dir, resources[i].rel_path), *slash = wcsrchr(src, L'\\'), *slash2 = wcsrchr(src, L'/'), *dst;
                if (slash2 && (!slash || slash2 > slash)) slash = slash2;
                dst = path_join(textures_dir, slash ? slash + 1 : src);
                copy_file_w(src, dst);
                free(src);
                free(dst);
            }
        }
        if (animation_count > 0) {
            struct { const wchar_t *src_rel; const wchar_t *dst_name; } anim_files[] = {
                {L"main\\bedrock.animation.json", L"main.animation.json"},
                {L"arm\\bedrock.animation.json", L"arm.animation.json"},
                {L"extra\\bedrock.animation.json", L"extra.animation.json"},
                {L"tac\\bedrock.animation.json", L"tac.animation.json"},
                {L"carryon\\bedrock.animation.json", L"carryon.animation.json"},
                {L"tlm\\bedrock.animation.json", L"tlm.animation.json"},
                {L"fp_arm\\bedrock.animation.json", L"fp.arm.animation.json"},
                {L"iss\\bedrock.animation.json", L"iss.animation.json"},
                {L"manifest.json", L"manifest.json"},
            };
            for (i = 0; i < sizeof(anim_files) / sizeof(anim_files[0]); ++i) {
                wchar_t *src = path_join(animations_dir, anim_files[i].src_rel);
                DWORD attr = GetFileAttributesW(src);
                if (attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY)) {
                    wchar_t *dst = path_join(pack_animations_dir, anim_files[i].dst_name);
                    copy_file_w(src, dst);
                    free(dst);
                }
                free(src);
            }
        }
        if (have_controller) {
            wchar_t *controller_path = path_join(controller_dir, L"main.animation_controllers.json");
            write_all_file(controller_path, controller_json.data, controller_json.size);
            free(controller_path);
        }
        write_bbmodel(models.main_nodes, models.main_count, skin_pack, main_bb, "main", "ysm_recovered_main_mesh"); write_bbmodel(models.arm_nodes, models.arm_count, skin_pack, arm_bb, "arm", "ysm_recovered_arm_mesh"); write_metadata_recovered(meta_json, &meta); write_pack_ysm_json(ysm_json, &meta, true, true, true, animation_count > 0, have_controller, have_gui_fg, have_gui_bg); write_text_file_utf8(readme, "Recovered Blockbench/YSM analysis bundle\r\n\r\n1. Preferred Blockbench import: open main_mesh.bbmodel for the most faithful editable mesh recovery.\r\n2. Recovered geometry JSON fallback: open main.json if you specifically need cube/bone JSON.\r\n3. Raw mesh fallback: import meshes/player_main.obj if you only want the closest mesh dump.\r\n4. Keep textures/skin.png available for JSON import, or meshes/player_main.mtl + meshes/skin.png for OBJ import.\r\n5. Native C animation recovery is now emitted when stage2 sections are parseable.\r\n6. Native C controller/gui extraction is emitted when matching stage2 records are present.\r\n"); warnings[warning_count++] = "Some advanced pack-layer fields may still be simplified on the C path, but resources, meshes, geometry JSON, bbmodel, animations, controller, and GUI textures now restore natively when parseable."; write_pack_manifest(pack_manifest, warnings, warning_count, true, true, animation_count > 0, controller_record_name, have_controller, have_gui_fg, have_gui_bg, langs, lang_count);
        free(meta_json); free(ysm_json); free(readme); free(pack_manifest); free(main_json_src); free(arm_json_src); free(main_json_dst); free(arm_json_dst); free(main_obj_src); free(main_obj_dst); free(main_mtl_src); free(main_mtl_dst); free(arm_obj_src); free(arm_obj_dst); free(arm_mtl_src); free(arm_mtl_dst); free(mesh_skin_dst); free(main_bb); free(arm_bb);
    }
    write_wide_streamf(stdout, L"ok: restored=%ls pack=%ls resources=%zu animations=%zu controller=%d gui_fg=%d gui_bg=%d main_nodes=%zu arm_nodes=%zu\n", restored_dir, pack_dir, resource_count, animation_count, have_controller ? 1 : 0, have_gui_fg ? 1 : 0, have_gui_bg ? 1 : 0, models.main_count, models.arm_count);
    free(stage2_path); free(metadata_path); free(restored_dir); free(pack_dir); free(mesh_dir); free(resources_dir); free(animations_dir); free(lang_dir); free(sounds_dir); free(textures_dir); free(meshes_out_dir); free(pack_animations_dir); free(controller_dir); buffer_free(&stage2); buffer_free(&metadata_text); buffer_free(&controller_json); buffer_free(&gui_fg_png); buffer_free(&gui_bg_png); free(controller_record_name); free_resources(resources, resource_count); free_nodes(models.main_nodes, models.main_count); free_nodes(models.arm_nodes, models.arm_count); free_langs(langs, lang_count); metadata_info_free(&meta); free(skin_src); free(skin_mesh); free(skin_pack); return 0;
}
