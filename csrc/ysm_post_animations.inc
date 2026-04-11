static void free_anim_scalar(AnimScalarValue *value) {
    free(value->svalue);
    memset(value, 0, sizeof(*value));
}

static void free_anim_track(AnimTrack *track) {
    size_t k, c;
    for (k = 0; k < track->key_count; ++k) {
        for (c = 0; c < 3; ++c) {
            free_anim_scalar(&track->keys[k].post[c]);
            free_anim_scalar(&track->keys[k].pre[c]);
        }
    }
    free(track->keys);
    free(track->kind);
    memset(track, 0, sizeof(*track));
}

static void free_animation_record(AnimationRecord *record) {
    size_t i, j;
    free(record->name);
    for (i = 0; i < record->parsed_bone_count; ++i) {
        free(record->bones[i].name);
        for (j = 0; j < record->bones[i].track_count; ++j)
            free_anim_track(&record->bones[i].tracks[j]);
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

static bool plausible_animation_name_cstr(const char *name) {
    bool has_alnum = false;
    bool all_hex = true;
    size_t len = 0;
    size_t i;
    if (!name || !name[0]) return false;
    for (i = 0; name[i]; ++i) {
        unsigned char ch = (unsigned char)name[i];
        len++;
        if (isalnum(ch) || ch >= 0x80) has_alnum = true;
        else if (!(ch == '_' || ch == ':' || ch == '.' || ch == '$' || ch == '-')) return false;
        if (!(isdigit(ch) || (ch >= 'a' && ch <= 'f'))) all_hex = false;
    }
    if (len == 64 && all_hex) return false;
    return has_alnum;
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

static bool quick_animation_header_prefilter(const uint8_t *data, size_t pos, size_t end) {
    size_t name_len, header_end, loop_off, zero_off;
    unsigned char first_ch;
    if (pos >= end) return false;
    name_len = data[pos];
    if (name_len < 3 || name_len > 96) return false;
    header_end = pos + 1 + name_len + 9;
    if (header_end > end) return false;
    first_ch = data[pos + 1];
    if (!((first_ch >= 'a' && first_ch <= 'z') ||
          (first_ch >= 'A' && first_ch <= 'Z') ||
          first_ch == '_' ||
          (first_ch >= '0' && first_ch <= '9') ||
          first_ch >= 0x80)) return false;
    loop_off = pos + 1 + name_len + 4;
    if (data[loop_off] < 1 || data[loop_off] > 3) return false;
    zero_off = loop_off + 1;
    if (data[zero_off + 1] != 0 || data[zero_off + 2] != 0 || data[zero_off + 3] != 0) return false;
    return data[zero_off] <= 1;
}

static bool looks_like_animation_header(const uint8_t *data, size_t pos, size_t end) {
    size_t probe = pos;
    char *name = NULL, *first_bone = NULL;
    uint8_t loop_mode;
    uint32_t zero, bone_count;
    float length;
    bool ok = false;
    if (pos >= end) return false;
    if (!anim_read_name(data, end, &probe, &name)) goto done;
    if (!plausible_animation_name_cstr(name)) goto done;
    if (!anim_read_f32(data, end, &probe, &length)) goto done;
    if (!anim_read_u8(data, end, &probe, &loop_mode)) goto done;
    if (!anim_read_u32(data, end, &probe, &zero)) goto done;
    if (!read_varint(data, end, &probe, &bone_count)) goto done;
    if (!(loop_mode == 1 || loop_mode == 2 || loop_mode == 3)) goto done;
    if (!(zero == 0 || zero == 1)) goto done;
    if (bone_count > 512) goto done;
    if (!(length == length)) goto done;
    if (!(length == INFINITY || (length >= 0.0f && length <= 1000000000.0f))) goto done;
    if (bone_count > 0) {
        if (!anim_read_name(data, end, &probe, &first_bone)) goto done;
        if (!plausible_animation_name_cstr(first_bone)) goto done;
    }
    if (probe > end) goto done;
    ok = true;
done:
    free(name);
    free(first_bone);
    return ok;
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
        free_anim_track(out);
    }
    *pos = saved;
    if (!read_varint(data, size, pos, &dense_count)) return false;
    if (!parse_track_with_count(data, size, pos, kind, dense_count, out)) {
        free_anim_track(out);
        return false;
    }
    *present = dense_count != 0;
    return true;
}

static bool parse_animation_at(const uint8_t *data, size_t size, size_t start, size_t end, AnimationRecord *out) {
    size_t pos = start;
    uint32_t bone_count = 0;
    size_t bone_idx;
    memset(out, 0, sizeof(*out));
    out->offset = start;
    if (!anim_read_name(data, size, &pos, &out->name)) goto fail;
    if (!plausible_animation_name_cstr(out->name)) goto fail;
    if (!anim_read_f32(data, size, &pos, &out->length)) goto fail;
    if (!anim_read_u8(data, size, &pos, &out->loop_mode)) goto fail;
    if (!anim_read_u32(data, size, &pos, &out->zero)) goto fail;
    if (!read_varint(data, size, &pos, &bone_count)) goto fail;
    if (bone_count > 512) goto fail;
    out->bone_count = (uint8_t)(bone_count <= 255 ? bone_count : 255);
    out->bones = (AnimBone *)xcalloc(bone_count ? bone_count : 1, sizeof(AnimBone));
    for (bone_idx = 0; bone_idx < bone_count; ++bone_idx) {
        AnimTrack track;
        bool present;
        if (bone_idx > 0 && looks_like_animation_header(data, pos, end)) break;
        if (!anim_read_name(data, size, &pos, &out->bones[bone_idx].name)) goto fail;
        out->bones[bone_idx].tracks = (AnimTrack *)xcalloc(3, sizeof(AnimTrack));
        out->bones[bone_idx].track_count = 0;
        out->parsed_bone_count++;
        if (!parse_track(data, size, &pos, "rotation", &track, &present)) goto fail;
        if (present) out->bones[bone_idx].tracks[out->bones[bone_idx].track_count++] = track;
        if (!parse_track(data, size, &pos, "position", &track, &present)) goto fail;
        if (present) out->bones[bone_idx].tracks[out->bones[bone_idx].track_count++] = track;
        if (!parse_track(data, size, &pos, "scale", &track, &present)) goto fail;
        if (present) out->bones[bone_idx].tracks[out->bones[bone_idx].track_count++] = track;
        if (pos > end) goto fail;
        if (looks_like_animation_header(data, pos, end)) break;
    }
    out->end_offset = pos;
    return true;
fail:
    free_animation_record(out);
    memset(out, 0, sizeof(*out));
    return false;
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

static char *animation_export_filename_dup_local(const char *label) {
    char buffer[256];
    if (!label || !label[0]) return dup_str("section.animation.json");
    if (strcmp(label, "fp_arm") == 0) return dup_str("fp.arm.animation.json");
    snprintf(buffer, sizeof(buffer), "%s.animation.json", label);
    return dup_str(buffer);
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

static void write_animation_outputs(const wchar_t *section_dir, const AnimationRecord *records, size_t record_count, const char *section_name, size_t section_start, size_t section_end, const char *hash_hex, const char *mode) {
    wchar_t *raw_path = path_join(section_dir, L"raw.json");
    wchar_t *bedrock_path = path_join(section_dir, L"bedrock.animation.json");
    wchar_t *manifest_path = path_join(section_dir, L"manifest.json");
    wchar_t *export_dir = dup_wstr(section_dir);
    wchar_t *export_path = NULL;
    char *export_name_u8 = animation_export_filename_dup_local(section_name);
    wchar_t *export_name = utf8_to_wide(export_name_u8);
    FILE *fp;
    size_t i, j, k;
    wchar_t *slash = wcsrchr(export_dir, L'\\');
    wchar_t *slash2 = wcsrchr(export_dir, L'/');
    if (slash2 && (!slash || slash2 > slash)) slash = slash2;
    if (slash) *slash = 0;
    export_path = path_join(export_dir, export_name);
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
    copy_file_w(bedrock_path, export_path);

    fp = _wfopen(manifest_path, L"wb");
    if (!fp) die("failed to open animation manifest");
    fprintf(fp, "{\n  \"section_name\": ");
    json_write_string(fp, section_name);
    fprintf(fp, ",\n  \"section_start\": %zu,\n  \"section_end\": %zu,\n  \"parsed_count\": %zu", section_start, section_end, record_count);
    if (hash_hex && hash_hex[0]) {
        fprintf(fp, ",\n  \"hash_hex\": ");
        json_write_string(fp, hash_hex);
    }
    if (mode && mode[0]) {
        fprintf(fp, ",\n  \"mode\": ");
        json_write_string(fp, mode);
    }
    fprintf(fp, ",\n  \"parsed_names\": [");
    for (i = 0; i < record_count; ++i) {
        if (i) fprintf(fp, ", ");
        json_write_string(fp, records[i].name);
    }
    fprintf(fp, "]\n}\n");
    fclose(fp);
    free(raw_path);
    free(bedrock_path);
    free(manifest_path);
    free(export_dir);
    free(export_path);
    free(export_name);
    free(export_name_u8);
}

static size_t recover_animation_records_in_section(const uint8_t *stage2, size_t size, size_t section_start, size_t section_end, AnimationRecord **out_records) {
    size_t pos = section_start, probe;
    AnimationRecord *records = NULL;
    size_t record_count = 0, record_cap = 0;
    size_t *range_starts = NULL, *range_ends = NULL;
    size_t range_count = 0, range_cap = 0;
    size_t *seen_offsets = NULL, seen_count = 0, seen_cap = 0;
    if (section_start >= section_end) {
        *out_records = NULL;
        return 0;
    }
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
        if (seen_count == seen_cap) {
            seen_cap = seen_cap ? seen_cap * 2 : 8;
            seen_offsets = (size_t *)xrealloc(seen_offsets, seen_cap * sizeof(size_t));
        }
        range_starts[range_count] = rec.offset;
        range_ends[range_count] = rec.end_offset;
        range_count++;
        seen_offsets[seen_count++] = rec.offset;
        pos = rec.end_offset;
        while (pos < section_end && stage2[pos] == 0) pos++;
    }
    for (probe = section_start; probe + 12 < section_end; ++probe) {
        AnimationRecord rec;
        bool duplicate = false;
        size_t k;
        if (!quick_animation_header_prefilter(stage2, probe, section_end)) continue;
        if (!looks_like_animation_header(stage2, probe, section_end)) continue;
        if (offset_in_ranges(probe, range_starts, range_ends, range_count)) continue;
        for (k = 0; k < seen_count; ++k) if (seen_offsets[k] == probe) { duplicate = true; break; }
        if (duplicate) continue;
        if (!parse_animation_at(stage2, size, probe, section_end, &rec)) continue;
        duplicate = false;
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
        if (range_count == range_cap) {
            range_cap = range_cap ? range_cap * 2 : 8;
            range_starts = (size_t *)xrealloc(range_starts, range_cap * sizeof(size_t));
            range_ends = (size_t *)xrealloc(range_ends, range_cap * sizeof(size_t));
        }
        if (seen_count == seen_cap) {
            seen_cap = seen_cap ? seen_cap * 2 : 8;
            seen_offsets = (size_t *)xrealloc(seen_offsets, seen_cap * sizeof(size_t));
        }
        range_starts[range_count] = rec.offset;
        range_ends[range_count] = rec.end_offset;
        range_count++;
        seen_offsets[seen_count++] = rec.offset;
    }
    for (probe = 0; probe + 1 < record_count; ++probe) {
        size_t k;
        for (k = probe + 1; k < record_count; ++k) {
            if (records[k].offset < records[probe].offset) {
                AnimationRecord tmp = records[probe];
                records[probe] = records[k];
                records[k] = tmp;
            }
        }
    }
    free(range_starts);
    free(range_ends);
    free(seen_offsets);
    *out_records = records;
    return record_count;
}

static size_t scan_all_animation_records(const uint8_t *stage2, size_t size, AnimationRecord **out_records) {
    AnimationRecord *records = NULL;
    size_t record_count = 0, record_cap = 0;
    size_t *range_starts = NULL, *range_ends = NULL;
    size_t range_count = 0, range_cap = 0;
    size_t *seen_offsets = NULL, seen_count = 0, seen_cap = 0;
    size_t probe;
    for (probe = 0; probe + 12 < size; ++probe) {
        AnimationRecord rec;
        bool duplicate = false;
        size_t k;
        if (!quick_animation_header_prefilter(stage2, probe, size)) continue;
        if (!looks_like_animation_header(stage2, probe, size)) continue;
        if (offset_in_ranges(probe, range_starts, range_ends, range_count)) continue;
        for (k = 0; k < seen_count; ++k) if (seen_offsets[k] == probe) { duplicate = true; break; }
        if (duplicate) continue;
        if (!parse_animation_at(stage2, size, probe, size, &rec)) continue;
        if (record_count == record_cap) {
            record_cap = record_cap ? record_cap * 2 : 32;
            records = (AnimationRecord *)xrealloc(records, record_cap * sizeof(AnimationRecord));
        }
        records[record_count++] = rec;
        if (range_count == range_cap) {
            range_cap = range_cap ? range_cap * 2 : 32;
            range_starts = (size_t *)xrealloc(range_starts, range_cap * sizeof(size_t));
            range_ends = (size_t *)xrealloc(range_ends, range_cap * sizeof(size_t));
        }
        if (seen_count == seen_cap) {
            seen_cap = seen_cap ? seen_cap * 2 : 32;
            seen_offsets = (size_t *)xrealloc(seen_offsets, seen_cap * sizeof(size_t));
        }
        range_starts[range_count] = rec.offset;
        range_ends[range_count] = rec.end_offset;
        range_count++;
        seen_offsets[seen_count++] = rec.offset;
    }
    for (probe = 0; probe + 1 < record_count; ++probe) {
        size_t k;
        for (k = probe + 1; k < record_count; ++k) {
            if (records[k].offset < records[probe].offset) {
                AnimationRecord tmp = records[probe];
                records[probe] = records[k];
                records[k] = tmp;
            }
        }
    }
    free(range_starts);
    free(range_ends);
    free(seen_offsets);
    *out_records = records;
    return record_count;
}

static void write_animation_manifest(const wchar_t *manifest_path, const AnimationRecoveryResult *result) {
    FILE *manifest_fp = _wfopen(manifest_path, L"wb");
    size_t i, emitted = 0, total_emitted = 0;
    if (!manifest_fp) die("failed to open animations manifest");
    for (i = 0; i < result->section_count; ++i) if (result->sections[i].parsed_count > 0) total_emitted++;
    fprintf(manifest_fp, "{\n  \"sections\": [");
    for (i = 0; i < result->section_count; ++i) {
        if (result->sections[i].parsed_count == 0) continue;
        if (emitted++) fprintf(manifest_fp, ", ");
        json_write_string(manifest_fp, result->sections[i].label ? result->sections[i].label : "");
    }
    fprintf(manifest_fp, "],\n  \"section_count\": %zu,\n  \"animation_count\": %zu,\n  \"section_infos\": [\n", total_emitted, result->animation_count);
    emitted = 0;
    for (i = 0; i < result->section_count; ++i) {
        if (result->sections[i].parsed_count == 0) continue;
        fprintf(manifest_fp, "    {\n      \"label\": ");
        json_write_string(manifest_fp, result->sections[i].label ? result->sections[i].label : "");
        fprintf(manifest_fp, ",\n      \"group_kind\": ");
        json_write_string(manifest_fp,
            result->sections[i].group_kind == SHA_GROUP_PROJECTILE ? "projectile" :
            result->sections[i].group_kind == SHA_GROUP_VEHICLE ? "vehicle" :
            result->sections[i].group_kind == SHA_GROUP_PLAYER ? "player" : "global");
        fprintf(manifest_fp, ",\n      \"hash_hex\": ");
        json_write_string(manifest_fp, result->sections[i].hash_hex);
        fprintf(manifest_fp, ",\n      \"section_start\": %zu,\n      \"section_end\": %zu,\n      \"parsed_count\": %zu,\n      \"mode\": ", result->sections[i].section_start, result->sections[i].section_end, result->sections[i].parsed_count);
        json_write_string(manifest_fp, result->sections[i].mode);
        emitted++;
        fprintf(manifest_fp, "\n    }%s\n", emitted < total_emitted ? "," : "");
    }
    fprintf(manifest_fp, "  ]\n}\n");
    fclose(manifest_fp);
}

static bool name_has_numeric_suffix_after_prefix(const char *name, const char *prefix) {
    size_t len = strlen(prefix), i = len;
    if (strncmp(name, prefix, len) != 0 || !name[len]) return false;
    for (; name[i]; ++i) if (!isdigit((unsigned char)name[i])) return false;
    return true;
}

static bool matches_extra_animation_name(const char *name) {
    const char *p;
    if (name_has_numeric_suffix_after_prefix(name, "default_anim")) return true;
    if (name_has_numeric_suffix_after_prefix(name, "ex_anim")) return true;
    if (name_has_numeric_suffix_after_prefix(name, "extra")) return true;
    if (name_has_numeric_suffix_after_prefix(name, "face_anim")) return true;
    if (name_has_numeric_suffix_after_prefix(name, "pose")) return true;
    if (strncmp(name, "model_", 6) == 0 && name[6]) return true;
    if (strncmp(name, "custom_pose", 11) == 0) {
        p = name + 11;
        return !*p || (*p == '_' && p[1]);
    }
    if (strncmp(name, "custom_anim", 11) == 0) {
        p = name + 11;
        if (!isdigit((unsigned char)*p)) return false;
        while (*p && isdigit((unsigned char)*p)) p++;
        return !*p || (*p == '_' && p[1]);
    }
    return false;
}

static bool is_arm_action_name(const char *name) {
    static const char *prefixes[] = {
        "bow_mainhand_", "bow_offhand_", "hold_mainhand$", "hold_mainhand:", "hold_offhand$", "hold_offhand:", "swing$minecraft:",
        "swing:", "swing_offhand:", "use_mainhand$", "use_mainhand:", "use_offhand$", "use_offhand:"
    };
    size_t i;
    if (strcmp(name, "normal_attack") == 0 || strncmp(name, "sword_", 6) == 0) return true;
    for (i = 0; i < sizeof(prefixes) / sizeof(prefixes[0]); ++i) if (strncmp(name, prefixes[i], strlen(prefixes[i])) == 0) return true;
    return false;
}

static bool is_main_hint_name(const char *name) {
    static const char *tokens[] = {
        "attack", "boat", "climb", "death", "elytra", "fall", "fly", "gui", "head:", "idle",
        "injured", "jump", "ladder", "ride", "riptide", "run", "sit", "sleep", "sneak", "suit",
        "swing_hand", "swing_offhand", "swim", "use_mainhand", "use_offhand", "walk"
    };
    size_t i;
    if (name_has_numeric_suffix_after_prefix(name, "pre_parallel")) return true;
    if (strcmp(name, "use_mainhand:gohei") == 0) return false;
    for (i = 0; i < sizeof(tokens) / sizeof(tokens[0]); ++i) if (strstr(name, tokens[i]) != NULL) return true;
    return false;
}

static bool is_tlm_like_name(const char *name) {
    if (strcmp(name, "use_mainhand:gohei") == 0) return true;
    if (strstr(name, "touhou_little_maid") != NULL) return true;
    if (strcmp(name, "——控制器动画——") == 0) return false;
    if (name_has_numeric_suffix_after_prefix(name, "parallel") || name_has_numeric_suffix_after_prefix(name, "pre_parallel")) return false;
    if (matches_extra_animation_name(name)) return false;
    if (is_arm_action_name(name) || is_main_hint_name(name)) return false;
    if (strchr(name, ':') != NULL && strcmp(name, "use_mainhand:gohei") != 0) return false;
    {
        size_t i;
        bool have_alnum = false;
        for (i = 0; name[i]; ++i) {
            unsigned char ch = (unsigned char)name[i];
            if (isalnum(ch) || ch == '_' || ch == '$' || ch == '-') {
                if (isalnum(ch)) have_alnum = true;
                continue;
            }
            return false;
        }
        return have_alnum && strlen(name) >= 3;
    }
}

static const char *explicit_record_section(const char *name) {
    if (strcmp(name, "air") == 0 || strcmp(name, "fire") == 0 || strcmp(name, "ground") == 0 || strcmp(name, "water") == 0) return "arrow";
    if (strncmp(name, "tac:", 4) == 0) return "tac";
    if (strncmp(name, "carryon:", 8) == 0) return "carryon";
    if (strncmp(name, "parcool:", 8) == 0) return "parcool";
    if (strncmp(name, "swem:", 5) == 0) return "swem";
    if (strncmp(name, "iss:", 4) == 0) return "iss";
    if (strstr(name, "slashblade") != NULL) return "slashblade";
    if (matches_extra_animation_name(name)) return "extra";
    if (strcmp(name, "——控制器动画——") == 0) return "marker";
    return NULL;
}

static const char *record_segment_hint(const char *name) {
    const char *explicit = explicit_record_section(name);
    if (explicit) return explicit;
    if (is_arm_action_name(name)) return "arm";
    if (is_main_hint_name(name)) return "main";
    if (name_has_numeric_suffix_after_prefix(name, "parallel")) return "parallel";
    if (is_tlm_like_name(name)) return "tlm";
    return NULL;
}

static bool result_has_animation_label(const AnimationRecoveryResult *result, const char *label) {
    size_t i;
    if (!result || !label) return false;
    for (i = 0; i < result->section_count; ++i) {
        if (result->sections[i].label && strcmp(result->sections[i].label, label) == 0) return true;
    }
    return false;
}

static bool record_matches_section_label(const char *section_label, const char *name, bool have_fp_arm) {
    const char *explicit = explicit_record_section(name);
    if (strcmp(section_label, "slashblade") == 0) return explicit && strcmp(explicit, "slashblade") == 0;
    if (strcmp(section_label, "tac") == 0) return explicit && strcmp(explicit, "tac") == 0;
    if (strcmp(section_label, "carryon") == 0) return explicit && strcmp(explicit, "carryon") == 0;
    if (strcmp(section_label, "parcool") == 0) return explicit && strcmp(explicit, "parcool") == 0;
    if (strcmp(section_label, "swem") == 0) return explicit && strcmp(explicit, "swem") == 0;
    if (strcmp(section_label, "iss") == 0) return explicit && strcmp(explicit, "iss") == 0;
    if (strcmp(section_label, "extra") == 0) return matches_extra_animation_name(name);
    if (strcmp(section_label, "arm") == 0) return is_arm_action_name(name);
    if (strcmp(section_label, "tlm") == 0) return is_tlm_like_name(name);
    if (strcmp(section_label, "fp_arm") == 0) return name_has_numeric_suffix_after_prefix(name, "parallel");
    if (strcmp(section_label, "arrow") == 0) {
        if (explicit && strcmp(explicit, "arrow") == 0) return true;
        if (name_has_numeric_suffix_after_prefix(name, "parallel") && !have_fp_arm) return true;
        return false;
    }
    if (strcmp(section_label, "main") == 0) {
        if (is_main_hint_name(name)) return true;
        if (name_has_numeric_suffix_after_prefix(name, "pre_parallel")) return true;
        if (name_has_numeric_suffix_after_prefix(name, "parallel")) return true;
        if (strncmp(name, "passenger$", 10) == 0) return true;
        if (strncmp(name, "——", strlen("——")) == 0) return true;
        if (strstr(name, "物理") != NULL || strstr(name, "眨眼") != NULL || strstr(name, "尾巴") != NULL || strstr(name, "裙子") != NULL || strstr(name, "头发") != NULL) return true;
        return false;
    }
    return explicit && strcmp(explicit, section_label) == 0;
}

static void collect_anim_chunk_features(AnimationRecord *records, size_t count, AnimChunkFeatures *out) {
    size_t i;
    memset(out, 0, sizeof(*out));
    out->total = count;
    for (i = 0; i < count; ++i) {
        const char *name = records[i].name;
        const char *label = explicit_record_section(name);
        if (label) {
            if (strcmp(label, "arrow") == 0) out->explicit_arrow_count++;
            else if (strcmp(label, "tac") == 0) out->explicit_tac_count++;
            else if (strcmp(label, "carryon") == 0) out->explicit_carryon_count++;
            else if (strcmp(label, "parcool") == 0) out->explicit_parcool_count++;
            else if (strcmp(label, "swem") == 0) out->explicit_swem_count++;
            else if (strcmp(label, "iss") == 0) out->explicit_iss_count++;
            else if (strcmp(label, "slashblade") == 0) out->explicit_slashblade_count++;
            else if (strcmp(label, "extra") == 0) out->explicit_extra_count++;
            else if (strcmp(label, "marker") == 0) out->marker_count++;
        }
        if (strcmp(name, "air") == 0 || strcmp(name, "fire") == 0 || strcmp(name, "ground") == 0 || strcmp(name, "water") == 0) out->arrow_env_count++;
        if (name_has_numeric_suffix_after_prefix(name, "parallel")) out->parallel_count++;
        if (name_has_numeric_suffix_after_prefix(name, "pre_parallel")) out->pre_parallel_count++;
        if (matches_extra_animation_name(name)) out->extra_like_count++;
        if (is_arm_action_name(name)) out->arm_action_count++;
        if (is_main_hint_name(name)) out->main_hint_count++;
        if (is_tlm_like_name(name)) out->tlm_like_count++;
        if (records[i].bone_count == 0) out->zero_bone_count++;
    }
}

static const char *choose_explicit_chunk_label(const AnimChunkFeatures *f) {
    const char *best = NULL;
    size_t best_count = 0;
    struct { const char *label; size_t count; } items[] = {
        {"arrow", f->explicit_arrow_count}, {"tac", f->explicit_tac_count}, {"carryon", f->explicit_carryon_count},
        {"parcool", f->explicit_parcool_count}, {"swem", f->explicit_swem_count}, {"iss", f->explicit_iss_count},
        {"slashblade", f->explicit_slashblade_count}, {"extra", f->explicit_extra_count}
    };
    size_t i;
    for (i = 0; i < sizeof(items) / sizeof(items[0]); ++i) {
        if (items[i].count > best_count) {
            best = items[i].label;
            best_count = items[i].count;
        }
    }
    return best;
}

static bool chunk_hints_compatible(const char *left, const char *right) {
    if (!left || !right || strcmp(left, right) == 0) return true;
    if ((strcmp(left, "arrow") == 0 && strcmp(right, "parallel") == 0) || (strcmp(left, "parallel") == 0 && strcmp(right, "arrow") == 0)) return true;
    if ((strcmp(left, "main") == 0 && strcmp(right, "parallel") == 0) || (strcmp(left, "parallel") == 0 && strcmp(right, "main") == 0)) return true;
    return false;
}

static const char *classify_ambiguous_chunk(const AnimChunkFeatures *f, const char *prev_label, const char *next_label, const AnimChunkFeatures *prev_f, const AnimChunkFeatures *next_f, size_t chunk_index, size_t chunk_count) {
    size_t parallel_total = f->parallel_count + f->pre_parallel_count;
    if (f->marker_count == f->total) {
        if (prev_label && strcmp(prev_label, "misc") != 0) return prev_label;
        if (next_label && strcmp(next_label, "misc") != 0) return next_label;
        return "misc";
    }
    if (f->arrow_env_count > 0) return "arrow";
    if (f->extra_like_count >= ((f->total / 3) > 2 ? (f->total / 3) : 2)) return "extra";
    if (f->arm_action_count >= ((f->total + 1) / 3 > 3 ? (f->total + 1) / 3 : 3)) return "arm";
    if (f->pre_parallel_count > 0 || f->main_hint_count >= ((f->total / 4) > 3 ? (f->total / 4) : 3)) return "main";
    if (parallel_total == f->total && f->total > 0) {
        if (prev_f && prev_f->arrow_env_count > 0) return "arrow";
        if (next_f && next_f->pre_parallel_count > 0) return "main";
        if (next_f && next_f->main_hint_count >= 2) return "main";
        if (prev_label && (strcmp(prev_label, "main") == 0 || strcmp(prev_label, "arrow") == 0)) return prev_label;
        if (next_label && (strcmp(next_label, "main") == 0 || strcmp(next_label, "arrow") == 0)) return next_label;
        if (prev_f && prev_f->tlm_like_count >= ((prev_f->total / 2) > 3 ? (prev_f->total / 2) : 3)) return "fp_arm";
        if (prev_label && (strcmp(prev_label, "tlm") == 0 || strcmp(prev_label, "swem") == 0 || strcmp(prev_label, "parcool") == 0 || strcmp(prev_label, "carryon") == 0 || strcmp(prev_label, "iss") == 0 || strcmp(prev_label, "tac") == 0 || strcmp(prev_label, "extra") == 0)) return "fp_arm";
        if (next_label && (strcmp(next_label, "tlm") == 0 || strcmp(next_label, "swem") == 0)) return "fp_arm";
        if (chunk_index + 1 == chunk_count) return "fp_arm";
        return "fp_arm";
    }
    if (f->tlm_like_count >= ((f->total / 2) > 3 ? (f->total / 2) : 3)) {
        if (chunk_index >= (chunk_count > 1 ? chunk_count / 2 : 0) || (prev_label && (strcmp(prev_label, "arm") == 0 || strcmp(prev_label, "extra") == 0 || strcmp(prev_label, "parcool") == 0 || strcmp(prev_label, "swem") == 0 || strcmp(prev_label, "carryon") == 0 || strcmp(prev_label, "iss") == 0 || strcmp(prev_label, "tac") == 0))) return "tlm";
    }
    if (f->zero_bone_count == f->total && f->total <= 2) return "misc";
    if (prev_label && next_label && strcmp(prev_label, next_label) == 0) return prev_label;
    return "misc";
}

static size_t collect_metadata_animation_labels(const char *metadata_text, char ***out_labels) {
    SourceShaEntry *entries = NULL;
    char **labels = NULL;
    size_t entry_count = 0, count = 0, cap = 0, i, j;
    if (!parse_source_sha256_entries(metadata_text, &entries, &entry_count)) {
        *out_labels = NULL;
        return 0;
    }
    for (i = 0; i < entry_count; ++i) {
        const char *label = NULL;
        bool wanted = false;
        if ((entries[i].group_kind == SHA_GROUP_PLAYER &&
             strstr(entries[i].tag, "animation-controller") == NULL &&
             ((strncmp(entries[i].tag, "animation-", 10) == 0) || strstr(entries[i].tag, "-animation") != NULL)) ||
            ((entries[i].group_kind == SHA_GROUP_PROJECTILE || entries[i].group_kind == SHA_GROUP_VEHICLE) &&
             (strcmp(entries[i].tag, "animation") == 0 || strstr(entries[i].tag, "-animation") != NULL)) ||
            (entries[i].group_kind == SHA_GROUP_GLOBAL && strstr(entries[i].tag, "-animation") != NULL && strstr(entries[i].tag, "animation-controller") == NULL)) {
            wanted = true;
        }
        if (!wanted) continue;
        label = normalize_section_label(entries[i].logical_name);
        if (!label || !label[0]) continue;
        for (j = 0; j < count; ++j) if (strcmp(labels[j], label) == 0) break;
        if (j < count) continue;
        if (count == cap) {
            cap = cap ? cap * 2 : 8;
            labels = (char **)xrealloc(labels, cap * sizeof(char *));
        }
        labels[count++] = dup_str(label);
    }
    free(entries);
    *out_labels = labels;
    return count;
}

static size_t recover_stage2_animations_generic_fallback(const uint8_t *stage2, size_t size, const char *metadata_text, const wchar_t *out_dir, AnimationRecoveryResult *out_result) {
    AnimationRecord *records = NULL;
    size_t record_count = scan_all_animation_records(stage2, size, &records);
    char **metadata_labels = NULL;
    size_t metadata_label_count = collect_metadata_animation_labels(metadata_text, &metadata_labels);
    GenericAnimChunk *chunks = NULL;
    AnimChunkFeatures *chunk_features = NULL;
    size_t chunk_count = 0, chunk_cap = 0, start = 0, i;
    wchar_t *manifest_path;
    if (record_count == 0) {
        free(records);
        for (i = 0; i < metadata_label_count; ++i) free(metadata_labels[i]);
        free(metadata_labels);
        return 0;
    }
    while (start < record_count) {
        size_t cluster_end = start + 1, seg_start, seg_end;
        while (cluster_end < record_count && records[cluster_end].offset <= records[cluster_end - 1].end_offset + 256) cluster_end++;
        seg_start = start;
        while (seg_start < cluster_end) {
            const char *current_hint = record_segment_hint(records[seg_start].name);
            seg_end = seg_start + 1;
            while (seg_end < cluster_end) {
                const char *next_hint = record_segment_hint(records[seg_end].name);
                if (!chunk_hints_compatible(current_hint, next_hint)) break;
                if (!current_hint && next_hint) current_hint = next_hint;
                seg_end++;
            }
            if (chunk_count == chunk_cap) {
                chunk_cap = chunk_cap ? chunk_cap * 2 : 8;
                chunks = (GenericAnimChunk *)xrealloc(chunks, chunk_cap * sizeof(GenericAnimChunk));
                chunk_features = (AnimChunkFeatures *)xrealloc(chunk_features, chunk_cap * sizeof(AnimChunkFeatures));
            }
            memset(&chunks[chunk_count], 0, sizeof(chunks[chunk_count]));
            chunks[chunk_count].records = records + seg_start;
            chunks[chunk_count].record_count = seg_end - seg_start;
            collect_anim_chunk_features(chunks[chunk_count].records, chunks[chunk_count].record_count, &chunk_features[chunk_count]);
            copy_trunc(chunks[chunk_count].label, sizeof(chunks[chunk_count].label), choose_explicit_chunk_label(&chunk_features[chunk_count]));
            chunk_count++;
            seg_start = seg_end;
        }
        start = cluster_end;
    }
    for (i = 0; i < chunk_count; ++i) {
        const char *prev_label = NULL, *next_label = NULL, *chosen;
        AnimChunkFeatures *prev_f = NULL, *next_f = NULL;
        size_t j;
        if (chunks[i].label[0]) continue;
        for (j = i; j-- > 0;) if (chunks[j].label[0]) { prev_label = chunks[j].label; prev_f = &chunk_features[j]; break; }
        for (j = i + 1; j < chunk_count; ++j) if (chunks[j].label[0]) { next_label = chunks[j].label; next_f = &chunk_features[j]; break; }
        chosen = classify_ambiguous_chunk(&chunk_features[i], prev_label, next_label, prev_f, next_f, i, chunk_count);
        copy_trunc(chunks[i].label, sizeof(chunks[i].label), chosen);
    }
    for (i = 0; i < chunk_count; ++i) {
        size_t parallel_total;
        const char *prev_label = NULL, *next_label = NULL;
        if (strcmp(chunks[i].label, "misc") != 0) continue;
        if (chunk_features[i].marker_count == chunk_features[i].total) {
            for (size_t j = i; j-- > 0;) if (strcmp(chunks[j].label, "misc") != 0) { prev_label = chunks[j].label; break; }
            for (size_t j = i + 1; j < chunk_count; ++j) if (strcmp(chunks[j].label, "misc") != 0) { next_label = chunks[j].label; break; }
            copy_trunc(chunks[i].label, sizeof(chunks[i].label), prev_label ? prev_label : (next_label ? next_label : "misc"));
            continue;
        }
        for (size_t j = i; j-- > 0;) if (strcmp(chunks[j].label, "misc") != 0) { prev_label = chunks[j].label; break; }
        for (size_t j = i + 1; j < chunk_count; ++j) if (strcmp(chunks[j].label, "misc") != 0) { next_label = chunks[j].label; break; }
        if (chunk_features[i].tlm_like_count >= ((chunk_features[i].total / 2) > 1 ? (chunk_features[i].total / 2) : 1) &&
            ((prev_label && strcmp(prev_label, "tlm") == 0) || (next_label && strcmp(next_label, "tlm") == 0))) {
            copy_trunc(chunks[i].label, sizeof(chunks[i].label), "tlm");
            continue;
        }
        if (chunk_features[i].arm_action_count > 0 && prev_label && strcmp(prev_label, "arm") == 0) {
            copy_trunc(chunks[i].label, sizeof(chunks[i].label), "arm");
            continue;
        }
        if (chunk_features[i].main_hint_count > chunk_features[i].arm_action_count &&
            ((prev_label && strcmp(prev_label, "main") == 0) || (next_label && strcmp(next_label, "main") == 0))) {
            copy_trunc(chunks[i].label, sizeof(chunks[i].label), "main");
            continue;
        }
        parallel_total = chunk_features[i].parallel_count + chunk_features[i].pre_parallel_count;
        if (parallel_total == chunk_features[i].total &&
            ((prev_label && strcmp(prev_label, "fp_arm") == 0) || (next_label && strcmp(next_label, "fp_arm") == 0))) {
            copy_trunc(chunks[i].label, sizeof(chunks[i].label), "fp_arm");
            continue;
        }
        if (chunk_features[i].total <= 12 && prev_label && next_label && strcmp(prev_label, next_label) == 0) {
            copy_trunc(chunks[i].label, sizeof(chunks[i].label), prev_label);
            continue;
        }
    }
    {
        size_t merged = 0;
        for (i = 0; i < chunk_count; ++i) {
            if (merged > 0 && strcmp(chunks[merged - 1].label, chunks[i].label) == 0) {
                chunks[merged - 1].record_count = (size_t)((chunks[i].records + chunks[i].record_count) - chunks[merged - 1].records);
                continue;
            }
            if (merged != i) {
                chunks[merged] = chunks[i];
                chunk_features[merged] = chunk_features[i];
            }
            merged++;
        }
        chunk_count = merged;
    }
    {
        size_t write_count = 0;
        for (i = 0; i < chunk_count; ++i) {
            bool keep = metadata_label_count == 0;
            size_t j;
            if (!chunks[i].label[0] || strcmp(chunks[i].label, "misc") == 0) continue;
            if (!keep) for (j = 0; j < metadata_label_count; ++j) if (strcmp(chunks[i].label, metadata_labels[j]) == 0) { keep = true; break; }
            if (!keep) continue;
            for (j = 0; j < write_count; ++j) {
                if (strcmp(out_result->sections[j].label, chunks[i].label) == 0) break;
            }
            if (j == write_count) {
                out_result->sections = (AnimationSectionInfo *)xrealloc(out_result->sections, (write_count + 1) * sizeof(AnimationSectionInfo));
                memset(&out_result->sections[write_count], 0, sizeof(out_result->sections[write_count]));
                out_result->sections[write_count].label = dup_str(chunks[i].label);
                out_result->sections[write_count].group_kind =
                    strcmp(chunks[i].label, "arrow") == 0 ? SHA_GROUP_PROJECTILE :
                    (strcmp(chunks[i].label, "boat") == 0 || strcmp(chunks[i].label, "chest_boat") == 0 || strcmp(chunks[i].label, "horse") == 0 || strcmp(chunks[i].label, "minecart") == 0) ? SHA_GROUP_VEHICLE :
                    SHA_GROUP_PLAYER;
                write_count++;
            }
            if (out_result->sections[j].section_start == 0 || chunks[i].records[0].offset < out_result->sections[j].section_start) out_result->sections[j].section_start = chunks[i].records[0].offset;
            if (chunks[i].records[chunks[i].record_count - 1].end_offset > out_result->sections[j].section_end) out_result->sections[j].section_end = chunks[i].records[chunks[i].record_count - 1].end_offset;
            out_result->sections[j].parsed_count += chunks[i].record_count;
            copy_trunc(out_result->sections[j].mode, sizeof(out_result->sections[j].mode), "generic_structural_scan");
        }
        out_result->section_count = write_count;
    }
    for (i = 0; i < out_result->section_count; ++i) {
        wchar_t *section_dir = utf8_to_wide(out_result->sections[i].label);
        wchar_t *joined = path_join(out_dir, section_dir);
        AnimationRecord *section_records = NULL;
        size_t section_record_count = 0;
        size_t j;
        free(section_dir);
        section_dir = joined;
        ensure_dir(section_dir);
        for (j = 0; j < chunk_count; ++j) {
            if (strcmp(chunks[j].label, out_result->sections[i].label) == 0) {
                size_t k;
                for (k = 0; k < chunks[j].record_count; ++k) {
                    section_records = (AnimationRecord *)xrealloc(section_records, (section_record_count + 1) * sizeof(AnimationRecord));
                    section_records[section_record_count++] = chunks[j].records[k];
                }
            }
        }
        write_animation_outputs(section_dir, section_records, section_record_count, out_result->sections[i].label, out_result->sections[i].section_start, out_result->sections[i].section_end, NULL, "generic_structural_scan");
        out_result->sections[i].parsed_count = section_record_count;
        out_result->animation_count += section_record_count;
        free(section_records);
        free(section_dir);
    }
    manifest_path = path_join(out_dir, L"manifest.json");
    write_animation_manifest(manifest_path, out_result);
    free(manifest_path);
    for (i = 0; i < metadata_label_count; ++i) free(metadata_labels[i]);
    free(metadata_labels);
    free(chunks);
    free(chunk_features);
    for (i = 0; i < record_count; ++i) free_animation_record(&records[i]);
    free(records);
    return out_result->animation_count;
}

static size_t recover_stage2_animations_fixed_hash(const uint8_t *stage2, size_t size, const wchar_t *out_dir, AnimationRecoveryResult *out_result) {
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
    ensure_dir(out_dir);
    memset(out_result, 0, sizeof(*out_result));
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
    if (found) out_result->sections = (AnimationSectionInfo *)xcalloc(found, sizeof(AnimationSectionInfo));
    out_result->section_count = found;
    for (i = 0; i < found; ++i) {
        size_t section_start = starts[i] + 64, section_end = (i + 1 < found) ? starts[i + 1] : size;
        AnimationRecord *records = NULL;
        size_t record_count;
        wchar_t *section_dir;
        out_result->sections[i].label = dup_str(sections[indices[i]].name);
        out_result->sections[i].group_kind = SHA_GROUP_PLAYER;
        copy_trunc(out_result->sections[i].hash_hex, sizeof(out_result->sections[i].hash_hex), sections[indices[i]].hash);
        out_result->sections[i].hash_offset = starts[i];
        out_result->sections[i].section_start = section_start;
        out_result->sections[i].section_end = section_end;
        copy_trunc(out_result->sections[i].mode, sizeof(out_result->sections[i].mode), "fixed_hash_fallback");
        record_count = recover_animation_records_in_section(stage2, size, section_start, section_end, &records);
        out_result->sections[i].parsed_count = record_count;
        section_dir = utf8_to_wide(sections[indices[i]].name);
        {
            wchar_t *joined = path_join(out_dir, section_dir);
            free(section_dir);
            section_dir = joined;
        }
        ensure_dir(section_dir);
        write_animation_outputs(section_dir, records, record_count, sections[indices[i]].name, section_start, section_end, sections[indices[i]].hash, "fixed_hash_fallback");
        total_records += record_count;
        for (j = 0; j < record_count; ++j) free_animation_record(&records[j]);
        free(records);
        free(section_dir);
    }
    out_result->animation_count = total_records;
    write_animation_manifest(manifest_path, out_result);
    free(manifest_path);
    return total_records;
}

static size_t recover_stage2_animations(const uint8_t *stage2, size_t size, const char *metadata_text, const wchar_t *out_dir, AnimationRecoveryResult *out_result) {
    SourceShaEntry *entries = NULL;
    size_t entry_count = 0, i, section_cap = 0;
    wchar_t *manifest_path;
    ensure_dir(out_dir);
    memset(out_result, 0, sizeof(*out_result));
    if (!metadata_text || !metadata_text[0] || !parse_source_sha256_entries(metadata_text, &entries, &entry_count)) {
        size_t recovered;
        free(entries);
        recovered = recover_stage2_animations_generic_fallback(stage2, size, metadata_text, out_dir, out_result);
        if (recovered == 0) return recover_stage2_animations_fixed_hash(stage2, size, out_dir, out_result);
        return recovered;
    }
    for (i = 0; i < entry_count; ++i) {
        bool wanted = false;
        const char *label;
        size_t j;
        const uint8_t *hit;
        if ((entries[i].group_kind == SHA_GROUP_PLAYER &&
             strstr(entries[i].tag, "animation-controller") == NULL &&
             ((strncmp(entries[i].tag, "animation-", 10) == 0) ||
              (strstr(entries[i].tag, "-animation") != NULL))) ||
            ((entries[i].group_kind == SHA_GROUP_PROJECTILE || entries[i].group_kind == SHA_GROUP_VEHICLE) &&
             (strcmp(entries[i].tag, "animation") == 0 || strstr(entries[i].tag, "-animation") != NULL)) ||
            (entries[i].group_kind == SHA_GROUP_GLOBAL && strstr(entries[i].tag, "-animation") != NULL && strstr(entries[i].tag, "animation-controller") == NULL)) {
            wanted = true;
        }
        if (!wanted) continue;
        label = normalize_section_label(entries[i].logical_name);
        if (!label || !label[0]) continue;
        hit = find_ascii_bytes(stage2, size, entries[i].hash_hex);
        if (!hit) continue;
        for (j = 0; j < out_result->section_count; ++j) {
            if (out_result->sections[j].hash_offset == (size_t)(hit - stage2) &&
                strcmp(out_result->sections[j].hash_hex, entries[i].hash_hex) == 0) {
                break;
            }
        }
        if (j == out_result->section_count) {
            if (out_result->section_count == section_cap) {
                section_cap = section_cap ? section_cap * 2 : 8;
                out_result->sections = (AnimationSectionInfo *)xrealloc(out_result->sections, section_cap * sizeof(AnimationSectionInfo));
            }
            memset(&out_result->sections[out_result->section_count], 0, sizeof(out_result->sections[out_result->section_count]));
            out_result->sections[out_result->section_count].label = dup_str(label);
            out_result->sections[out_result->section_count].group_kind = entries[i].group_kind;
            copy_trunc(out_result->sections[out_result->section_count].hash_hex, sizeof(out_result->sections[out_result->section_count].hash_hex), entries[i].hash_hex);
            out_result->sections[out_result->section_count].hash_offset = (size_t)(hit - stage2);
            out_result->section_count++;
        }
    }
    free(entries);
    if (out_result->section_count == 0) {
        size_t recovered = recover_stage2_animations_generic_fallback(stage2, size, metadata_text, out_dir, out_result);
        if (recovered == 0) return recover_stage2_animations_fixed_hash(stage2, size, out_dir, out_result);
        return recovered;
    }
    for (i = 0; i < out_result->section_count; ++i) {
        size_t j;
        for (j = i + 1; j < out_result->section_count; ++j) {
            if (out_result->sections[j].hash_offset < out_result->sections[i].hash_offset) {
                AnimationSectionInfo tmp = out_result->sections[i];
                out_result->sections[i] = out_result->sections[j];
                out_result->sections[j] = tmp;
            }
        }
    }
    for (i = 0; i < out_result->section_count; ++i) {
        size_t cursor = out_result->sections[i].hash_offset + 64;
        uint32_t count_hint = 0;
        AnimationRecord *records = NULL;
        size_t record_count;
        wchar_t *section_dir;
        if (!read_varint(stage2, size, &cursor, &count_hint)) continue;
        out_result->sections[i].section_start = cursor;
        out_result->sections[i].section_end = (i + 1 < out_result->section_count) ? out_result->sections[i + 1].hash_offset : size;
        copy_trunc(out_result->sections[i].mode, sizeof(out_result->sections[i].mode), "metadata_sha_sections");
        record_count = recover_animation_records_in_section(stage2, size, out_result->sections[i].section_start, out_result->sections[i].section_end, &records);
        out_result->sections[i].parsed_count = record_count;
        if (record_count == 0) continue;
        section_dir = utf8_to_wide(out_result->sections[i].label);
        {
            wchar_t *joined = path_join(out_dir, section_dir);
            free(section_dir);
            section_dir = joined;
        }
        ensure_dir(section_dir);
        write_animation_outputs(section_dir, records, record_count, out_result->sections[i].label, out_result->sections[i].section_start, out_result->sections[i].section_end, out_result->sections[i].hash_hex, "metadata_sha_sections");
        out_result->animation_count += record_count;
        for (size_t j = 0; j < record_count; ++j) free_animation_record(&records[j]);
        free(records);
        free(section_dir);
    }
    if (out_result->animation_count == 0) {
        size_t recovered;
        free_animation_recovery(out_result);
        recovered = recover_stage2_animations_generic_fallback(stage2, size, metadata_text, out_dir, out_result);
        if (recovered == 0) return recover_stage2_animations_fixed_hash(stage2, size, out_dir, out_result);
        return recovered;
    }
    manifest_path = path_join(out_dir, L"manifest.json");
    write_animation_manifest(manifest_path, out_result);
    free(manifest_path);
    return out_result->animation_count;
}

