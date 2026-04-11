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

static char *wide_to_utf8(const wchar_t *text) {
    int need;
    char *out;
    if (!text) return dup_str("");
    need = WideCharToMultiByte(CP_UTF8, 0, text, -1, NULL, 0, NULL, NULL);
    if (need <= 0) return dup_str("");
    out = (char *)xmalloc((size_t)need);
    WideCharToMultiByte(CP_UTF8, 0, text, -1, out, need, NULL, NULL);
    return out;
}

static const wchar_t *path_file_name_w(const wchar_t *path) {
    const wchar_t *slash = wcsrchr(path, L'\\');
    const wchar_t *slash2 = wcsrchr(path, L'/');
    if (slash2 && (!slash || slash2 > slash)) slash = slash2;
    return slash ? slash + 1 : path;
}

static bool file_exists_w(const wchar_t *path) {
    DWORD attr = GetFileAttributesW(path);
    return attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY);
}

static wchar_t *replace_extension_w(const wchar_t *path, const wchar_t *ext) {
    wchar_t *out = dup_wstr(path);
    wchar_t *dot = wcsrchr(out, L'.');
    if (dot) wcscpy(dot, ext);
    else {
        size_t len = wcslen(out);
        size_t ext_len = wcslen(ext);
        out = (wchar_t *)xrealloc(out, (len + ext_len + 1) * sizeof(wchar_t));
        wcscat(out, ext);
    }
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
    {
        uLongf compressed_bound = compressBound((uLong)raw.size);
        int zret;
        buffer_reserve(&zlib, (size_t)compressed_bound + 1);
        zret = compress2(zlib.data, &compressed_bound, raw.data, (uLong)raw.size, Z_BEST_COMPRESSION);
        if (zret != Z_OK) die("zlib compress2 failed for png");
        zlib.size = (size_t)compressed_bound;
    }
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
    memset(out_png, 0, sizeof(*out_png));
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

static bool is_power_of_two_int(int value) {
    return value > 0 && (value & (value - 1)) == 0;
}

static bool extract_geometry_description(const uint8_t *stage2, size_t section_start, size_t section_end, GeometryDescription *out) {
    static const char prefix[] = "geometry.";
    size_t pos;
    memset(out, 0, sizeof(*out));
    if (section_end <= section_start || section_end > SIZE_MAX - sizeof(prefix)) return false;
    for (pos = section_start + 1; pos + sizeof(prefix) - 1 < section_end; ++pos) {
        size_t name_len, name_start, after, i;
        float tw, th, vbh, vbw, hs, ws;
        int tex_w, tex_h;
        if (memcmp(stage2 + pos, prefix, sizeof(prefix) - 1) != 0) continue;
        name_len = stage2[pos - 1];
        name_start = pos - 1;
        if (name_len < 9 || name_len > 64) continue;
        if (name_start + 1 + name_len + 29 > section_end) continue;
        for (i = 0; i < name_len; ++i) {
            unsigned char ch = stage2[pos + i];
            if (!(isalnum(ch) || ch == '.' || ch == '_' || ch == '-')) break;
            out->identifier[i] = (char)ch;
        }
        if (i != name_len) continue;
        out->identifier[name_len] = 0;
        after = pos + name_len;
        tw = read_f32_le(stage2 + after);
        th = read_f32_le(stage2 + after + 4);
        if (!(tw == tw && th == th && tw >= 8.0f && tw <= 8192.0f && th >= 8.0f && th <= 8192.0f)) continue;
        tex_w = (int)tw;
        tex_h = (int)th;
        if ((float)tex_w != tw || (float)tex_h != th || !is_power_of_two_int(tex_w) || !is_power_of_two_int(tex_h)) continue;
        vbh = read_f32_le(stage2 + after + 8);
        vbw = read_f32_le(stage2 + after + 12);
        out->visible_bounds_offset[0] = 0.0f;
        out->visible_bounds_offset[1] = 0.0f;
        out->visible_bounds_offset[2] = 0.0f;
        if (stage2[after + 16] == 3 && after + 29 <= section_end) {
            out->visible_bounds_offset[0] = read_f32_le(stage2 + after + 17);
            out->visible_bounds_offset[1] = read_f32_le(stage2 + after + 21);
            out->visible_bounds_offset[2] = read_f32_le(stage2 + after + 25);
        }
        out->visible_bounds_width = (vbw == vbw && vbw > 0.0f && vbw < 10000.0f) ? vbw : 32.0f;
        out->visible_bounds_height = (vbh == vbh && vbh > 0.0f && vbh < 10000.0f) ? vbh : 32.0f;
        for (i = 0; i < 3; ++i) {
            float v = out->visible_bounds_offset[i];
            if (!(v == v && v > -10000.0f && v < 10000.0f)) out->visible_bounds_offset[i] = 0.0f;
        }
        out->texture_width = tex_w;
        out->texture_height = tex_h;
        if (after + 37 <= section_end) {
            hs = read_f32_le(stage2 + after + 29);
            ws = read_f32_le(stage2 + after + 33);
            if (hs == hs && hs > 0.01f && hs < 100.0f) {
                out->has_ysm_height_scale = true;
                out->ysm_height_scale = hs;
            }
            if (ws == ws && ws > 0.01f && ws < 100.0f) {
                out->has_ysm_width_scale = true;
                out->ysm_width_scale = ws;
            }
        }
        out->present = true;
        return true;
    }
    return false;
}

static bool read_varint(const uint8_t *data, size_t size, size_t *pos, uint32_t *value) {
    uint32_t out = 0;
    unsigned shift = 0;
    while (*pos < size) {
        uint8_t b = data[(*pos)++];
        if (shift < 32)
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

static bool extract_hashed_payload(const uint8_t *stage2, size_t size, const char *sha256_hex, const uint8_t **out_payload, size_t *out_size) {
    const uint8_t *hit;
    size_t pos;
    uint32_t payload_size;
    if (!sha256_hex || !sha256_hex[0]) return false;
    hit = find_ascii_bytes(stage2, size, sha256_hex);
    if (!hit) return false;
    pos = (size_t)(hit - stage2) + 64;
    if (!read_varint(stage2, size, &pos, &payload_size) || pos + payload_size > size) return false;
    *out_payload = stage2 + pos;
    *out_size = payload_size;
    return true;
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
    size_t len = strlen(name), i, w = 0, start = 0;
    char *out = (char *)xmalloc(len * 2 + 16);
    for (i = 0; i < len; ++i) {
        unsigned char ch = (unsigned char)name[i];
        if (ch == 0xc2 && i + 1 < len && (unsigned char)name[i + 1] == 0xa7) { i += 1; continue; }
        out[w++] = (isalnum(ch) || ch == '_' || ch == '-' || ch == '.' || ch == ' ') ? (char)ch : '_';
    }
    while (start < w && (out[start] == '.' || out[start] == ' ' || out[start] == '_')) start++;
    while (w > 0 && (out[w - 1] == '.' || out[w - 1] == ' ' || out[w - 1] == '_')) w--;
    if (start > 0 && start < w) {
        memmove(out, out + start, w - start);
        w -= start;
    } else if (start >= w) {
        w = 0;
    }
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

static bool match_inline_named_texture_token(const uint8_t *data, size_t size, size_t pos, char *name_out, size_t name_out_cap, size_t *token_len_out) {
    size_t cursor = pos, body_len = 0, total_len;
    bool leading_sep = false, trailing_sep = false;
    if (cursor >= size) return false;
    if (data[cursor] == '/' || data[cursor] == '\\') {
        leading_sep = true;
        cursor++;
    }
    if (cursor >= size || !(isalnum(data[cursor]) || data[cursor] == '_')) return false;
    while (cursor + body_len < size && body_len < 48 && is_ascii_name_char_ext(data[cursor + body_len])) body_len++;
    if (body_len < 3) return false;
    total_len = (cursor - pos) + body_len;
    if (pos + total_len < size && (data[pos + total_len] == '/' || data[pos + total_len] == '\\')) {
        trailing_sep = true;
        total_len++;
    }
    if (!(leading_sep || trailing_sep || is_ascii_name_char_ext(data[pos]))) return false;
    if (total_len + 1 > name_out_cap) return false;
    memcpy(name_out, data + pos, total_len);
    name_out[total_len] = 0;
    *token_len_out = total_len;
    return true;
}

static void extract_inline_named_rgba_textures(const uint8_t *stage2, size_t stage2_size, const wchar_t *restored_dir, ResourceRecord **records, size_t *record_count, size_t *record_cap) {
    size_t *seen = NULL, seen_count = 0, seen_cap = 0, i;
    int variant = 0;
    for (i = 0; i < stage2_size; ++i) {
        size_t len = 0, pos, data_pos, header_start; uint32_t data_size; int width = 0, height = 0; size_t sample_count = 0, opaque_hits = 0;
        char name[64], *safe_name, rel[512]; wchar_t *path; Buffer png; ResourceRecord record;
        bool explicit_wrapped = false;
        if (!match_inline_named_texture_token(stage2, stage2_size, i, name, sizeof(name), &len)) continue;
        explicit_wrapped = (name[0] == '/' || name[0] == '\\' || name[len - 1] == '/' || name[len - 1] == '\\');
        pos = i + len;
        data_size = 0;
        data_pos = 0;
        if (read_varint(stage2, stage2_size, &pos, &data_size) &&
            infer_square_texture_size(data_size, &width, &height) &&
            width <= 2048 && height <= 2048 &&
            data_size >= (uint32_t)(256 * 256 * 4)) {
            data_pos = pos;
        }
        if ((!data_pos || data_pos + data_size > stage2_size) && explicit_wrapped) {
            for (header_start = i > 10 ? i - 10 : 0; header_start < i; ++header_start) {
                size_t probe = header_start;
                uint32_t w = 0, h = 0;
                if (!read_varint(stage2, stage2_size, &probe, &w) || !read_varint(stage2, stage2_size, &probe, &h)) continue;
                if (probe + 2 != i) continue;
                if (stage2[probe] != 0 || stage2[probe + 1] != (uint8_t)len) continue;
                if (!(w >= 16 && w <= 4096 && h >= 16 && h <= 4096 && w == h)) continue;
                if ((uint64_t)w * (uint64_t)h * 4ull < 256ull * 256ull * 4ull || (uint64_t)w * (uint64_t)h * 4ull > 2048ull * 2048ull * 4ull) continue;
                width = (int)w;
                height = (int)h;
                data_size = w * h * 4u;
                data_pos = i + len;
                break;
            }
        }
        if (!data_pos || data_pos + data_size > stage2_size || buffer_contains_size_t(seen, seen_count, data_pos)) continue;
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

