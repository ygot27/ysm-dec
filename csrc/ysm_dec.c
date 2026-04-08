#define _CRT_SECURE_NO_WARNINGS
#include <errno.h>
#include <inttypes.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#ifdef _WIN32
#include <direct.h>
#include <windows.h>
#endif

#define ZSTD_STATIC_LINKING_ONLY
#include <zstd.h>

#define MASK32 0xffffffffu
#define MASK64 0xffffffffffffffffull

#define HASH_SEED 0xa62b1a2c43842bc3ull
#define SKIPPABLE_MAGIC_MASK 0xfffffff0u
#define SKIPPABLE_MAGIC 0x184d2a50u

typedef struct {
    uint8_t *data;
    size_t size;
} Buffer;

typedef struct {
    uint64_t footer_words[7];
    uint64_t seed1;
    uint64_t seed2;
    uint64_t nonce64;
    uint8_t subkey[32];
    uint32_t p1;
    uint32_t p2;
} Crypto3State;

typedef struct {
    size_t raw_offset;
    size_t raw_size;
    uint32_t rounds_before;
    uint32_t rounds_after;
    uint64_t hash64;
    uint64_t next_need;
    uint64_t counter_before;
    uint64_t counter_after;
    uint64_t nonce_before;
    uint64_t nonce_after;
    bool partial;
} SegmentInfo;

typedef struct {
    Buffer payload;
    Buffer footer56;
    Buffer checksum8;
    uint32_t crypto_id;
    size_t payload_start;
    size_t footer56_start;
    size_t checksum8_start;
    size_t nul_offset;
} OuterParts;

typedef struct {
    size_t skipped_frame_count;
    size_t frame_header_offset;
    size_t frame_header_size;
    size_t chunk_count;
    size_t consumed_size;
    size_t remaining_trailer_size;
    size_t rebuilt_zstd_size;
    size_t full_stage2_size;
    size_t native_stage2_size;
    size_t trailing_partial_size;
} Stage2Info;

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

static wchar_t *path_join(const wchar_t *dir, const wchar_t *name) {
    size_t a = wcslen(dir);
    size_t b = wcslen(name);
    bool need_sep = a > 0 && dir[a - 1] != L'\\' && dir[a - 1] != L'/';
    wchar_t *out = (wchar_t *)calloc(a + b + (need_sep ? 2 : 1), sizeof(wchar_t));
    if (!out) {
        die("out of memory");
    }
    memcpy(out, dir, a * sizeof(wchar_t));
    if (need_sep) {
        out[a++] = L'\\';
    }
    memcpy(out + a, name, (b + 1) * sizeof(wchar_t));
    return out;
}

static void ensure_dir(const wchar_t *path) {
    size_t len = wcslen(path);
    wchar_t *tmp = (wchar_t *)malloc((len + 1) * sizeof(wchar_t));
    size_t i;
    if (!tmp) {
        die("out of memory");
    }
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

static Buffer read_all_file(const wchar_t *path) {
    FILE *fp = _wfopen(path, L"rb");
    long len;
    Buffer out;
    if (!fp) {
        die("failed to open file");
    }
    if (fseek(fp, 0, SEEK_END) != 0) {
        die("fseek failed");
    }
    len = ftell(fp);
    if (len < 0) {
        die("ftell failed");
    }
    if (fseek(fp, 0, SEEK_SET) != 0) {
        die("fseek failed");
    }
    out.size = (size_t)len;
    out.data = (uint8_t *)malloc(out.size ? out.size : 1);
    if (!out.data) {
        die("out of memory");
    }
    if (out.size && fread(out.data, 1, out.size, fp) != out.size) {
        die("failed to read file");
    }
    fclose(fp);
    return out;
}

static void write_all_file(const wchar_t *path, const void *data, size_t size) {
    FILE *fp = _wfopen(path, L"wb");
    if (!fp) {
        die("failed to open output file");
    }
    if (size && fwrite(data, 1, size, fp) != size) {
        fclose(fp);
        die("failed to write output file");
    }
    fclose(fp);
}

static void buffer_reserve(Buffer *buf, size_t *capacity, size_t needed) {
    uint8_t *tmp;
    size_t new_cap;
    if (*capacity >= needed) {
        return;
    }
    new_cap = *capacity ? *capacity : 4096;
    while (new_cap < needed) {
        if (new_cap > ((size_t)-1) / 2) {
            new_cap = needed;
            break;
        }
        new_cap *= 2;
    }
    tmp = (uint8_t *)realloc(buf->data, new_cap ? new_cap : 1);
    if (!tmp) {
        die("out of memory");
    }
    buf->data = tmp;
    *capacity = new_cap;
}

static void buffer_append(Buffer *buf, size_t *capacity, const void *data, size_t len) {
    if (!len) {
        return;
    }
    buffer_reserve(buf, capacity, buf->size + len);
    memcpy(buf->data + buf->size, data, len);
    buf->size += len;
}

static uint64_t rol64(uint64_t x, unsigned r) {
    return ((x << r) & MASK64) | (x >> (64 - r));
}

static uint32_t rol32(uint32_t x, unsigned r) {
    return ((x << r) & MASK32) | (x >> (32 - r));
}

static uint64_t bswap64_local(uint64_t x) {
    return ((x & 0xff00000000000000ull) >> 56) |
           ((x & 0x00ff000000000000ull) >> 40) |
           ((x & 0x0000ff0000000000ull) >> 24) |
           ((x & 0x000000ff00000000ull) >> 8) |
           ((x & 0x00000000ff000000ull) << 8) |
           ((x & 0x0000000000ff0000ull) << 24) |
           ((x & 0x000000000000ff00ull) << 40) |
           ((x & 0x00000000000000ffull) << 56);
}

static uint64_t read_u64_le(const uint8_t *p) {
    uint64_t v = 0;
    size_t i;
    for (i = 0; i < 8; ++i) {
        v |= ((uint64_t)p[i]) << (i * 8);
    }
    return v;
}

static uint32_t read_u32_le(const uint8_t *p) {
    return (uint32_t)p[0] |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static void write_u64_le(uint8_t *p, uint64_t v) {
    size_t i;
    for (i = 0; i < 8; ++i) {
        p[i] = (uint8_t)((v >> (i * 8)) & 0xff);
    }
}

static void write_u32_le(uint8_t *p, uint32_t v) {
    size_t i;
    for (i = 0; i < 4; ++i) {
        p[i] = (uint8_t)((v >> (i * 8)) & 0xff);
    }
}

static uint64_t mix_seed1(const uint64_t *words) {
    const uint64_t k2 = 0xaf29ce778879da37ull;
    const uint64_t k1 = k2 - 0x70ull;
    const uint64_t k3 = 0xde0f6ee09bdbab91ull;
    const uint64_t add = 0x50d6318877862639ull;
    uint64_t r8 = (words[0] * k1) & MASK64;
    uint64_t r9 = words[4];
    uint64_t r10 = words[1];
    uint64_t rdx = words[3];
    uint64_t rax = (words[2] * k1) & MASK64;
    uint64_t rsi = (rdx + rdx * 8) & MASK64;
    uint64_t rdi = words[6];
    uint64_t rcx = words[5];
    uint64_t rbx;
    uint64_t r11;

    r8 = (r8 + rdi) & MASK64;
    rbx = r8 ^ rdx;
    r11 = (rsi + rbx) & MASK64;
    rbx = (rbx + rsi + 1) & MASK64;
    r8 = rol64(r8, 21);
    rax = (rax + rsi) & MASK64;
    rsi = rax;
    rax = (rax + r9) & MASK64;
    rdi = (rdi + rax) & MASK64;
    rax = (rax + r10) & MASK64;
    r10 = rol64(r10, 34);
    r10 = (r10 + r9) & MASK64;
    r10 = (r10 + r10 * 8) & MASK64;
    r10 = (r10 + r8 + rbx) & MASK64;
    rsi = rol64(rsi, 22);
    rsi = (rsi + r9) & MASK64;
    r10 = bswap64_local((r10 * k2) & MASK64);
    rcx = (rcx * k2) & MASK64;
    r8 = bswap64_local((((rcx + r11 + 1 + r10) & MASK64) * k2) & MASK64);
    rdi = bswap64_local(((((rdi + rsi + r8) & MASK64) * k2) & MASK64));
    rax = (rax + rdi) & MASK64;
    rcx = (rcx + rdx) & MASK64;
    rax = (rax * k2) & MASK64;
    rcx = (rcx + rax) & MASK64;
    rax = rcx;
    rax >>= 47;
    rax ^= rcx;
    rax = (rax * k2) & MASK64;
    rsi = (rsi + add + rax) & MASK64;
    rax = (0xa62b1a2c43842bc3ull ^ rsi) & MASK64;
    rax = (rax * k3) & MASK64;
    rsi ^= rax;
    rax >>= 47;
    rax ^= rsi;
    rax = (rax * k3) & MASK64;
    r8 = rax;
    r8 >>= 47;
    r8 ^= rax;
    return (r8 * k3) & MASK64;
}

static uint64_t mix_seed2(const uint64_t *words) {
    const uint64_t k2 = 0xaf29ce778879da37ull;
    const uint64_t k1 = k2 - 0x70ull;
    const uint64_t k3 = 0xde0f6ee09bdbab91ull;
    const uint64_t add = 0x50d6318877862639ull;
    uint64_t r8 = (words[0] * k1) & MASK64;
    uint64_t rdi = words[4];
    uint64_t r9 = words[1];
    uint64_t rcx = words[3];
    uint64_t r13 = (words[2] * k1) & MASK64;
    uint64_t r11 = (rcx + rcx * 8) & MASK64;
    uint64_t rdx = words[6];
    uint64_t rbx;
    uint64_t r10;
    uint64_t rsi;

    r8 = (r8 + rdx) & MASK64;
    rbx = r8 ^ rcx;
    r10 = (r11 + rbx) & MASK64;
    r8 = rol64(r8, 21);
    r13 = (r13 + r11) & MASK64;
    rsi = r13;
    r13 = (r13 + rdi) & MASK64;
    rdx = (rdx + r13) & MASK64;
    r13 = (r13 + r9) & MASK64;
    r9 = rol64(r9, 34);
    r11 = (r11 + rbx + 1) & MASK64;
    r9 = (r9 + rdi) & MASK64;
    r9 = (r9 + r9 * 8) & MASK64;
    r9 = (r9 + r8 + r11) & MASK64;
    rsi = rol64(rsi, 22);
    rsi = (rsi + rdi) & MASK64;
    rdi = words[5];
    r9 = bswap64_local((r9 * k2) & MASK64);
    rdi = (rdi * k2) & MASK64;
    r8 = bswap64_local((((rdi + r10 + 1 + r9) & MASK64) * k2) & MASK64);
    rdx = bswap64_local(((((rdx + rsi + r8) & MASK64) * k2) & MASK64));
    rdi = (rdi + rcx) & MASK64;
    r13 = (r13 + rdx) & MASK64;
    r13 = (r13 * k2) & MASK64;
    r13 = (r13 + rdi) & MASK64;
    rdx = r13;
    rdx >>= 47;
    rdx ^= r13;
    rdx = (rdx * k2) & MASK64;
    rsi = (rsi + add + rdx) & MASK64;
    rdx = (0xd017cbba7b5d3581ull ^ rsi) & MASK64;
    rdx = (rdx * k3) & MASK64;
    rsi ^= rdx;
    rdx >>= 47;
    rdx ^= rsi;
    rdx = (rdx * k3) & MASK64;
    rdi = rdx;
    rdi >>= 47;
    rdi ^= rdx;
    return (rdi * k3) & MASK64;
}

static void quarter_round(uint32_t *state, int a, int b, int c, int d) {
    state[a] = (state[a] + state[b]) & MASK32;
    state[d] ^= state[a];
    state[d] = rol32(state[d], 16);

    state[c] = (state[c] + state[d]) & MASK32;
    state[b] ^= state[c];
    state[b] = rol32(state[b], 12);

    state[a] = (state[a] + state[b]) & MASK32;
    state[d] ^= state[a];
    state[d] = rol32(state[d], 8);

    state[c] = (state[c] + state[d]) & MASK32;
    state[b] ^= state[c];
    state[b] = rol32(state[b], 7);
}

static void hchacha_rounds(const uint8_t key32[32], const uint8_t input16[16], int rounds, uint8_t out32[32]) {
    static const uint8_t constants[16] = "expand 32-byte k";
    uint32_t state[16];
    uint32_t working[16];
    int i;

    for (i = 0; i < 4; ++i) {
        state[i] = read_u32_le(constants + i * 4);
    }
    for (i = 0; i < 8; ++i) {
        state[4 + i] = read_u32_le(key32 + i * 4);
    }
    for (i = 0; i < 4; ++i) {
        state[12 + i] = read_u32_le(input16 + i * 4);
    }
    memcpy(working, state, sizeof(working));
    for (i = 0; i < rounds / 2; ++i) {
        quarter_round(working, 0, 4, 8, 12);
        quarter_round(working, 1, 5, 9, 13);
        quarter_round(working, 2, 6, 10, 14);
        quarter_round(working, 3, 7, 11, 15);
        quarter_round(working, 0, 5, 10, 15);
        quarter_round(working, 1, 6, 11, 12);
        quarter_round(working, 2, 7, 8, 13);
        quarter_round(working, 3, 4, 9, 14);
    }
    for (i = 0; i < 4; ++i) {
        write_u32_le(out32 + i * 4, working[i]);
        write_u32_le(out32 + (4 + i) * 4, working[12 + i]);
    }
}

static void chacha_xor_segment(const uint8_t *data, size_t len, const uint8_t key32[32], uint64_t counter64, uint64_t nonce64, int rounds, uint8_t *out, uint64_t *counter_after) {
    static const uint8_t constants[16] = "expand 32-byte k";
    uint32_t key_words[8];
    uint32_t constant_words[4];
    uint32_t nonce_lo = (uint32_t)(nonce64 & MASK32);
    uint32_t nonce_hi = (uint32_t)((nonce64 >> 32) & MASK32);
    size_t pos = 0;
    int i;

    for (i = 0; i < 4; ++i) {
        constant_words[i] = read_u32_le(constants + i * 4);
    }
    for (i = 0; i < 8; ++i) {
        key_words[i] = read_u32_le(key32 + i * 4);
    }
    while (pos < len) {
        uint32_t state[16];
        uint32_t work[16];
        uint8_t keystream[64];
        size_t block = len - pos;
        if (block > 64) {
            block = 64;
        }
        state[0] = constant_words[0];
        state[1] = constant_words[1];
        state[2] = constant_words[2];
        state[3] = constant_words[3];
        for (i = 0; i < 8; ++i) {
            state[4 + i] = key_words[i];
        }
        state[12] = (uint32_t)(counter64 & MASK32);
        state[13] = (uint32_t)((counter64 >> 32) & MASK32);
        state[14] = nonce_lo;
        state[15] = nonce_hi;
        memcpy(work, state, sizeof(work));
        for (i = 0; i < rounds / 2; ++i) {
            quarter_round(work, 0, 4, 8, 12);
            quarter_round(work, 1, 5, 9, 13);
            quarter_round(work, 2, 6, 10, 14);
            quarter_round(work, 3, 7, 11, 15);
            quarter_round(work, 0, 5, 10, 15);
            quarter_round(work, 1, 6, 11, 12);
            quarter_round(work, 2, 7, 8, 13);
            quarter_round(work, 3, 4, 9, 14);
        }
        for (i = 0; i < 16; ++i) {
            ((uint32_t *)keystream)[i] = (work[i] + state[i]) & MASK32;
        }
        for (i = 0; i < (int)block; ++i) {
            out[pos + i] = data[pos + i] ^ keystream[i];
        }
        pos += block;
        counter64 += 1;
    }
    if (counter_after) {
        *counter_after = counter64;
    }
}

typedef struct {
    uint64_t mt[312];
    int idx;
} MT19937_64;

static void mt_init(MT19937_64 *mt, uint64_t seed) {
    int i;
    mt->mt[0] = seed & MASK64;
    for (i = 1; i < 312; ++i) {
        uint64_t prev = mt->mt[i - 1];
        mt->mt[i] = (0x5851f42d4c957f2dull * (prev ^ (prev >> 62)) + (uint64_t)i) & MASK64;
    }
    mt->idx = 312;
}

static uint64_t mt_next_u64(MT19937_64 *mt) {
    uint64_t x;
    int i;
    if (mt->idx >= 312) {
        for (i = 0; i < 312; ++i) {
            x = (mt->mt[i] & 0xffffffff80000000ull) + (mt->mt[(i + 1) % 312] & 0x7fffffffull);
            x >>= 1;
            if (mt->mt[(i + 1) % 312] & 1) {
                x ^= 0xb5026f5aa96619e9ull;
            }
            mt->mt[i] = mt->mt[(i + 156) % 312] ^ x;
        }
        mt->idx = 0;
    }
    x = mt->mt[mt->idx++];
    x ^= (x >> 29) & 0x5555555555555555ull;
    x ^= (x << 17) & 0x71d67fffeda60000ull;
    x ^= (x << 37) & 0xfff7eee000000000ull;
    x ^= x >> 43;
    return x & MASK64;
}

static void xor_with_mt19937_64(const uint8_t *data, size_t len, uint64_t seed, uint8_t *out) {
    MT19937_64 mt;
    size_t pos = 0;
    mt_init(&mt, seed);
    while (pos < len) {
        uint64_t key = mt_next_u64(&mt);
        size_t i;
        for (i = 0; i < 8 && pos + i < len; ++i) {
            out[pos + i] = data[pos + i] ^ (uint8_t)((key >> (i * 8)) & 0xff);
        }
        pos += i;
    }
}

static void derive_crypto3(const uint8_t footer56[56], Crypto3State *out) {
    int i;
    for (i = 0; i < 7; ++i) {
        out->footer_words[i] = read_u64_le(footer56 + i * 8);
    }
    out->seed1 = mix_seed1(out->footer_words);
    out->seed2 = mix_seed2(out->footer_words);
    out->p1 = (uint32_t)((out->seed1 & 0x3f) | 0x40);
    out->p2 = (uint32_t)(10 + (out->seed1 % 3) * 10);
    out->nonce64 = out->footer_words[6];
    hchacha_rounds(footer56, footer56 + 32, (int)out->p2, out->subkey);
}

static OuterParts parse_outer_parts(const Buffer *input) {
    OuterParts parts;
    size_t nul_off;
    if (input->size < 64) {
        die("input too small");
    }
    if (memcmp(input->data, "\xef\xbb\xbfYSGP", 7) != 0 && memcmp(input->data, "YSGP", 4) != 0) {
        die("not a YSGP container");
    }
    nul_off = 0;
    while (nul_off < input->size && input->data[nul_off] != 0) {
        ++nul_off;
    }
    if (nul_off >= input->size) {
        die("missing metadata terminator");
    }
    if (nul_off + 5 > input->size) {
        die("truncated crypto id");
    }
    memset(&parts, 0, sizeof(parts));
    parts.nul_offset = nul_off;
    parts.crypto_id = read_u32_le(input->data + nul_off + 1);
    parts.payload_start = nul_off + 5;
    parts.footer56_start = input->size - 64;
    parts.checksum8_start = input->size - 8;
    if (parts.payload_start > parts.footer56_start) {
        die("payload overlaps footer");
    }
    parts.payload.size = parts.footer56_start - parts.payload_start;
    parts.footer56.size = 56;
    parts.checksum8.size = 8;
    parts.payload.data = (uint8_t *)malloc(parts.payload.size ? parts.payload.size : 1);
    parts.footer56.data = (uint8_t *)malloc(56);
    parts.checksum8.data = (uint8_t *)malloc(8);
    if (!parts.payload.data || !parts.footer56.data || !parts.checksum8.data) {
        die("out of memory");
    }
    memcpy(parts.payload.data, input->data + parts.payload_start, parts.payload.size);
    memcpy(parts.footer56.data, input->data + parts.footer56_start, 56);
    memcpy(parts.checksum8.data, input->data + parts.checksum8_start, 8);
    return parts;
}

static uint64_t hash_578c10_finalize(uint64_t acc, uint64_t seed) {
    const uint64_t k1 = 0xde0f6ee09bdbab91ull;
    const uint64_t add = 0x50d6318877862639ull;
    uint64_t x = (acc + add) & MASK64;
    uint64_t y = ((seed ^ x) * k1) & MASK64;
    x ^= y;
    y = (((y >> 47) ^ x) * k1) & MASK64;
    return ((((y >> 47) ^ y) * k1) & MASK64);
}

static uint64_t hash_578c10_equiv(const uint8_t *data, size_t len, uint64_t seed) {
    const uint64_t k0 = 0xaf29ce778879d9c7ull;
    const uint64_t k1 = 0xde0f6ee09bdbab91ull;
    const uint64_t k2 = 0x91af10802cab25a5ull;
    const uint64_t k3 = 0xe4986a230e5aaa17ull;
    uint64_t n = (uint64_t)len;

    if (len <= 32) {
        if (len > 16) {
            uint64_t k = (k0 + n * 2) & MASK64;
            uint64_t a = (read_u64_le(data) * k2) & MASK64;
            uint64_t b = read_u64_le(data + 8);
            uint64_t c = (read_u64_le(data + len - 8) * k) & MASK64;
            uint64_t d = (read_u64_le(data + len - 16) * k0) & MASK64;
            uint64_t t2 = (rol64((b + k0) & MASK64, 46) + a + c) & MASK64;
            uint64_t x = (rol64(c, 34) + rol64((a + b) & MASK64, 21) + d) & MASK64;
            uint64_t y;
            uint64_t z;

            x ^= t2;
            x = (x * k) & MASK64;
            y = t2 ^ x;
            z = (((x >> 47) ^ y) * k) & MASK64;
            return hash_578c10_finalize((((z >> 47) ^ z) * k) & MASK64, seed);
        }

        {
            uint64_t k = (k0 + n * 2) & MASK64;

            if (len >= 8) {
                uint64_t a = (k0 + read_u64_le(data)) & MASK64;
                uint64_t b = read_u64_le(data + len - 8);
                uint64_t t = ((rol64(a, 39) + b) * k) & MASK64;
                uint64_t x = ((rol64(b, 27) * k) + a) & MASK64;
                uint64_t y;
                uint64_t z;

                x ^= t;
                x = (x * k) & MASK64;
                y = t ^ x;
                z = (((x >> 47) ^ y) * k) & MASK64;
                return hash_578c10_finalize((((z >> 47) ^ z) * k) & MASK64, seed);
            }

            if (len >= 4) {
                uint64_t a = (uint64_t)read_u32_le(data);
                uint64_t b = (uint64_t)read_u32_le(data + len - 4);
                uint64_t x = (((n + a * 8) ^ b) * k) & MASK64;
                uint64_t y = b ^ x;
                uint64_t z = (((x >> 47) ^ y) * k) & MASK64;
                return hash_578c10_finalize((((z >> 47) ^ z) * k) & MASK64, seed);
            }

            if (len != 0) {
                uint64_t c1 = data[0];
                uint64_t c2 = data[len >> 1];
                uint64_t c3 = data[len - 1];
                uint64_t x = ((k3 * ((c3 << 2) | n)) ^ (k0 * ((c2 << 8) | c1))) & MASK64;
                uint64_t acc = (k0 * (((x >> 47) ^ x) & MASK64)) & MASK64;
                return hash_578c10_finalize(acc, seed);
            }

            return hash_578c10_finalize(k0, seed);
        }
    }

    if (len <= 64) {
        uint64_t k = (k0 + n * 2) & MASK64;
        uint64_t a0 = read_u64_le(data + 0x00);
        uint64_t a1 = read_u64_le(data + 0x08);
        uint64_t a2 = read_u64_le(data + 0x10);
        uint64_t a3 = read_u64_le(data + 0x18);
        uint64_t t0 = read_u64_le(data + len - 0x20);
        uint64_t t1 = read_u64_le(data + len - 0x18);
        uint64_t t2 = read_u64_le(data + len - 0x10);
        uint64_t t3 = read_u64_le(data + len - 0x08);
        uint64_t rbx = (a0 * k0) & MASK64;
        uint64_t rax = (a2 * k0) & MASK64;
        uint64_t rcx = (a3 + a3 * 8) & MASK64;
        uint64_t r10 = t3;
        uint64_t rsi = (t2 * k) & MASK64;
        uint64_t r15;
        uint64_t rdi;
        uint64_t rcx2;
        uint64_t r14;

        rbx = (rbx + t3) & MASK64;
        r15 = rbx ^ t0;
        rdi = (rcx + r15) & MASK64;
        r15 = (r15 + rcx + 1) & MASK64;
        rbx = rol64(rbx, 21);

        rax = (rax + rcx) & MASK64;
        rcx2 = rax;
        rax = (rax + t1) & MASK64;
        r10 = (r10 + rax) & MASK64;
        rax = (rax + a1) & MASK64;

        r14 = rol64(a1, 34);
        r14 = (r14 + t1) & MASK64;
        r14 = (r14 + r14 * 8) & MASK64;
        r14 = (r14 + rbx + r15) & MASK64;
        r14 = bswap64_local((r14 * k) & MASK64);

        rcx2 = (rol64(rcx2, 22) + t1) & MASK64;

        rdi = (rdi + rsi + 1 + r14) & MASK64;
        rdi = bswap64_local((rdi * k) & MASK64);

        r10 = (r10 + rcx2 + rdi) & MASK64;
        r10 = bswap64_local((r10 * k) & MASK64);

        rax = (rax + r10) & MASK64;
        rax = (rax * k) & MASK64;
        rsi = (rsi + t0 + rax) & MASK64;
        rax = ((((rsi >> 47) ^ rsi) * k) & MASK64);

        return hash_578c10_finalize((rcx2 + rax) & MASK64, seed);
    }

    {
        uint64_t rax = read_u64_le(data + len - 0x28);
        uint64_t rcx = read_u64_le(data + len - 0x10);
        uint64_t r8 = read_u64_le(data + len - 0x38);
        uint64_t r11 = read_u64_le(data + len - 0x30);
        uint64_t r9 = (r8 + rcx) & MASK64;
        uint64_t t = (r11 + n) & MASK64;
        uint64_t r10 = read_u64_le(data + len - 0x18);
        uint64_t rbx;
        uint64_t rbp;
        uint64_t r14;
        uint64_t r15;
        uint64_t limit;
        uint64_t off;

        rbx = ((r10 ^ t) * k1) & MASK64;
        t ^= rbx;
        rbx = ((((rbx >> 47) ^ t) * k1) & MASK64);
        rbp = ((((rbx >> 47) ^ rbx) * k1) & MASK64);

        rbx = (read_u64_le(data + len - 0x40) + n) & MASK64;
        r14 = rol64((rax + rbx + rbp) & MASK64, 43);

        r8 = (r8 + r11 + rbx) & MASK64;
        r11 = (rol64(r8, 20) + rbx + r14) & MASK64;
        r8 = (r8 + rax) & MASK64;

        r14 = (read_u64_le(data + len - 0x20) + r9 + k2) & MASK64;
        r15 = read_u64_le(data + len - 0x08);

        {
            uint64_t r12 = rol64((rax + r15 + r14) & MASK64, 43);
            r10 = (r10 + rcx + r14) & MASK64;
            rbx = rol64(r10, 20);
            r10 = (r10 + r15) & MASK64;
            rbx = (rbx + r14 + r12) & MASK64;
        }

        rax = ((rax * k2) + read_u64_le(data)) & MASK64;
        limit = (n - 1) & ~0x3full;

        for (off = 0; off != limit; off += 0x40) {
            uint64_t q0 = read_u64_le(data + off + 0x00);
            uint64_t q1 = read_u64_le(data + off + 0x08);
            uint64_t q2 = read_u64_le(data + off + 0x10);
            uint64_t q3 = read_u64_le(data + off + 0x18);
            uint64_t q4 = read_u64_le(data + off + 0x20);
            uint64_t q5 = read_u64_le(data + off + 0x28);
            uint64_t q6 = read_u64_le(data + off + 0x30);
            uint64_t q7 = read_u64_le(data + off + 0x38);
            uint64_t rsi;
            uint64_t r13;
            uint64_t tmp;
            uint64_t rax2;

            r15 = rbp;

            rax = rol64((rax + r8 + r9 + q1) & MASK64, 27);
            r9 = rol64((r9 + r11 + q6) & MASK64, 22);
            rax = (rax * k2) & MASK64;
            rsi = (r9 * k2) & MASK64;
            rbp = rax ^ rbx;

            r8 = (r8 + q5) & MASK64;
            r9 = (r8 + rsi) & MASK64;

            r15 = rol64((r15 + r10) & MASK64, 31);
            rax2 = (r15 * k2) & MASK64;

            r11 = ((r11 * k2) + q0) & MASK64;
            r10 = (r10 + r11 + q3) & MASK64;

            r14 = (q1 + q2 + r11) & MASK64;
            r8 = (r14 + q3) & MASK64;
            r14 = rol64(r14, 20);
            r11 = (r11 + r14) & MASK64;

            rbx = (rbx + rax2 + q4) & MASK64;

            r13 = (q2 + r9 + rbx + q7) & MASK64;
            r13 = rol64(r13, 43);

            r10 = rol64((r10 + rbp) & MASK64, 43);
            r11 = (r11 + r10) & MASK64;

            tmp = (q5 + q6 + rbx) & MASK64;
            r10 = (tmp + q7) & MASK64;
            rbx = (rbx + rol64(tmp, 20) + r13) & MASK64;

            rax = rax2;
        }

        r10 = ((r10 ^ r8) * k1) & MASK64;
        r8 ^= r10;
        r10 = ((((r10 >> 47) ^ r8) * k1) & MASK64);

        {
            uint64_t rsi = ((((r10 >> 47) ^ r10) * k1) & MASK64);
            uint64_t acc = ((((r9 >> 47) ^ r9) * k2) & MASK64);

            acc = (acc + rbp + rsi) & MASK64;

            rbx = ((rbx ^ r11) * k1) & MASK64;
            r11 ^= rbx;
            rbx = ((((rbx >> 47) ^ r11) * k1) & MASK64);

            t = ((((rbx >> 47) ^ rbx) * k1) & MASK64);
            t = ((t + rax) ^ acc) & MASK64;
            t = (t * k1) & MASK64;
            acc ^= t;
            t = ((((t >> 47) ^ acc) * k1) & MASK64);

            return hash_578c10_finalize((((t >> 47) ^ t) * k1) & MASK64, seed);
        }
    }
}

static void recover_patched_objb_low_stream(
    const Buffer *payload,
    const Crypto3State *crypto,
    Buffer *patched_low,
    SegmentInfo **segments_out,
    size_t *segment_count_out
) {
    uint8_t key[32];
    uint64_t counter = 0;
    uint64_t nonce = crypto->nonce64;
    uint32_t rounds = crypto->p2;
    uint64_t next_need = (uint64_t)crypto->p1 * 64ull;
    size_t raw_pos = 0;
    SegmentInfo *segments = NULL;
    size_t segment_count = 0;
    size_t segment_cap = 0;

    memcpy(key, crypto->subkey, 32);
    patched_low->data = (uint8_t *)malloc(payload->size ? payload->size : 1);
    patched_low->size = payload->size;
    if (!patched_low->data) {
        die("out of memory");
    }
    while (next_need && raw_pos < payload->size) {
        size_t take = (size_t)next_need;
        uint8_t repeated[48];
        uint8_t state48[48];
        uint64_t counter_after_cipher = 0;
        uint64_t hash64 = 0;
        uint32_t rounds_after = 0;
        uint64_t next_need_after = 0;
        uint64_t counter_before = counter;
        uint64_t nonce_before = nonce;
        uint32_t rounds_before = rounds;
        bool partial;
        size_t i;

        if (take > payload->size - raw_pos) {
            take = payload->size - raw_pos;
        }
        chacha_xor_segment(payload->data + raw_pos, take, key, counter, nonce, rounds,
                           patched_low->data + raw_pos, &counter_after_cipher);
        partial = take != (size_t)next_need;
        if (!partial) {
            hash64 = hash_578c10_equiv(patched_low->data + raw_pos, take, HASH_SEED);
            for (i = 0; i < 48; ++i) {
                repeated[i] = (uint8_t)((hash64 >> ((i % 8) * 8)) & 0xff);
            }
            memcpy(state48, key, 32);
            write_u64_le(state48 + 32, counter_after_cipher);
            write_u64_le(state48 + 40, nonce);
            for (i = 0; i < 48; ++i) {
                state48[i] ^= repeated[i];
            }
            memcpy(key, state48, 32);
            counter = read_u64_le(state48 + 32);
            nonce = read_u64_le(state48 + 40);
            rounds_after = (uint32_t)(10 + 10 * (hash64 % 3));
            rounds = rounds_after;
            next_need_after = ((hash64 & 0x3full) | 0x40ull) * 64ull;
            next_need = next_need_after;
        } else {
            counter = counter_after_cipher;
            next_need = 0;
        }
        if (segment_count == segment_cap) {
            size_t new_cap = segment_cap ? segment_cap * 2 : 64;
            SegmentInfo *tmp = (SegmentInfo *)realloc(segments, new_cap * sizeof(SegmentInfo));
            if (!tmp) {
                die("out of memory");
            }
            segments = tmp;
            segment_cap = new_cap;
        }
        segments[segment_count].raw_offset = raw_pos;
        segments[segment_count].raw_size = take;
        segments[segment_count].rounds_before = rounds_before;
        segments[segment_count].rounds_after = rounds_after;
        segments[segment_count].hash64 = hash64;
        segments[segment_count].next_need = next_need_after;
        segments[segment_count].counter_before = counter_before;
        segments[segment_count].counter_after = partial ? counter_after_cipher : counter;
        segments[segment_count].nonce_before = nonce_before;
        segments[segment_count].nonce_after = nonce;
        segments[segment_count].partial = partial;
        segment_count += 1;
        raw_pos += take;
    }
    *segments_out = segments;
    *segment_count_out = segment_count;
}

static size_t skip_skippable_frames(const Buffer *stage1, Stage2Info *info) {
    size_t pos = 0;
    while (pos + 8 <= stage1->size) {
        uint32_t magic = read_u32_le(stage1->data + pos);
        uint32_t payload_size;
        size_t frame_end;
        if ((magic & SKIPPABLE_MAGIC_MASK) != SKIPPABLE_MAGIC) {
            break;
        }
        payload_size = read_u32_le(stage1->data + pos + 4);
        frame_end = pos + 8 + (size_t)payload_size;
        if (frame_end > stage1->size) {
            die("skippable frame overruns stage1 stream");
        }
        info->skipped_frame_count += 1;
        pos = frame_end;
    }
    return pos;
}

static void rebuild_standard_zstd_stream(const Buffer *stage1, Buffer *rebuilt, Stage2Info *info) {
    size_t pos;
    size_t capacity = 0;

    memset(info, 0, sizeof(*info));
    rebuilt->data = NULL;
    rebuilt->size = 0;

    pos = skip_skippable_frames(stage1, info);
    if (pos >= stage1->size) {
        die("stage1 stream only contains skippable frames");
    }

    info->frame_header_offset = pos;
    info->frame_header_size = ZSTD_frameHeaderSize(stage1->data + pos, stage1->size - pos);
    if (ZSTD_isError(info->frame_header_size) || info->frame_header_size == 0) {
        die("failed to determine zstd frame header size");
    }
    if (pos + info->frame_header_size > stage1->size) {
        die("frame header overruns stage1 stream");
    }

    buffer_append(rebuilt, &capacity, stage1->data + pos, info->frame_header_size);
    pos += info->frame_header_size;

    while (pos < stage1->size) {
        uint8_t b0;
        uint8_t header[3];
        uint32_t size;
        uint32_t block_type;
        size_t body_len;

        if (pos + 3 > stage1->size) {
            die("truncated custom chunk header");
        }
        b0 = stage1->data[pos];
        block_type = (uint32_t)((b0 >> 5) & 3u);
        size = (uint32_t)(((((uint32_t)(b0 & 0x1fu)) << 16) |
                 ((uint32_t)stage1->data[pos + 2] << 8) |
                 (uint32_t)stage1->data[pos + 1]) ^ 0xd4e9u);
        if (block_type == 2) {
            die("encountered reserved custom block type");
        }
        body_len = (block_type == 1 && size > 0) ? 1 : (size_t)size;
        if (pos + 3 + body_len > stage1->size) {
            die("custom chunk body overruns stage1 stream");
        }

        header[0] = (uint8_t)(((b0 >> 7) & 1u) | (((block_type == 3 ? 0u : (block_type == 1 ? 1u : 2u))) << 1) | ((size & 0x1fu) << 3));
        header[1] = (uint8_t)((size >> 5) & 0xffu);
        header[2] = (uint8_t)((size >> 13) & 0xffu);
        buffer_append(rebuilt, &capacity, header, 3);
        buffer_append(rebuilt, &capacity, stage1->data + pos + 3, body_len);
        info->chunk_count += 1;
        pos += 3 + body_len;
        if ((b0 >> 7) & 1u) {
            break;
        }
    }

    info->consumed_size = pos;
    info->remaining_trailer_size = stage1->size - pos;
    info->rebuilt_zstd_size = rebuilt->size;
}

static void decompress_rebuilt_stage2(const Buffer *rebuilt, Buffer *full_stage2, Stage2Info *info) {
    ZSTD_DCtx *dctx;
    size_t capacity = 0;
    ZSTD_inBuffer in;
    uint8_t tmp[1 << 20];

    full_stage2->data = NULL;
    full_stage2->size = 0;
    dctx = ZSTD_createDCtx();
    if (!dctx) {
        die("ZSTD_createDCtx failed");
    }

    in.src = rebuilt->data;
    in.size = rebuilt->size;
    in.pos = 0;

    while (1) {
        ZSTD_outBuffer out;
        size_t ret;
        out.dst = tmp;
        out.size = sizeof(tmp);
        out.pos = 0;
        ret = ZSTD_decompressStream(dctx, &out, &in);
        if (ZSTD_isError(ret)) {
            ZSTD_freeDCtx(dctx);
            die("ZSTD_decompressStream failed");
        }
        buffer_append(full_stage2, &capacity, tmp, out.pos);
        if (ret == 0 && in.pos >= in.size) {
            break;
        }
        if (out.pos == 0 && in.pos >= in.size) {
            break;
        }
    }

    ZSTD_freeDCtx(dctx);
    info->full_stage2_size = full_stage2->size;
    info->native_stage2_size = full_stage2->size & ~((size_t)0xffff);
    if (info->native_stage2_size == 0 && full_stage2->size) {
        info->native_stage2_size = full_stage2->size;
    }
    info->trailing_partial_size = full_stage2->size - info->native_stage2_size;
}

static void write_outputs(
    const Buffer *input,
    const wchar_t *out_dir,
    const OuterParts *parts,
    const Crypto3State *crypto,
    const Buffer *crypto3_chacha,
    const Buffer *patched_low,
    const Buffer *patched_outer,
    const Buffer *patched_outer_after_skip,
    const Buffer *rebuilt_stage2,
    const Buffer *full_stage2,
    const Buffer *native_stage2,
    const Stage2Info *stage2_info,
    const SegmentInfo *segments,
    size_t segment_count,
    uint16_t header_u16,
    uint32_t skip
) {
    wchar_t *path;
    FILE *fp;
    size_t i;

    ensure_dir(out_dir);

    path = path_join(out_dir, L"metadata.txt");
    write_all_file(path, input->data, parts->nul_offset);
    free(path);
    path = path_join(out_dir, L"crypto_id.bin");
    write_all_file(path, input->data + parts->nul_offset + 1, parts->payload_start - (parts->nul_offset + 1));
    free(path);
    path = path_join(out_dir, L"payload.bin");
    write_all_file(path, parts->payload.data, parts->payload.size);
    free(path);
    path = path_join(out_dir, L"footer56.bin");
    write_all_file(path, parts->footer56.data, parts->footer56.size);
    free(path);
    path = path_join(out_dir, L"checksum8.bin");
    write_all_file(path, parts->checksum8.data, parts->checksum8.size);
    free(path);
    path = path_join(out_dir, L"crypto3_chacha_full.bin");
    write_all_file(path, crypto3_chacha->data, crypto3_chacha->size);
    free(path);
    path = path_join(out_dir, L"patched_objb_low_full.bin");
    write_all_file(path, patched_low->data, patched_low->size);
    free(path);
    path = path_join(out_dir, L"patched_outer_full.bin");
    write_all_file(path, patched_outer->data, patched_outer->size);
    free(path);
    path = path_join(out_dir, L"patched_outer_after_skip.bin");
    write_all_file(path, patched_outer_after_skip->data, patched_outer_after_skip->size);
    free(path);
    path = path_join(out_dir, L"rebuilt_stage2.zst");
    write_all_file(path, rebuilt_stage2->data, rebuilt_stage2->size);
    free(path);
    path = path_join(out_dir, L"stage2_full.bin");
    write_all_file(path, full_stage2->data, full_stage2->size);
    free(path);
    path = path_join(out_dir, L"stage2_stream.bin");
    write_all_file(path, native_stage2->data, native_stage2->size);
    free(path);

    path = path_join(out_dir, L"patched_objb_manifest.json");
    fp = _wfopen(path, L"wb");
    if (!fp) {
        die("failed to open manifest");
    }
    free(path);
    fprintf(fp, "{\n");
    fprintf(fp, "  \"crypto_id\": %u,\n", parts->crypto_id);
    fprintf(fp, "  \"payload_size\": %" PRIu64 ",\n", (uint64_t)parts->payload.size);
    fprintf(fp, "  \"patched_objb_low_size\": %" PRIu64 ",\n", (uint64_t)patched_low->size);
    fprintf(fp, "  \"patched_outer_after_skip_size\": %" PRIu64 ",\n", (uint64_t)patched_outer_after_skip->size);
    fprintf(fp, "  \"header_u16_le\": \"0x%04x\",\n", header_u16);
    fprintf(fp, "  \"skip\": %u,\n", skip);
    fprintf(fp, "  \"seed1\": \"0x%016" PRIx64 "\",\n", crypto->seed1);
    fprintf(fp, "  \"seed2\": \"0x%016" PRIx64 "\",\n", crypto->seed2);
    fprintf(fp, "  \"p1\": %u,\n", crypto->p1);
    fprintf(fp, "  \"p2\": %u,\n", crypto->p2);
    fprintf(fp, "  \"nonce64\": \"0x%016" PRIx64 "\",\n", crypto->nonce64);
    fprintf(fp, "  \"segment_count\": %" PRIu64 ",\n", (uint64_t)segment_count);
    fprintf(fp, "  \"first_segments\": [\n");
    for (i = 0; i < segment_count && i < 8; ++i) {
        char hash_buf[32];
        if (segments[i].partial) {
            memcpy(hash_buf, "null", 5);
        } else {
            snprintf(hash_buf, sizeof(hash_buf), "\"0x%016" PRIx64 "\"", segments[i].hash64);
        }
        fprintf(fp,
                "    {\"index\": %" PRIu64 ", \"raw_offset\": %" PRIu64 ", \"raw_size\": %" PRIu64
                ", \"rounds_before\": %u, \"rounds_after\": %u, \"hash64\": %s"
                ", \"next_need\": %" PRIu64 ", \"partial\": %s}%s\n",
                (uint64_t)i,
                (uint64_t)segments[i].raw_offset,
                (uint64_t)segments[i].raw_size,
                segments[i].rounds_before,
                segments[i].rounds_after,
                hash_buf,
                (uint64_t)segments[i].next_need,
                segments[i].partial ? "true" : "false",
                (i + 1 < segment_count && i + 1 < 8) ? "," : "");
    }
    fprintf(fp, "  ]\n");
    fprintf(fp, "}\n");
    fclose(fp);

    path = path_join(out_dir, L"stage2_decode_manifest.json");
    fp = _wfopen(path, L"wb");
    if (!fp) {
        die("failed to open stage2 manifest");
    }
    free(path);
    fprintf(fp, "{\n");
    fprintf(fp, "  \"mode\": \"pure_stage2_rebuild\",\n");
    fprintf(fp, "  \"input\": \"patched_outer_after_skip.bin\",\n");
    fprintf(fp, "  \"stage2_path\": \"stage2_stream.bin\",\n");
    fprintf(fp, "  \"full_stage2_path\": \"stage2_full.bin\",\n");
    fprintf(fp, "  \"rebuilt_zstd_path\": \"rebuilt_stage2.zst\",\n");
    fprintf(fp, "  \"skipped_frame_count\": %" PRIu64 ",\n", (uint64_t)stage2_info->skipped_frame_count);
    fprintf(fp, "  \"frame_header_offset\": %" PRIu64 ",\n", (uint64_t)stage2_info->frame_header_offset);
    fprintf(fp, "  \"frame_header_size\": %" PRIu64 ",\n", (uint64_t)stage2_info->frame_header_size);
    fprintf(fp, "  \"chunk_count\": %" PRIu64 ",\n", (uint64_t)stage2_info->chunk_count);
    fprintf(fp, "  \"consumed_size\": %" PRIu64 ",\n", (uint64_t)stage2_info->consumed_size);
    fprintf(fp, "  \"remaining_trailer_size\": %" PRIu64 ",\n", (uint64_t)stage2_info->remaining_trailer_size);
    fprintf(fp, "  \"rebuilt_zstd_size\": %" PRIu64 ",\n", (uint64_t)stage2_info->rebuilt_zstd_size);
    fprintf(fp, "  \"full_stage2_size\": %" PRIu64 ",\n", (uint64_t)stage2_info->full_stage2_size);
    fprintf(fp, "  \"native_stage2_size\": %" PRIu64 ",\n", (uint64_t)stage2_info->native_stage2_size);
    fprintf(fp, "  \"trailing_partial_size\": %" PRIu64 "\n", (uint64_t)stage2_info->trailing_partial_size);
    fprintf(fp, "}\n");
    fclose(fp);
}

static void usage(void) {
    write_wide_streamf(stderr, L"usage: ysm-dec-c <input.ysm> <out-dir>\n");
    exit(1);
}

int wmain(int argc, wchar_t **argv) {
    Buffer input;
    OuterParts parts;
    Crypto3State crypto;
    Buffer crypto3_chacha;
    Buffer patched_low;
    Buffer patched_outer;
    Buffer patched_outer_after_skip;
    Buffer rebuilt_stage2;
    Buffer full_stage2;
    Buffer native_stage2;
    SegmentInfo *segments = NULL;
    size_t segment_count = 0;
    Stage2Info stage2_info;
    uint16_t header_u16;
    uint32_t skip;

    if (argc != 3) {
        usage();
    }

    input = read_all_file(argv[1]);
    parts = parse_outer_parts(&input);
    if (parts.crypto_id != 3) {
        die("only crypto=3 is supported");
    }
    derive_crypto3(parts.footer56.data, &crypto);

    crypto3_chacha.size = parts.payload.size;
    crypto3_chacha.data = (uint8_t *)malloc(crypto3_chacha.size ? crypto3_chacha.size : 1);
    if (!crypto3_chacha.data) {
        die("out of memory");
    }
    chacha_xor_segment(parts.payload.data, parts.payload.size, crypto.subkey, 0, crypto.nonce64,
                       (int)crypto.p2, crypto3_chacha.data, NULL);

    recover_patched_objb_low_stream(&parts.payload, &crypto, &patched_low, &segments, &segment_count);

    patched_outer.size = patched_low.size;
    patched_outer.data = (uint8_t *)malloc(patched_outer.size ? patched_outer.size : 1);
    if (!patched_outer.data) {
        die("out of memory");
    }
    xor_with_mt19937_64(patched_low.data, patched_low.size, crypto.seed2, patched_outer.data);
    if (patched_outer.size < 2) {
        die("patched outer stream too small");
    }
    header_u16 = (uint16_t)read_u32_le(patched_outer.data) & 0xffffu;
    skip = header_u16 & 0x3ffu;
    if ((size_t)(2 + skip) > patched_outer.size) {
        die("skip window exceeds patched outer size");
    }
    patched_outer_after_skip.size = patched_outer.size - (2 + skip);
    patched_outer_after_skip.data = (uint8_t *)malloc(patched_outer_after_skip.size ? patched_outer_after_skip.size : 1);
    if (!patched_outer_after_skip.data) {
        die("out of memory");
    }
    memcpy(patched_outer_after_skip.data, patched_outer.data + 2 + skip, patched_outer_after_skip.size);

    rebuild_standard_zstd_stream(&patched_outer_after_skip, &rebuilt_stage2, &stage2_info);
    decompress_rebuilt_stage2(&rebuilt_stage2, &full_stage2, &stage2_info);
    native_stage2.size = stage2_info.native_stage2_size;
    native_stage2.data = (uint8_t *)malloc(native_stage2.size ? native_stage2.size : 1);
    if (!native_stage2.data) {
        die("out of memory");
    }
    memcpy(native_stage2.data, full_stage2.data, native_stage2.size);

    write_outputs(&input, argv[2], &parts, &crypto, &crypto3_chacha, &patched_low, &patched_outer,
                  &patched_outer_after_skip, &rebuilt_stage2, &full_stage2, &native_stage2,
                  &stage2_info, segments, segment_count, header_u16, skip);

    write_wide_streamf(stdout, L"ok: header=0x%04x skip=%u segments=%zu stage2=%zu out=%ls\n",
                       header_u16, skip, segment_count, native_stage2.size, argv[2]);

    free(input.data);
    free(parts.payload.data);
    free(parts.footer56.data);
    free(parts.checksum8.data);
    free(crypto3_chacha.data);
    free(patched_low.data);
    free(patched_outer.data);
    free(patched_outer_after_skip.data);
    free(rebuilt_stage2.data);
    free(full_stage2.data);
    free(native_stage2.data);
    free(segments);
    return 0;
}
