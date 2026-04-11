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

typedef struct {
    char *name;
    char *condition;
} ControllerAnimEntry;

typedef struct {
    char *key;
    char *value;
} ControllerPair;

typedef struct {
    float x;
    float y;
} ControllerCurvePoint;

typedef struct {
    size_t end_pos;
    ControllerCurvePoint *curve_points;
    size_t curve_point_count;
    bool have_curve_flag;
    uint8_t curve_flag;
    uint8_t tail_flag_bytes[8];
    size_t tail_flag_count;
    size_t tail_zero_count;
} ControllerTailVariant;

typedef struct {
    char *name;
    ControllerAnimEntry *animations;
    size_t animation_count;
    ControllerPair *transitions;
    size_t transition_count;
    ControllerPair *particle_effects;
    size_t particle_count;
    char **on_entry;
    size_t on_entry_count;
    char **on_exit;
    size_t on_exit_count;
    bool has_blend_transition;
    float blend_transition;
    ControllerCurvePoint *curve_points;
    size_t curve_point_count;
    bool have_curve_flag;
    uint8_t curve_flag;
    uint8_t tail_flag_bytes[8];
    size_t tail_flag_count;
    size_t tail_zero_count;
} ControllerState;

typedef struct {
    char *name;
    char *initial_state;
    ControllerState *states;
    size_t state_count;
} ControllerDef;

typedef struct {
    char *record_name;
    ControllerDef *controllers;
    size_t controller_count;
    size_t payload_end;
} ControllerRecord;

static void free_controller_anim_entry(ControllerAnimEntry *entry) {
    if (!entry) return;
    free(entry->name);
    free(entry->condition);
    memset(entry, 0, sizeof(*entry));
}

static void free_controller_pair(ControllerPair *pair) {
    if (!pair) return;
    free(pair->key);
    free(pair->value);
    memset(pair, 0, sizeof(*pair));
}

static void free_string_array(char **items, size_t count) {
    size_t i;
    for (i = 0; i < count; ++i) free(items[i]);
    free(items);
}

static void controller_state_clear_tail(ControllerState *state) {
    free(state->curve_points);
    state->curve_points = NULL;
    state->curve_point_count = 0;
    state->have_curve_flag = false;
    state->curve_flag = 0;
    memset(state->tail_flag_bytes, 0, sizeof(state->tail_flag_bytes));
    state->tail_flag_count = 0;
    state->tail_zero_count = 0;
}

static void free_controller_state(ControllerState *state) {
    size_t i;
    if (!state) return;
    free(state->name);
    for (i = 0; i < state->animation_count; ++i) free_controller_anim_entry(&state->animations[i]);
    free(state->animations);
    for (i = 0; i < state->transition_count; ++i) free_controller_pair(&state->transitions[i]);
    free(state->transitions);
    for (i = 0; i < state->particle_count; ++i) free_controller_pair(&state->particle_effects[i]);
    free(state->particle_effects);
    free_string_array(state->on_entry, state->on_entry_count);
    free_string_array(state->on_exit, state->on_exit_count);
    controller_state_clear_tail(state);
    memset(state, 0, sizeof(*state));
}

static void free_controller_record(ControllerRecord *record) {
    size_t i, j;
    if (!record) return;
    free(record->record_name);
    for (i = 0; i < record->controller_count; ++i) {
        free(record->controllers[i].name);
        free(record->controllers[i].initial_state);
        for (j = 0; j < record->controllers[i].state_count; ++j) free_controller_state(&record->controllers[i].states[j]);
        free(record->controllers[i].states);
    }
    free(record->controllers);
    memset(record, 0, sizeof(*record));
}

static bool read_varint_bound(const uint8_t *data, size_t *pos, size_t end, uint32_t *value) {
    uint32_t out = 0;
    unsigned shift = 0;
    while (*pos < end) {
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

static bool read_varstr_bound_dup(const uint8_t *data, size_t *pos, size_t end, char **out_text) {
    uint32_t len;
    size_t i;
    char *out;
    *out_text = NULL;
    if (!read_varint_bound(data, pos, end, &len) || *pos + len > end) return false;
    for (i = 0; i < len; ++i) {
        if (data[*pos + i] < 0x20) return false;
    }
    out = (char *)xmalloc((size_t)len + 1);
    memcpy(out, data + *pos, len);
    out[len] = 0;
    *pos += len;
    *out_text = out;
    return true;
}

static bool looks_like_controller_header(const uint8_t *data, size_t pos, size_t end) {
    size_t zero_skip = 0;
    char *controller_name = NULL, *initial_state = NULL;
    uint32_t state_count;
    bool ok = false;
    while (pos < end && data[pos] == 0 && zero_skip < 8) {
        pos++;
        zero_skip++;
    }
    if (!read_varstr_bound_dup(data, &pos, end, &controller_name)) goto done;
    if (!read_varstr_bound_dup(data, &pos, end, &initial_state)) goto done;
    if (!read_varint_bound(data, &pos, end, &state_count)) goto done;
    if (!controller_name[0] || strlen(controller_name) > 128) goto done;
    if (state_count > 256) goto done;
    ok = true;

done:
    free(controller_name);
    free(initial_state);
    return ok;
}

static void append_varint(Buffer *buf, uint32_t value) {
    while (1) {
        uint8_t byte = (uint8_t)(value & 0x7f);
        value >>= 7;
        if (value) byte |= 0x80;
        buffer_append_u8(buf, byte);
        if (!value) break;
    }
}

static bool build_legacy_record_trailer(const char *record_name, const char *sha256_hex, Buffer *out) {
    size_t name_len;
    if (!record_name || !sha256_hex || strlen(sha256_hex) != 64) return false;
    memset(out, 0, sizeof(*out));
    name_len = strlen(record_name);
    if (name_len > UINT32_MAX) return false;
    append_varint(out, (uint32_t)name_len);
    buffer_append(out, record_name, name_len);
    buffer_append(out, "@", 1);
    buffer_append(out, sha256_hex, 64);
    return true;
}

static const uint8_t *find_bytes(const uint8_t *data, size_t size, const uint8_t *needle, size_t needle_len) {
    size_t pos;
    if (!needle_len || needle_len > size) return NULL;
    for (pos = 0; pos + needle_len <= size; ++pos) {
        if (memcmp(data + pos, needle, needle_len) == 0) return data + pos;
    }
    return NULL;
}

static bool try_parse_curve_pairs(const uint8_t *data, size_t pos, size_t end, ControllerCurvePoint **out_points, size_t *out_count, bool *out_have_flag, uint8_t *out_flag, size_t *out_next_pos) {
    uint8_t point_count;
    size_t cursor, i;
    ControllerCurvePoint *points;
    float last_x = 0.0f;
    bool have_last = false;
    if (pos >= end) return false;
    point_count = data[pos];
    if (point_count < 1 || point_count > 64) return false;
    cursor = pos + 1;
    if (cursor + (size_t)point_count * 8 > end) return false;
    points = (ControllerCurvePoint *)xmalloc((size_t)point_count * sizeof(ControllerCurvePoint));
    for (i = 0; i < point_count; ++i) {
        float x = read_f32_le(data + cursor);
        float y = read_f32_le(data + cursor + 4);
        cursor += 8;
        if (!isfinite(x) || !isfinite(y) || fabsf(x) > 100000.0f || fabsf(y) > 100000.0f || (have_last && x + 1e-6f < last_x)) {
            free(points);
            return false;
        }
        last_x = x;
        have_last = true;
        points[i].x = x;
        points[i].y = y;
    }
    *out_points = points;
    *out_count = point_count;
    *out_have_flag = false;
    *out_flag = 0;
    if (cursor < end && (data[cursor] == 0 || data[cursor] == 1)) {
        *out_have_flag = true;
        *out_flag = data[cursor];
        cursor++;
    }
    *out_next_pos = cursor;
    return true;
}

static bool parse_animation_entries_bound_rec(const uint8_t *data, size_t *pos, size_t end, ControllerAnimEntry *items, size_t index, size_t count) {
    size_t name_pos = *pos;
    size_t after_name, after_cond;
    char *name = NULL, *cond = NULL;
    if (index >= count) return true;
    if (!read_varstr_bound_dup(data, &name_pos, end, &name)) return false;
    after_name = name_pos;
    after_cond = after_name;
    if (read_varstr_bound_dup(data, &after_cond, end, &cond)) {
        items[index].name = dup_str(name);
        if (cond[0]) {
            items[index].condition = cond;
            cond = NULL;  /* ownership transferred */
        } else {
            free(cond);
            cond = NULL;
        }
        if (parse_animation_entries_bound_rec(data, &after_cond, end, items, index + 1, count)) {
            *pos = after_cond;
            free(name);
            return true;
        }
        free_controller_anim_entry(&items[index]);
    }
    free(cond);
    cond = NULL;
    items[index].name = name;
    items[index].condition = NULL;
    if (parse_animation_entries_bound_rec(data, &after_name, end, items, index + 1, count)) {
        *pos = after_name;
        return true;
    }
    free_controller_anim_entry(&items[index]);
    return false;
}

static bool parse_animation_entries_bound(const uint8_t *data, size_t *pos, size_t end, uint32_t count, ControllerAnimEntry **out_items, size_t *out_count) {
    ControllerAnimEntry *items;
    size_t cursor = *pos, i;
    *out_items = NULL;
    *out_count = 0;
    if (count > 256) return false;
    if (count == 0) return true;
    items = (ControllerAnimEntry *)xmalloc((size_t)count * sizeof(ControllerAnimEntry));
    memset(items, 0, (size_t)count * sizeof(ControllerAnimEntry));
    if (!parse_animation_entries_bound_rec(data, &cursor, end, items, 0, count)) {
        for (i = 0; i < count; ++i) free_controller_anim_entry(&items[i]);
        free(items);
        return false;
    }
    *pos = cursor;
    *out_items = items;
    *out_count = count;
    return true;
}
static bool parse_controller_string_list(const uint8_t *data, size_t *pos, size_t end, uint32_t count, char ***out_items, size_t *out_count) {
    size_t i, cursor = *pos;
    char **items = NULL;
    *out_items = NULL;
    *out_count = 0;
    if (count > 256) return false;
    if (count == 0) return true;
    items = (char **)xmalloc((size_t)count * sizeof(char *));
    memset(items, 0, (size_t)count * sizeof(char *));
    for (i = 0; i < count; ++i) {
        if (!read_varstr_bound_dup(data, &cursor, end, &items[i])) {
            free_string_array(items, count);
            return false;
        }
    }
    *pos = cursor;
    *out_items = items;
    *out_count = count;
    return true;
}

static bool parse_controller_pair_list(const uint8_t *data, size_t *pos, size_t end, uint32_t count, ControllerPair **out_items, size_t *out_count) {
    size_t i, cursor = *pos;
    ControllerPair *items = NULL;
    *out_items = NULL;
    *out_count = 0;
    if (count > 256) return false;
    if (count == 0) return true;
    items = (ControllerPair *)xmalloc((size_t)count * sizeof(ControllerPair));
    memset(items, 0, (size_t)count * sizeof(ControllerPair));
    for (i = 0; i < count; ++i) {
        if (!read_varstr_bound_dup(data, &cursor, end, &items[i].key) || !read_varstr_bound_dup(data, &cursor, end, &items[i].value)) {
            size_t j;
            for (j = 0; j < count; ++j) free_controller_pair(&items[j]);
            free(items);
            return false;
        }
    }
    *pos = cursor;
    *out_items = items;
    *out_count = count;
    return true;
}

static bool parse_controller_state_base(const uint8_t *data, size_t *pos, size_t end, ControllerState *out_state) {
    static const uint8_t variant_orders[5][2] = {
        {1, 0},
        {1, 2},
        {2, 1},
        {2, 0},
        {0, 0}
    };
    static const size_t variant_lengths[5] = {1, 2, 2, 1, 0};
    size_t cursor = *pos;
    uint32_t animation_count;
    size_t variant_index;
    memset(out_state, 0, sizeof(*out_state));
    if (!read_varstr_bound_dup(data, &cursor, end, &out_state->name)) goto fail;
    if (!read_varint_bound(data, &cursor, end, &animation_count) || animation_count > 256) goto fail;
    if (!parse_animation_entries_bound(data, &cursor, end, animation_count, &out_state->animations, &out_state->animation_count)) goto fail;
    for (variant_index = 0; variant_index < 5; ++variant_index) {
        size_t try_pos = cursor;
        ControllerPair *transitions = NULL, *particles = NULL;
        size_t transition_count = 0, particle_count = 0;
        char **on_entry = NULL, **on_exit = NULL;
        size_t on_entry_count = 0, on_exit_count = 0;
        uint32_t pair_count, has_blend_transition;
        float blend_transition = 0.0f;
        bool ok = true;
        size_t step;
        for (step = 0; step < variant_lengths[variant_index]; ++step) {
            if (!read_varint_bound(data, &try_pos, end, &pair_count) || pair_count > 256) {
                ok = false;
                break;
            }
            if (variant_orders[variant_index][step] == 1) {
                if (!parse_controller_pair_list(data, &try_pos, end, pair_count, &transitions, &transition_count)) {
                    ok = false;
                    break;
                }
            } else {
                if (!parse_controller_pair_list(data, &try_pos, end, pair_count, &particles, &particle_count)) {
                    ok = false;
                    break;
                }
            }
        }
        if (ok && (!read_varint_bound(data, &try_pos, end, &pair_count) || pair_count > 256 || !parse_controller_string_list(data, &try_pos, end, pair_count, &on_entry, &on_entry_count))) ok = false;
        if (ok && (!read_varint_bound(data, &try_pos, end, &pair_count) || pair_count > 256 || !parse_controller_string_list(data, &try_pos, end, pair_count, &on_exit, &on_exit_count))) ok = false;
        if (ok && !read_varint_bound(data, &try_pos, end, &has_blend_transition)) ok = false;
        if (ok && has_blend_transition) {
            if (try_pos + 4 > end) ok = false;
            else {
                blend_transition = read_f32_le(data + try_pos);
                try_pos += 4;
            }
        }
        if (ok) {
            out_state->transitions = transitions;
            out_state->transition_count = transition_count;
            out_state->particle_effects = particles;
            out_state->particle_count = particle_count;
            out_state->on_entry = on_entry;
            out_state->on_entry_count = on_entry_count;
            out_state->on_exit = on_exit;
            out_state->on_exit_count = on_exit_count;
            out_state->has_blend_transition = has_blend_transition != 0;
            out_state->blend_transition = blend_transition;
            *pos = try_pos;
            return true;
        }
        if (transitions) {
            size_t i;
            for (i = 0; i < transition_count; ++i) free_controller_pair(&transitions[i]);
            free(transitions);
        }
        if (particles) {
            size_t i;
            for (i = 0; i < particle_count; ++i) free_controller_pair(&particles[i]);
            free(particles);
        }
        free_string_array(on_entry, on_entry_count);
        free_string_array(on_exit, on_exit_count);
    }

fail:
    free_controller_state(out_state);
    return false;
}

static void free_tail_variant(ControllerTailVariant *variant) {
    free(variant->curve_points);
    memset(variant, 0, sizeof(*variant));
}

static size_t collect_state_tail_variants(const uint8_t *data, size_t pos, size_t end, ControllerTailVariant *variants, size_t variant_cap) {
    ControllerTailVariant scratch[10];
    size_t scratch_count = 0, i, unique_count = 0;
    size_t flag_cursor = pos, flag_count = 0, zero_count = 0, one_count = 0;
    uint8_t flag_bytes[8];
    ControllerCurvePoint *curve_points = NULL;
    size_t curve_point_count = 0, curve_end = 0;
    bool have_curve_flag = false;
    uint8_t curve_flag = 0;
    memset(scratch, 0, sizeof(scratch));
    scratch[scratch_count++].end_pos = pos;
    while (flag_cursor < end && (data[flag_cursor] == 0 || data[flag_cursor] == 1) && flag_count < 8) {
        flag_bytes[flag_count] = data[flag_cursor];
        if (data[flag_cursor] == 0) zero_count++;
        else one_count++;
        flag_cursor++;
        flag_count++;
        scratch[scratch_count].end_pos = flag_cursor;
        scratch[scratch_count].tail_zero_count = zero_count;
        if (one_count) {
            memcpy(scratch[scratch_count].tail_flag_bytes, flag_bytes, flag_count);
            scratch[scratch_count].tail_flag_count = flag_count;
        }
        scratch_count++;
    }
    if (try_parse_curve_pairs(data, pos, end, &curve_points, &curve_point_count, &have_curve_flag, &curve_flag, &curve_end)) {
        size_t tail_zero_count = 0;
        size_t tail_cursor = curve_end;
        while (tail_cursor < end && data[tail_cursor] == 0 && tail_zero_count < 8) {
            tail_cursor++;
            tail_zero_count++;
        }
        memmove(&scratch[1], &scratch[0], scratch_count * sizeof(ControllerTailVariant));
        memset(&scratch[0], 0, sizeof(scratch[0]));
        scratch[0].end_pos = tail_cursor;
        scratch[0].curve_points = curve_points;
        scratch[0].curve_point_count = curve_point_count;
        scratch[0].have_curve_flag = have_curve_flag;
        scratch[0].curve_flag = curve_flag;
        scratch[0].tail_zero_count = tail_zero_count;
        scratch_count++;
        curve_points = NULL;
    }
    for (i = 0; i < scratch_count && unique_count < variant_cap; ++i) {
        size_t j;
        bool duplicate = false;
        for (j = 0; j < unique_count; ++j) {
            if (variants[j].end_pos == scratch[i].end_pos) {
                duplicate = true;
                break;
            }
        }
        if (duplicate) {
            free_tail_variant(&scratch[i]);
            continue;
        }
        variants[unique_count++] = scratch[i];
        memset(&scratch[i], 0, sizeof(scratch[i]));
    }
    for (i = unique_count; i < variant_cap; ++i) memset(&variants[i], 0, sizeof(variants[i]));
    return unique_count;
}

static void controller_state_set_tail(ControllerState *state, const ControllerTailVariant *variant) {
    controller_state_clear_tail(state);
    state->tail_zero_count = variant->tail_zero_count;
    state->tail_flag_count = variant->tail_flag_count;
    if (variant->tail_flag_count) memcpy(state->tail_flag_bytes, variant->tail_flag_bytes, variant->tail_flag_count);
    state->have_curve_flag = variant->have_curve_flag;
    state->curve_flag = variant->curve_flag;
    if (variant->curve_point_count) {
        state->curve_points = (ControllerCurvePoint *)xmalloc(variant->curve_point_count * sizeof(ControllerCurvePoint));
        memcpy(state->curve_points, variant->curve_points, variant->curve_point_count * sizeof(ControllerCurvePoint));
        state->curve_point_count = variant->curve_point_count;
    }
}

static bool parse_controller_states_recursive(const uint8_t *data, size_t pos, size_t end, const char *controller_name, size_t remaining_states, bool expect_next_controller, ControllerState *states, size_t index, size_t *out_pos) {
    ControllerState state;
    ControllerTailVariant variants[10];
    size_t variant_count, i;
    (void)controller_name;
    if (remaining_states == 0) {
        if (expect_next_controller && !looks_like_controller_header(data, pos, end)) return false;
        *out_pos = pos;
        return true;
    }
    memset(&state, 0, sizeof(state));
    if (!parse_controller_state_base(data, &pos, end, &state)) return false;
    variant_count = collect_state_tail_variants(data, pos, end, variants, sizeof(variants) / sizeof(variants[0]));
    for (i = 0; i < variant_count; ++i) {
        size_t final_pos;
        controller_state_set_tail(&state, &variants[i]);
        if (parse_controller_states_recursive(data, variants[i].end_pos, end, controller_name, remaining_states - 1, expect_next_controller, states, index + 1, &final_pos)) {
            size_t j;
            states[index] = state;
            for (j = 0; j < variant_count; ++j) free_tail_variant(&variants[j]);
            *out_pos = final_pos;
            return true;
        }
    }
    for (i = 0; i < variant_count; ++i) free_tail_variant(&variants[i]);
    free_controller_state(&state);
    return false;
}
static bool controller_has_state_name(const ControllerDef *controller, const char *name) {
    size_t i;
    for (i = 0; i < controller->state_count; ++i) {
        if (controller->states[i].name && strcmp(controller->states[i].name, name) == 0) return true;
    }
    return false;
}

static void append_owned_string(char ***items, size_t *count, size_t *cap, char *value) {
    if (*count == *cap) {
        *cap = *cap ? *cap * 2 : 4;
        *items = (char **)xrealloc(*items, *cap * sizeof(char *));
    }
    (*items)[(*count)++] = value;
}

static void append_owned_pair(ControllerPair **items, size_t *count, size_t *cap, char *key, char *value) {
    if (*count == *cap) {
        *cap = *cap ? *cap * 2 : 4;
        *items = (ControllerPair *)xrealloc(*items, *cap * sizeof(ControllerPair));
    }
    (*items)[*count].key = key;
    (*items)[*count].value = value;
    (*count)++;
}

static void normalize_controller_state_refs(ControllerDef *controller) {
    size_t i;
    for (i = 0; i < controller->state_count; ++i) {
        ControllerState *state = &controller->states[i];
        ControllerPair *normalized_transitions = NULL, *remaining_particles = NULL;
        size_t normalized_transition_count = 0, normalized_transition_cap = 0;
        size_t remaining_particle_count = 0, remaining_particle_cap = 0;
        char **on_entry = state->on_entry;
        size_t on_entry_count = state->on_entry_count, on_entry_cap = state->on_entry_count;
        size_t j;
        for (j = 0; j < state->particle_count; ++j) {
            if (state->particle_effects[j].key && controller_has_state_name(controller, state->particle_effects[j].key)) {
                append_owned_pair(&normalized_transitions, &normalized_transition_count, &normalized_transition_cap, state->particle_effects[j].key, state->particle_effects[j].value);
            } else {
                append_owned_pair(&remaining_particles, &remaining_particle_count, &remaining_particle_cap, state->particle_effects[j].key, state->particle_effects[j].value);
            }
            state->particle_effects[j].key = NULL;
            state->particle_effects[j].value = NULL;
        }
        for (j = 0; j < state->transition_count; ++j) {
            char *target = state->transitions[j].key;
            char *condition = state->transitions[j].value;
            bool command_like = target && condition && condition[0] == 0 && !controller_has_state_name(controller, target) && (strchr(target, ';') || strchr(target, '='));
            state->transitions[j].key = NULL;
            state->transitions[j].value = NULL;
            if (command_like) {
                free(condition);
                append_owned_string(&on_entry, &on_entry_count, &on_entry_cap, target);
            } else {
                append_owned_pair(&normalized_transitions, &normalized_transition_count, &normalized_transition_cap, target, condition);
            }
        }
        free(state->particle_effects);
        free(state->transitions);
        state->particle_effects = remaining_particles;
        state->particle_count = remaining_particle_count;
        state->transitions = normalized_transitions;
        state->transition_count = normalized_transition_count;
        state->on_entry = on_entry;
        state->on_entry_count = on_entry_count;
    }
}

static void buffer_append_json_string(Buffer *buf, const char *text) {
    const unsigned char *p = (const unsigned char *)(text ? text : "");
    buffer_append_u8(buf, '"');
    while (*p) {
        unsigned char ch = *p++;
        switch (ch) {
            case '\\': buffer_append(buf, "\\\\", 2); break;
            case '"': buffer_append(buf, "\\\"", 2); break;
            case '\b': buffer_append(buf, "\\b", 2); break;
            case '\f': buffer_append(buf, "\\f", 2); break;
            case '\n': buffer_append(buf, "\\n", 2); break;
            case '\r': buffer_append(buf, "\\r", 2); break;
            case '\t': buffer_append(buf, "\\t", 2); break;
            default:
                if (ch < 0x20) {
                    char esc[7];
                    snprintf(esc, sizeof(esc), "\\u%04x", ch);
                    buffer_append(buf, esc, strlen(esc));
                } else {
                    buffer_append_u8(buf, ch);
                }
                break;
        }
    }
    buffer_append_u8(buf, '"');
}

static void buffer_append_json_float(Buffer *buf, float value) {
    char numbuf[64];
    double rounded = round((double)value * 1000000.0) / 1000000.0;
    size_t len;
    snprintf(numbuf, sizeof(numbuf), "%.6f", rounded);
    len = strlen(numbuf);
    while (len > 0 && numbuf[len - 1] == '0') numbuf[--len] = 0;
    if (len > 0 && numbuf[len - 1] == '.') numbuf[--len] = 0;
    if (len == 0) strcpy(numbuf, "0");
    buffer_append(buf, numbuf, strlen(numbuf));
}

static void buffer_append_json_size(Buffer *buf, size_t value) {
    char numbuf[32];
    snprintf(numbuf, sizeof(numbuf), "%zu", value);
    buffer_append(buf, numbuf, strlen(numbuf));
}

static char *controller_relpath_from_name_dup(const char *name) {
    const char *input = name && name[0] ? name : "animation_controllers";
    Buffer normalized;
    char *out;
    size_t i, start = 0;
    memset(&normalized, 0, sizeof(normalized));
    for (i = 0; input[i]; ++i) {
        char ch = input[i] == '\\' ? '/' : input[i];
        buffer_append(&normalized, &ch, 1);
    }
    while (start < normalized.size && ((char *)normalized.data)[start] == '/') start++;
    if (start > 0 && start < normalized.size) {
        memmove(normalized.data, normalized.data + start, normalized.size - start);
        normalized.size -= start;
    } else if (start >= normalized.size) {
        normalized.size = 0;
    }
    buffer_append_u8(&normalized, 0);
    if (normalized.size > 1 && strncmp((char *)normalized.data, "controller/", 11) == 0) return (char *)normalized.data;
    if (normalized.size > 6 && strchr((char *)normalized.data, '/') != NULL && strcmp((char *)normalized.data + normalized.size - 6, ".json") == 0) return (char *)normalized.data;
    out = (char *)xmalloc(normalized.size + 17);
    snprintf(out, normalized.size + 17, "controller/%s%s", normalized.size > 1 ? (char *)normalized.data : "animation_controllers", (normalized.size > 6 && strcmp((char *)normalized.data + normalized.size - 6, ".json") == 0) ? "" : ".json");
    buffer_free(&normalized);
    return out;
}

static void append_controller_state_json(Buffer *buf, const ControllerState *state) {
    size_t i;
    buffer_append(buf, ": {\n          \"animations\": [", 28);
    for (i = 0; i < state->animation_count; ++i) {
        if (i) buffer_append(buf, ", ", 2);
        if (state->animations[i].condition) {
            buffer_append(buf, "{", 1);
            buffer_append_json_string(buf, state->animations[i].name);
            buffer_append(buf, ": ", 2);
            buffer_append_json_string(buf, state->animations[i].condition);
            buffer_append(buf, "}", 1);
        } else {
            buffer_append_json_string(buf, state->animations[i].name);
        }
    }
    buffer_append(buf, "]", 1);
    if (state->transition_count) {
        buffer_append(buf, ",\n          \"transitions\": [", 29);
        for (i = 0; i < state->transition_count; ++i) {
            if (i) buffer_append(buf, ", ", 2);
            buffer_append(buf, "{", 1);
            buffer_append_json_string(buf, state->transitions[i].key);
            buffer_append(buf, ": ", 2);
            buffer_append_json_string(buf, state->transitions[i].value);
            buffer_append(buf, "}", 1);
        }
        buffer_append(buf, "]", 1);
    }
    if (state->on_entry_count) {
        buffer_append(buf, ",\n          \"on_entry\": [", 25);
        for (i = 0; i < state->on_entry_count; ++i) {
            if (i) buffer_append(buf, ", ", 2);
            buffer_append_json_string(buf, state->on_entry[i]);
        }
        buffer_append(buf, "]", 1);
    }
    if (state->on_exit_count) {
        buffer_append(buf, ",\n          \"on_exit\": [", 24);
        for (i = 0; i < state->on_exit_count; ++i) {
            if (i) buffer_append(buf, ", ", 2);
            buffer_append_json_string(buf, state->on_exit[i]);
        }
        buffer_append(buf, "]", 1);
    }
    if (state->particle_count) {
        buffer_append(buf, ",\n          \"particle_effects\": [", 34);
        for (i = 0; i < state->particle_count; ++i) {
            if (i) buffer_append(buf, ", ", 2);
            buffer_append(buf, "{\"effect\": ", 11);
            buffer_append_json_string(buf, state->particle_effects[i].key);
            buffer_append(buf, ", \"script\": ", 13);
            buffer_append_json_string(buf, state->particle_effects[i].value);
            buffer_append(buf, "}", 1);
        }
        buffer_append(buf, "]", 1);
    }
    if (state->has_blend_transition) {
        buffer_append(buf, ",\n          \"blend_transition\": ", 33);
        buffer_append_json_float(buf, state->blend_transition);
    }
    if (state->curve_point_count) {
        buffer_append(buf, ",\n          \"_ysm_curve_points\": [", 32);
        for (i = 0; i < state->curve_point_count; ++i) {
            if (i) buffer_append(buf, ", ", 2);
            buffer_append(buf, "[", 1);
            buffer_append_json_float(buf, state->curve_points[i].x);
            buffer_append(buf, ", ", 2);
            buffer_append_json_float(buf, state->curve_points[i].y);
            buffer_append(buf, "]", 1);
        }
        buffer_append(buf, "]", 1);
    }
    if (state->have_curve_flag) {
        buffer_append(buf, ",\n          \"_ysm_curve_flag\": ", 28);
        buffer_append_json_size(buf, state->curve_flag);
    }
    if (state->tail_zero_count) {
        buffer_append(buf, ",\n          \"_ysm_tail_zero_count\": ", 33);
        buffer_append_json_size(buf, state->tail_zero_count);
    }
    if (state->tail_flag_count) {
        buffer_append(buf, ",\n          \"_ysm_tail_flag_bytes\": [", 34);
        for (i = 0; i < state->tail_flag_count; ++i) {
            if (i) buffer_append(buf, ", ", 2);
            buffer_append_json_size(buf, state->tail_flag_bytes[i]);
        }
        buffer_append(buf, "]", 1);
    }
    buffer_append(buf, "\n        }", 10);
}

static void serialize_controller_record_json(const ControllerRecord *record, Buffer *json_out) {
    size_t i, j;
    memset(json_out, 0, sizeof(*json_out));
    buffer_append(json_out, "{\n  \"format_version\": \"1.19.0\",\n  \"animation_controllers\": {\n", 62);
    for (i = 0; i < record->controller_count; ++i) {
        buffer_append(json_out, "    ", 4);
        buffer_append_json_string(json_out, record->controllers[i].name);
        buffer_append(json_out, ": {\n      \"initial_state\": ", 27);
        buffer_append_json_string(json_out, record->controllers[i].initial_state);
        buffer_append(json_out, ",\n      \"states\": {\n", 21);
        for (j = 0; j < record->controllers[i].state_count; ++j) {
            buffer_append(json_out, "        ", 8);
            buffer_append_json_string(json_out, record->controllers[i].states[j].name);
            append_controller_state_json(json_out, &record->controllers[i].states[j]);
            if (j + 1 < record->controllers[i].state_count) buffer_append(json_out, ",", 1);
            buffer_append(json_out, "\n", 1);
        }
        buffer_append(json_out, "      }\n    }", 12);
        if (i + 1 < record->controller_count) buffer_append(json_out, ",", 1);
        buffer_append(json_out, "\n", 1);
    }
    buffer_append(json_out, "  }\n}\n", 7);
}
static bool parse_animation_controller_record_from_pos(const uint8_t *stage2, size_t size, size_t pos, size_t end, const char *record_name, ControllerRecord *out_record) {
    uint32_t controller_count;
    size_t section_end = (end > 0 && end < size) ? end : size;
    size_t i;
    memset(out_record, 0, sizeof(*out_record));
    out_record->record_name = dup_str(record_name ? record_name : "animation_controllers");
    if (!read_varint_bound(stage2, &pos, section_end, &controller_count)) goto fail;
    if (controller_count == 0 || controller_count > 256) goto fail;
    out_record->controller_count = controller_count;
    if (controller_count) {
        out_record->controllers = (ControllerDef *)xmalloc((size_t)controller_count * sizeof(ControllerDef));
        memset(out_record->controllers, 0, (size_t)controller_count * sizeof(ControllerDef));
    }
    for (i = 0; i < controller_count; ++i) {
        size_t zero_skip = 0;
        uint32_t state_count;
        while (pos < section_end && stage2[pos] == 0 && zero_skip < 8) {
            pos++;
            zero_skip++;
        }
        if (!read_varstr_bound_dup(stage2, &pos, section_end, &out_record->controllers[i].name)) goto fail;
        if (!read_varstr_bound_dup(stage2, &pos, section_end, &out_record->controllers[i].initial_state)) goto fail;
        if (!read_varint_bound(stage2, &pos, section_end, &state_count) || state_count > 256) goto fail;
        out_record->controllers[i].state_count = state_count;
        if (state_count) {
            out_record->controllers[i].states = (ControllerState *)xmalloc((size_t)state_count * sizeof(ControllerState));
            memset(out_record->controllers[i].states, 0, (size_t)state_count * sizeof(ControllerState));
        }
        if (!parse_controller_states_recursive(stage2, pos, section_end, out_record->controllers[i].name, state_count, i + 1 < controller_count, out_record->controllers[i].states, 0, &pos)) goto fail;
        normalize_controller_state_refs(&out_record->controllers[i]);
    }
    out_record->payload_end = pos;
    return true;

fail:
    free_controller_record(out_record);
    return false;
}

static bool parse_legacy_animation_controller_record(const uint8_t *stage2, size_t size, const char *sha256_hex, const char *record_name_hint, ControllerRecord *out_record) {
    Buffer trailer;
    const uint8_t *trailer_hit;
    size_t trailer_pos, start_min, pos;
    int best_player_like = -1;
    int best_total_states = -1;
    ptrdiff_t best_payload_span = -1;
    ControllerRecord best_record;
    memset(&best_record, 0, sizeof(best_record));
    if (!build_legacy_record_trailer(record_name_hint, sha256_hex, &trailer)) return false;
    trailer_hit = find_bytes(stage2, size, trailer.data, trailer.size);
    buffer_free(&trailer);
    if (!trailer_hit) return false;
    trailer_pos = (size_t)(trailer_hit - stage2);
    start_min = trailer_pos > 200000 ? trailer_pos - 200000 : 0;
    for (pos = start_min; pos < trailer_pos; ++pos) {
        ControllerRecord candidate;
        int player_like = 0;
        int total_states = 0;
        ptrdiff_t payload_span;
        size_t gap_len, i;
        size_t probe = pos;
        uint32_t controller_count;
        if (stage2[pos] > 32) continue;
        if (!read_varint_bound(stage2, &probe, trailer_pos, &controller_count) || controller_count == 0 || controller_count > 16) continue;
        if (!looks_like_controller_header(stage2, probe, trailer_pos)) continue;
        memset(&candidate, 0, sizeof(candidate));
        if (!parse_animation_controller_record_from_pos(stage2, size, pos, trailer_pos, record_name_hint, &candidate)) continue;
        for (i = 0; i < candidate.controller_count; ++i) {
            if (candidate.controllers[i].name && strncmp(candidate.controllers[i].name, "player.", 7) == 0) player_like++;
            total_states += (int)candidate.controllers[i].state_count;
        }
        if (player_like <= 0) {
            free_controller_record(&candidate);
            continue;
        }
        gap_len = trailer_pos - candidate.payload_end;
        if (gap_len > 8) {
            free_controller_record(&candidate);
            continue;
        }
        for (i = 0; i < gap_len; ++i) {
            if (!(stage2[candidate.payload_end + i] == 0 || stage2[candidate.payload_end + i] == 1)) break;
        }
        if (i != gap_len) {
            free_controller_record(&candidate);
            continue;
        }
        if (player_like > 0 && candidate.controller_count > 1) {
            *out_record = candidate;
            free_controller_record(&best_record);
            return true;
        }
        payload_span = (ptrdiff_t)(candidate.payload_end - pos);
        if (player_like > best_player_like ||
            (player_like == best_player_like && total_states > best_total_states) ||
            (player_like == best_player_like && total_states == best_total_states && payload_span > best_payload_span)) {
            free_controller_record(&best_record);
            best_record = candidate;
            best_player_like = player_like;
            best_total_states = total_states;
            best_payload_span = payload_span;
        } else {
            free_controller_record(&candidate);
        }
    }
    if (best_player_like < 0) return false;
    *out_record = best_record;
    return true;
}

static bool parse_animation_controller_record_by_hash(const uint8_t *stage2, size_t size, const char *sha256_hex, const char *record_name_hint, size_t end, ControllerRecord *out_record) {
    const uint8_t *hit;
    hit = find_ascii_bytes(stage2, size, sha256_hex);
    if (!hit) return false;
    if (parse_animation_controller_record_from_pos(stage2, size, (size_t)(hit - stage2) + 64, end, record_name_hint, out_record)) return true;
    if (record_name_hint && strchr(record_name_hint, '/')) {
        return parse_legacy_animation_controller_record(stage2, size, sha256_hex, record_name_hint, out_record);
    }
    return false;
}

static bool is_controller_name_char(uint8_t ch) {
    return isalnum(ch) || ch == '_' || ch == '/' || ch == '.' || ch == ':' || ch == '-';
}

static bool parse_animation_controller_record_auto(const uint8_t *stage2, size_t size, ControllerRecord *out_record) {
    size_t i;
    for (i = 0; i + 65 < size; ++i) {
        size_t len = 0;
        while (i + len < size && len < 160 && is_controller_name_char(stage2[i + len])) len++;
        if (len == 0 || i + len >= size || stage2[i + len] != '@' || !is_hex64_at(stage2, size, i + len + 1)) continue;
        if (!((len >= strlen("animation_controllers") && memcmp(stage2 + i + len - strlen("animation_controllers"), "animation_controllers", strlen("animation_controllers")) == 0) ||
              (len >= strlen("controllers") && memcmp(stage2 + i + len - strlen("controllers"), "controllers", strlen("controllers")) == 0))) {
            continue;
        }
        {
            char *record_name = (char *)xmalloc(len + 1);
            bool ok;
            memcpy(record_name, stage2 + i, len);
            record_name[len] = 0;
            ok = parse_animation_controller_record_from_pos(stage2, size, i + len + 65, size, record_name, out_record);
            free(record_name);
            if (ok) return true;
        }
    }
    for (i = 0; i + 65 < size; ++i) {
        size_t len = 0;
        while (i + len < size && len < 160 && is_controller_name_char(stage2[i + len])) len++;
        if (len <= 5 || i + len >= size || stage2[i + len] != '@' || !is_hex64_at(stage2, size, i + len + 1)) continue;
        if (memcmp(stage2 + i + len - 5, ".json", 5) != 0) continue;
        {
            char *record_name = (char *)xmalloc(len + 1);
            char sha256_hex[65];
            bool ok;
            memcpy(record_name, stage2 + i, len);
            record_name[len] = 0;
            memcpy(sha256_hex, stage2 + i + len + 1, 64);
            sha256_hex[64] = 0;
            ok = parse_legacy_animation_controller_record(stage2, size, sha256_hex, record_name, out_record);
            free(record_name);
            if (ok) return true;
        }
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

static void copy_trunc(char *dst, size_t dst_size, const char *src) {
    size_t len;
    if (!dst_size) return;
    if (!src) {
        dst[0] = 0;
        return;
    }
    len = strlen(src);
    if (len >= dst_size) len = dst_size - 1;
    memcpy(dst, src, len);
    dst[len] = 0;
}

static bool is_hex64_string(const char *text) {
    size_t i;
    if (!text || strlen(text) != 64) return false;
    for (i = 0; i < 64; ++i) if (!isxdigit((unsigned char)text[i]) || isupper((unsigned char)text[i])) return false;
    return true;
}

static bool split_name_and_hash(const char *value, char *name_out, size_t name_out_size, char *hash_out, size_t hash_out_size) {
    char *copy, *last_space, *hash_part, *name_part;
    if (name_out_size) name_out[0] = 0;
    if (hash_out_size) hash_out[0] = 0;
    if (!value || !*value) return false;
    copy = trim_dup(value);
    if (!copy[0]) {
        free(copy);
        return false;
    }
    last_space = strrchr(copy, ' ');
    if (!last_space) {
        if (!is_hex64_string(copy)) {
            free(copy);
            return false;
        }
        copy_trunc(hash_out, hash_out_size, copy);
        free(copy);
        return true;
    }
    *last_space = 0;
    hash_part = trim_dup(last_space + 1);
    name_part = trim_dup(copy);
    free(copy);
    if (!is_hex64_string(hash_part)) {
        free(hash_part);
        free(name_part);
        return false;
    }
    copy_trunc(hash_out, hash_out_size, hash_part);
    copy_trunc(name_out, name_out_size, name_part);
    free(hash_part);
    free(name_part);
    return true;
}

static bool str_in_list(const char *value, const char *const *items, size_t item_count) {
    size_t i;
    for (i = 0; i < item_count; ++i) {
        if (strcmp(value, items[i]) == 0) return true;
    }
    return false;
}

static const char *normalize_section_label(const char *name) {
    if (!name || !name[0]) return name;
    if (strcmp(name, "irons_spell_books") == 0) return "iss";
    return name;
}

static char *animation_output_filename_dup(const char *label) {
    char buffer[256];
    if (!label || !label[0]) return dup_str("section.animation.json");
    if (strcmp(label, "fp_arm") == 0) return dup_str("fp.arm.animation.json");
    snprintf(buffer, sizeof(buffer), "%s.animation.json", label);
    return dup_str(buffer);
}

static bool parse_source_sha256_entries(const char *metadata_text, SourceShaEntry **out_entries, size_t *out_count) {
    static const char *known_projectiles[] = {"arrow", "trident", "fishing_bobber", "firework_rocket"};
    static const char *known_vehicles[] = {"boat", "chest_boat", "horse", "minecart"};
    SourceShaEntry *entries = NULL;
    size_t count = 0, cap = 0;
    bool in_sha = false;
    SourceShaGroupKind current_group = SHA_GROUP_GLOBAL;
    char current_group_name[64];
    char *copy, *line;

    current_group_name[0] = 0;
    copy = dup_str(metadata_text ? metadata_text : "");
    line = strtok(copy, "\r\n");
    while (line) {
        char *trim = trim_dup(line);
        if (!trim[0]) {
            free(trim);
            line = strtok(NULL, "\r\n");
            continue;
        }
        if (strstr(trim, "[ Source SHA-256 ]")) {
            in_sha = true;
            current_group = SHA_GROUP_GLOBAL;
            current_group_name[0] = 0;
            free(trim);
            line = strtok(NULL, "\r\n");
            continue;
        }
        if (!in_sha) {
            free(trim);
            line = strtok(NULL, "\r\n");
            continue;
        }
        if (strncmp(trim, "-------------------- [", 22) == 0) {
            free(trim);
            break;
        }
        if (trim[0] == '<') {
            char *end = strchr(trim, '>');
            if (end) {
                char tag[64], value[512], logical_name[128], hash_hex[65], parsed_name[256];
                SourceShaGroupKind entry_group = current_group;
                char entry_group_name[64];
                const char *prefix = NULL, *suffix = NULL;
                SourceShaGroupKind shorthand_group = SHA_GROUP_GLOBAL;
                bool has_entry = false;
                copy_trunc(entry_group_name, sizeof(entry_group_name), current_group_name);
                *end = 0;
                copy_trunc(tag, sizeof(tag), trim + 1);
                copy_trunc(value, sizeof(value), end + 1);
                {
                    char *trimmed = trim_dup(value);
                    copy_trunc(value, sizeof(value), trimmed);
                    free(trimmed);
                }
                logical_name[0] = 0;
                hash_hex[0] = 0;
                parsed_name[0] = 0;

                if (strcmp(tag, "player-model") == 0) {
                    current_group = SHA_GROUP_PLAYER;
                    current_group_name[0] = 0;
                    free(trim);
                    line = strtok(NULL, "\r\n");
                    continue;
                }
                if (strcmp(tag, "projectile-model") == 0) {
                    current_group = SHA_GROUP_PROJECTILE;
                    copy_trunc(current_group_name, sizeof(current_group_name), value);
                    free(trim);
                    line = strtok(NULL, "\r\n");
                    continue;
                }
                if (strcmp(tag, "vehicle-model") == 0) {
                    current_group = SHA_GROUP_VEHICLE;
                    copy_trunc(current_group_name, sizeof(current_group_name), value);
                    free(trim);
                    line = strtok(NULL, "\r\n");
                    continue;
                }
                if (current_group == SHA_GROUP_PLAYER &&
                    (strcmp(tag, "sound") == 0 || strcmp(tag, "function") == 0 || strcmp(tag, "language") == 0)) {
                    current_group = SHA_GROUP_GLOBAL;
                    current_group_name[0] = 0;
                    entry_group = current_group;
                    entry_group_name[0] = 0;
                }
                if ((current_group == SHA_GROUP_PROJECTILE || current_group == SHA_GROUP_VEHICLE) &&
                    strcmp(tag, "model") != 0 && strcmp(tag, "animation") != 0 && strcmp(tag, "texture") != 0) {
                    current_group = SHA_GROUP_GLOBAL;
                    current_group_name[0] = 0;
                    entry_group = current_group;
                    entry_group_name[0] = 0;
                }

                suffix = strrchr(tag, '-');
                if (current_group == SHA_GROUP_GLOBAL && suffix) {
                    size_t prefix_len = (size_t)(suffix - tag);
                    char prefix_buf[64];
                    memcpy(prefix_buf, tag, prefix_len);
                    prefix_buf[prefix_len] = 0;
                    prefix = prefix_buf;
                    suffix++;
                    if ((strcmp(suffix, "model") == 0 || strcmp(suffix, "animation") == 0 || strcmp(suffix, "texture") == 0) &&
                        str_in_list(prefix, known_projectiles, sizeof(known_projectiles) / sizeof(known_projectiles[0]))) {
                        shorthand_group = SHA_GROUP_PROJECTILE;
                        copy_trunc(entry_group_name, sizeof(entry_group_name), prefix);
                    } else if ((strcmp(suffix, "model") == 0 || strcmp(suffix, "animation") == 0 || strcmp(suffix, "texture") == 0) &&
                               str_in_list(prefix, known_vehicles, sizeof(known_vehicles) / sizeof(known_vehicles[0]))) {
                        shorthand_group = SHA_GROUP_VEHICLE;
                        copy_trunc(entry_group_name, sizeof(entry_group_name), prefix);
                    }
                }

                {
                    size_t tag_len = strlen(tag);
                    if (tag_len > strlen("-animation-controller") &&
                        strcmp(tag + tag_len - strlen("-animation-controller"), "-animation-controller") == 0) {
                        suffix = "-animation-controller";
                    }
                }

                if (strcmp(tag, "main-model") == 0 || strcmp(tag, "arm-model") == 0) {
                    if (is_hex64_string(value)) {
                        copy_trunc(logical_name, sizeof(logical_name), strcmp(tag, "main-model") == 0 ? "main" : "arm");
                        copy_trunc(hash_hex, sizeof(hash_hex), value);
                        entry_group = SHA_GROUP_PLAYER;
                        entry_group_name[0] = 0;
                        has_entry = true;
                    }
                } else if (shorthand_group == SHA_GROUP_PROJECTILE || shorthand_group == SHA_GROUP_VEHICLE) {
                    entry_group = shorthand_group;
                    if ((suffix && strcmp(suffix, "model") == 0) || (suffix && strcmp(suffix, "animation") == 0) || (suffix && strcmp(suffix, "texture") == 0)) {
                        if (is_hex64_string(value)) {
                            copy_trunc(logical_name, sizeof(logical_name), entry_group_name);
                            copy_trunc(hash_hex, sizeof(hash_hex), value);
                            has_entry = true;
                        }
                    }
                } else if (current_group == SHA_GROUP_GLOBAL && suffix && strcmp(suffix, "model") == 0) {
                    if (is_hex64_string(value)) {
                        copy_trunc(logical_name, sizeof(logical_name), tag);
                        logical_name[strlen(logical_name) - strlen("-model")] = 0;
                        copy_trunc(hash_hex, sizeof(hash_hex), value);
                        entry_group = SHA_GROUP_PLAYER;
                        entry_group_name[0] = 0;
                        has_entry = true;
                    }
                } else if (current_group == SHA_GROUP_GLOBAL && suffix && strcmp(suffix, "animation") == 0 && strcmp(tag, "animation-controller") != 0) {
                    if (is_hex64_string(value)) {
                        copy_trunc(logical_name, sizeof(logical_name), tag);
                        logical_name[strlen(logical_name) - strlen("-animation")] = 0;
                        copy_trunc(hash_hex, sizeof(hash_hex), value);
                        entry_group = SHA_GROUP_PLAYER;
                        entry_group_name[0] = 0;
                        has_entry = true;
                    }
                } else if (current_group == SHA_GROUP_PLAYER &&
                           (strcmp(tag, "model-main") == 0 || strcmp(tag, "model-arm") == 0 || strcmp(tag, "main-model") == 0 || strcmp(tag, "arm-model") == 0)) {
                    if (is_hex64_string(value)) {
                        if (strncmp(tag, "model-", 6) == 0) copy_trunc(logical_name, sizeof(logical_name), tag + 6);
                        else {
                            copy_trunc(logical_name, sizeof(logical_name), tag);
                            logical_name[strlen(logical_name) - strlen("-model")] = 0;
                        }
                        copy_trunc(hash_hex, sizeof(hash_hex), value);
                        has_entry = true;
                    }
                } else if (current_group == SHA_GROUP_PLAYER &&
                           (((strncmp(tag, "animation-", 10) == 0) && strcmp(tag, "animation-controller") != 0) ||
                            ((suffix && strcmp(suffix, "animation") == 0) && strcmp(tag, "animation-controller") != 0))) {
                    if (is_hex64_string(value)) {
                        if (strncmp(tag, "animation-", 10) == 0) copy_trunc(logical_name, sizeof(logical_name), tag + 10);
                        else {
                            copy_trunc(logical_name, sizeof(logical_name), tag);
                            logical_name[strlen(logical_name) - strlen("-animation")] = 0;
                        }
                        copy_trunc(hash_hex, sizeof(hash_hex), value);
                        has_entry = true;
                    }
                } else if ((current_group == SHA_GROUP_PROJECTILE || current_group == SHA_GROUP_VEHICLE) &&
                           (strcmp(tag, "model") == 0 || strcmp(tag, "animation") == 0)) {
                    if (is_hex64_string(value)) {
                        copy_trunc(logical_name, sizeof(logical_name), current_group_name);
                        copy_trunc(hash_hex, sizeof(hash_hex), value);
                        has_entry = true;
                    }
                } else if (current_group == SHA_GROUP_GLOBAL && suffix && strcmp(suffix, "-animation-controller") == 0) {
                    if (is_hex64_string(value)) {
                        copy_trunc(logical_name, sizeof(logical_name), tag);
                        logical_name[strlen(logical_name) - strlen("-animation-controller")] = 0;
                        copy_trunc(hash_hex, sizeof(hash_hex), value);
                        entry_group = SHA_GROUP_PLAYER;
                        entry_group_name[0] = 0;
                        has_entry = true;
                    }
                } else if ((current_group == SHA_GROUP_PLAYER || current_group == SHA_GROUP_PROJECTILE || current_group == SHA_GROUP_VEHICLE) &&
                           (strcmp(tag, "animation-controller") == 0 || strcmp(tag, "texture") == 0)) {
                    if (split_name_and_hash(value, parsed_name, sizeof(parsed_name), hash_hex, sizeof(hash_hex))) {
                        copy_trunc(logical_name, sizeof(logical_name), parsed_name[0] ? parsed_name : current_group_name);
                        has_entry = true;
                    }
                } else if (current_group == SHA_GROUP_GLOBAL && strcmp(tag, "texture") == 0) {
                    if (split_name_and_hash(value, parsed_name, sizeof(parsed_name), hash_hex, sizeof(hash_hex))) {
                        copy_trunc(logical_name, sizeof(logical_name), parsed_name);
                        entry_group = SHA_GROUP_PLAYER;
                        entry_group_name[0] = 0;
                        has_entry = true;
                    }
                } else if (current_group == SHA_GROUP_GLOBAL && (strcmp(tag, "sound") == 0 || strcmp(tag, "function") == 0)) {
                    if (split_name_and_hash(value, parsed_name, sizeof(parsed_name), hash_hex, sizeof(hash_hex))) {
                        copy_trunc(logical_name, sizeof(logical_name), parsed_name[0] ? parsed_name : tag);
                        has_entry = true;
                    }
                } else if (current_group == SHA_GROUP_GLOBAL && suffix && strcmp(suffix, "texture") == 0 && shorthand_group == SHA_GROUP_GLOBAL) {
                    if (is_hex64_string(value)) {
                        copy_trunc(logical_name, sizeof(logical_name), tag);
                        logical_name[strlen(logical_name) - strlen("-texture")] = 0;
                        copy_trunc(hash_hex, sizeof(hash_hex), value);
                        entry_group = SHA_GROUP_PLAYER;
                        entry_group_name[0] = 0;
                        has_entry = true;
                    }
                }

                if (has_entry) {
                    if (count == cap) {
                        cap = cap ? cap * 2 : 32;
                        entries = (SourceShaEntry *)xrealloc(entries, cap * sizeof(SourceShaEntry));
                    }
                    memset(&entries[count], 0, sizeof(entries[count]));
                    entries[count].group_kind = entry_group;
                    copy_trunc(entries[count].group_name, sizeof(entries[count].group_name), entry_group_name);
                    copy_trunc(entries[count].tag, sizeof(entries[count].tag), tag);
                    copy_trunc(entries[count].logical_name, sizeof(entries[count].logical_name), logical_name);
                    copy_trunc(entries[count].hash_hex, sizeof(entries[count].hash_hex), hash_hex);
                    count++;
                }
            }
        }
        free(trim);
        line = strtok(NULL, "\r\n");
    }
    free(copy);
    *out_entries = entries;
    *out_count = count;
    return count > 0;
}

static void collect_non_player_groups(const char *metadata_text, NonPlayerGroup **out_groups, size_t *out_count) {
    SourceShaEntry *entries = NULL;
    size_t entry_count = 0, count = 0, cap = 0, i, j;
    NonPlayerGroup *groups = NULL;
    if (!parse_source_sha256_entries(metadata_text, &entries, &entry_count)) {
        *out_groups = NULL;
        *out_count = 0;
        return;
    }
    for (i = 0; i < entry_count; ++i) {
        if (!(entries[i].group_kind == SHA_GROUP_PROJECTILE || entries[i].group_kind == SHA_GROUP_VEHICLE)) continue;
        for (j = 0; j < count; ++j) {
            if (groups[j].kind == entries[i].group_kind && strcmp(groups[j].name, entries[i].group_name) == 0) break;
        }
        if (j == count) {
            if (count == cap) {
                cap = cap ? cap * 2 : 8;
                groups = (NonPlayerGroup *)xrealloc(groups, cap * sizeof(NonPlayerGroup));
            }
            memset(&groups[count], 0, sizeof(groups[count]));
            groups[count].kind = entries[i].group_kind;
            groups[count].name = dup_str(entries[i].group_name);
            j = count++;
        }
        if (strcmp(entries[i].tag, "model") == 0 || strstr(entries[i].tag, "-model") != NULL) copy_trunc(groups[j].model_hash, sizeof(groups[j].model_hash), entries[i].hash_hex);
        else if (strcmp(entries[i].tag, "animation") == 0 || strstr(entries[i].tag, "-animation") != NULL) copy_trunc(groups[j].animation_hash, sizeof(groups[j].animation_hash), entries[i].hash_hex);
        else if (strcmp(entries[i].tag, "texture") == 0 || strstr(entries[i].tag, "-texture") != NULL) copy_trunc(groups[j].texture_hash, sizeof(groups[j].texture_hash), entries[i].hash_hex);
    }
    free(entries);
    *out_groups = groups;
    *out_count = count;
}

static bool infer_non_player_match_id(const char *name, char out[128]) {
    static const char *known[] = {"arrow", "trident", "fishing_bobber", "firework_rocket", "boat", "chest_boat", "horse", "minecart"};
    size_t i;
    if (!name || !name[0]) return false;
    if (strchr(name, ':')) {
        copy_trunc(out, 128, name);
        return true;
    }
    for (i = 0; i < sizeof(known) / sizeof(known[0]); ++i) {
        if (strcmp(name, known[i]) == 0) {
            snprintf(out, 128, "minecraft:%s", name);
            return true;
        }
    }
    return false;
}

static char **collect_json_name_values(const wchar_t *path, size_t *out_count) {
    Buffer buf;
    char *text, *cursor;
    char **items = NULL;
    size_t count = 0, cap = 0;
    if (GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES) {
        *out_count = 0;
        return NULL;
    }
    buf = read_all_file(path);
    text = (char *)xmalloc(buf.size + 1);
    memcpy(text, buf.data, buf.size);
    text[buf.size] = 0;
    cursor = text;
    while ((cursor = strstr(cursor, "\"name\"")) != NULL) {
        char *colon = strchr(cursor, ':');
        char *quote1, *quote2;
        if (!colon) break;
        quote1 = strchr(colon, '"');
        if (!quote1) break;
        quote2 = strchr(quote1 + 1, '"');
        if (!quote2) break;
        if (count == cap) {
            cap = cap ? cap * 2 : 16;
            items = (char **)xrealloc(items, cap * sizeof(char *));
        }
        items[count] = (char *)xmalloc((size_t)(quote2 - quote1));
        memcpy(items[count], quote1 + 1, (size_t)(quote2 - quote1 - 1));
        items[count][quote2 - quote1 - 1] = 0;
        count++;
        cursor = quote2 + 1;
    }
    free(text);
    buffer_free(&buf);
    *out_count = count;
    return items;
}

static char **collect_animation_bone_names_from_raw(const wchar_t *path, size_t *out_count) {
    return collect_json_name_values(path, out_count);
}

static size_t count_name_set_overlap(char **a, size_t a_count, char **b, size_t b_count) {
    size_t i, j, overlap = 0;
    for (i = 0; i < a_count; ++i) {
        for (j = 0; j < b_count; ++j) {
            if (strcmp(a[i], b[j]) == 0) {
                overlap++;
                break;
            }
        }
    }
    return overlap;
}

static void free_name_list(char **items, size_t count) {
    size_t i;
    for (i = 0; i < count; ++i) free(items[i]);
    free(items);
}

static ptrdiff_t find_extra_model_by_hash(const ExtraModelInfo *items, size_t count, const char *hash_hex) {
    size_t i;
    if (!hash_hex || !hash_hex[0]) return -1;
    for (i = 0; i < count; ++i) {
        if (items[i].hash_hex[0] && strcmp(items[i].hash_hex, hash_hex) == 0) return (ptrdiff_t)i;
    }
    return -1;
}

static ptrdiff_t choose_extra_model_by_animation_overlap(const wchar_t *animation_raw_path, const ExtraModelInfo *items, size_t count, const bool *used) {
    char **anim_names = NULL;
    size_t anim_count = 0, i, best_overlap = 0, second_overlap = 0;
    ptrdiff_t best_index = -1;
    anim_names = collect_animation_bone_names_from_raw(animation_raw_path, &anim_count);
    if (!anim_names || anim_count == 0) {
        free_name_list(anim_names, anim_count);
        return -1;
    }
    for (i = 0; i < count; ++i) {
        char **model_names = NULL;
        size_t model_count = 0, overlap;
        if (used && used[i]) continue;
        if (!items[i].json_path) continue;
        model_names = collect_json_name_values(items[i].json_path, &model_count);
        overlap = count_name_set_overlap(anim_names, anim_count, model_names, model_count);
        free_name_list(model_names, model_count);
        if (overlap == 0) continue;
        if (overlap > best_overlap) {
            second_overlap = best_overlap;
            best_overlap = overlap;
            best_index = (ptrdiff_t)i;
        } else if (overlap > second_overlap) {
            second_overlap = overlap;
        }
    }
    free_name_list(anim_names, anim_count);
    if (best_overlap == 0 || best_overlap == second_overlap) return -1;
    return best_index;
}

static const AnimationSectionInfo *find_animation_section_for_group(const AnimationRecoveryResult *animations, SourceShaGroupKind kind, const char *name) {
    size_t i;
    if (!animations || !name || !name[0]) return NULL;
    for (i = 0; i < animations->section_count; ++i) {
        const char *label = normalize_section_label(animations->sections[i].label);
        const char *want = normalize_section_label(name);
        if (animations->sections[i].parsed_count == 0) continue;
        if (animations->sections[i].group_kind != kind) continue;
        if (label && want && strcmp(label, want) == 0) return &animations->sections[i];
    }
    return NULL;
}

static bool find_section_bounds_by_hash(const uint8_t *stage2, size_t size, const char *metadata_text, const char *hash_hex, size_t *out_hash_pos, size_t *out_section_end) {
    SourceShaEntry *entries = NULL;
    size_t entry_count = 0, i, section_end;
    bool found = false;
    if (!hash_hex || !hash_hex[0] || !parse_source_sha256_entries(metadata_text, &entries, &entry_count)) return false;
    for (i = 0; i < entry_count; ++i) {
        if (strcmp(entries[i].hash_hex, hash_hex) != 0) continue;
        {
            const uint8_t *hit = find_ascii_bytes(stage2, size, entries[i].hash_hex);
            if (!hit) continue;
            *out_hash_pos = (size_t)(hit - stage2);
            found = true;
            break;
        }
    }
    if (!found) {
        free(entries);
        return false;
    }
    section_end = size;
    for (i = 0; i < entry_count; ++i) {
        const uint8_t *next_hit;
        size_t next_pos;
        if (strcmp(entries[i].hash_hex, hash_hex) == 0) continue;
        next_hit = find_ascii_bytes(stage2, size, entries[i].hash_hex);
        if (!next_hit) continue;
        next_pos = (size_t)(next_hit - stage2);
        if (next_pos > *out_hash_pos && next_pos < section_end) section_end = next_pos;
    }
    free(entries);
    *out_section_end = section_end;
    return true;
}

static bool recover_group_model_json(const uint8_t *stage2, size_t size, const char *metadata_text, const char *hash_hex, const wchar_t *dst_json, const char *identifier, char mode_out[64]) {
    Node *nodes = NULL;
    size_t node_count = 0, hash_pos = 0, section_end = size;
    char mode[64];
    size_t payload_start = 0, node_scan_start = 0, leading_cube_count = 0;
    GeometryDescription geo_desc;
    bool have_geo_desc = false;
    if (!find_section_bounds_by_hash(stage2, size, metadata_text, hash_hex, &hash_pos, &section_end)) return false;
    memset(mode, 0, sizeof(mode));
    if (!resolve_nodes_from_section(stage2, size, hash_pos, section_end, identifier, hash_hex, &nodes, &node_count, mode, &payload_start, &node_scan_start, &leading_cube_count)) {
        return false;
    }
    have_geo_desc = extract_geometry_description(stage2, hash_pos, section_end, &geo_desc);
    write_geometry_json(nodes, node_count, dst_json, identifier, have_geo_desc ? &geo_desc : NULL, 128, 128);
    free_nodes(nodes, node_count);
    copy_trunc(mode_out, 64, mode);
    (void)payload_start;
    (void)node_scan_start;
    (void)leading_cube_count;
    return true;
}

static void append_non_player_output(NonPlayerOutput **items, size_t *count, size_t *cap, const NonPlayerOutput *src) {
    if (*count == *cap) {
        *cap = *cap ? *cap * 2 : 4;
        *items = (NonPlayerOutput *)xrealloc(*items, *cap * sizeof(NonPlayerOutput));
    }
    (*items)[*count] = *src;
    (*count)++;
}

static void append_string_dup(char ***items, size_t *count, size_t *cap, const char *value) {
    if (*count == *cap) {
        *cap = *cap ? *cap * 2 : 8;
        *items = (char **)xrealloc(*items, *cap * sizeof(char *));
    }
    (*items)[*count] = dup_str(value ? value : "");
    (*count)++;
}

static bool source_sha_entry_is_controller(const SourceShaEntry *entry) {
    return entry && (strcmp(entry->tag, "animation-controller") == 0 || strstr(entry->tag, "-animation-controller") != NULL);
}

static char *sanitize_output_basename_dup(const char *name, const char *default_name) {
    const char *fallback = default_name ? default_name : "output";
    size_t len = strlen(name ? name : ""), i, w = 0;
    char *out = (char *)xmalloc(len + 16);
    for (i = 0; i < len; ++i) {
        unsigned char ch = (unsigned char)name[i];
        if (ch == '/' || ch == '\\' || ch == '<' || ch == '>' || ch == ':' || ch == '"' || ch == '|' || ch == '?' || ch == '*') out[w++] = '_';
        else out[w++] = (char)ch;
    }
    while (w > 0 && (out[w - 1] == ' ' || out[w - 1] == '.')) w--;
    if (w == 0) {
        free(out);
        return dup_str(fallback);
    }
    out[w] = 0;
    return out;
}

static char *texture_relpath_from_name_dup(const char *name, const char *default_stem) {
    const char *input = (name && name[0]) ? name : (default_stem ? default_stem : "skin");
    const char *slash = strchr(input, '/');
    Buffer safe;
    const char *base = input;
    const char *variant = NULL;
    const char *stem = (default_stem && default_stem[0]) ? default_stem : "skin";
    memset(&safe, 0, sizeof(safe));
    if (slash) {
        size_t base_len = (size_t)(slash - input);
        base = input;
        variant = slash + 1;
        if (base_len == 0) base = stem;
    }
    if (slash) {
        size_t i;
        for (i = 0; i < (size_t)(slash - base); ++i) {
            char ch = base[i];
            if (isalnum((unsigned char)ch) || ch == '_' || ch == '.' || ch == '-') buffer_append_u8(&safe, (uint8_t)ch);
            else buffer_append_u8(&safe, '_');
        }
    } else {
        size_t i;
        for (i = 0; input[i]; ++i) {
            char ch = input[i];
            if (isalnum((unsigned char)ch) || ch == '_' || ch == '.' || ch == '-') buffer_append_u8(&safe, (uint8_t)ch);
            else buffer_append_u8(&safe, '_');
        }
    }
    if (safe.size == 0) buffer_append(&safe, stem, strlen(stem));
    buffer_append_u8(&safe, 0);
    {
        const char *safe_base = (const char *)safe.data;
        char *out;
        size_t need;
        if (!variant || !variant[0]) {
            need = strlen(safe_base) + 32;
            out = (char *)xmalloc(need);
            snprintf(out, need, "textures/%s.png", safe_base);
        } else if (strcmp(variant, "specular") == 0) {
            need = strlen(safe_base) + 32;
            out = (char *)xmalloc(need);
            snprintf(out, need, "textures/%s_s.png", safe_base);
        } else if (strcmp(variant, "normal") == 0) {
            need = strlen(safe_base) + 32;
            out = (char *)xmalloc(need);
            snprintf(out, need, "textures/%s_n.png", safe_base);
        } else {
            Buffer safe_variant;
            size_t i;
            memset(&safe_variant, 0, sizeof(safe_variant));
            for (i = 0; variant[i]; ++i) {
                char ch = variant[i];
                if (isalnum((unsigned char)ch) || ch == '_' || ch == '.' || ch == '-') buffer_append_u8(&safe_variant, (uint8_t)ch);
                else buffer_append_u8(&safe_variant, '_');
            }
            if (safe_variant.size == 0) buffer_append(&safe_variant, "uv", 2);
            buffer_append_u8(&safe_variant, 0);
            need = strlen(safe_base) + safe_variant.size + 32;
            out = (char *)xmalloc(need);
            snprintf(out, need, "textures/%s_%s.png", safe_base, (char *)safe_variant.data);
            buffer_free(&safe_variant);
        }
        buffer_free(&safe);
        return out;
    }
}

static bool decode_texture_payload(const uint8_t *payload, size_t payload_size, Buffer *out_data, const char **out_ext) {
    memset(out_data, 0, sizeof(*out_data));
    if (!payload || payload_size == 0) return false;
    if (payload_size >= 8 && memcmp(payload, "\x89PNG\r\n\x1a\n", 8) == 0) {
        buffer_append(out_data, payload, payload_size);
        *out_ext = ".png";
        return true;
    }
    if (payload_size >= 12 && memcmp(payload, "RIFF", 4) == 0 && memcmp(payload + 8, "WEBP", 4) == 0) {
        if (decode_webp_to_png_wic(payload, payload_size, out_data)) {
            *out_ext = ".png";
            return true;
        }
        buffer_append(out_data, payload, payload_size);
        *out_ext = ".webp";
        return true;
    }
    return false;
}

static ptrdiff_t find_named_blob(const NamedBlob *items, size_t count, const char *name) {
    size_t i;
    for (i = 0; i < count; ++i) {
        if (items[i].name && name && strcmp(items[i].name, name) == 0) return (ptrdiff_t)i;
    }
    return -1;
}

static ptrdiff_t find_player_texture_output(const PlayerTextureOutput *items, size_t count, const char *name) {
    size_t i;
    for (i = 0; i < count; ++i) {
        if (items[i].name && name && strcmp(items[i].name, name) == 0) return (ptrdiff_t)i;
    }
    return -1;
}

static void append_player_texture_output(PlayerTextureOutput **items, size_t *count, size_t *cap, const char *name, const char *relpath) {
    if (find_player_texture_output(*items, *count, name) >= 0) return;
    if (*count == *cap) {
        *cap = *cap ? *cap * 2 : 8;
        *items = (PlayerTextureOutput *)xrealloc(*items, *cap * sizeof(PlayerTextureOutput));
    }
    (*items)[*count].name = dup_str(name ? name : "");
    (*items)[*count].relpath = dup_str(relpath ? relpath : "");
    (*count)++;
}

static ptrdiff_t find_controller_output_relpath(const ControllerOutput *items, size_t count, const char *relpath) {
    size_t i;
    for (i = 0; i < count; ++i) {
        if (items[i].relpath && relpath && strcmp(items[i].relpath, relpath) == 0) return (ptrdiff_t)i;
    }
    return -1;
}

static void append_controller_output(ControllerOutput **items, size_t *count, size_t *cap, const char *name, const char *hash_hex, const char *record_name, const char *relpath, const char *status, size_t controller_count) {
    if (*count == *cap) {
        *cap = *cap ? *cap * 2 : 8;
        *items = (ControllerOutput *)xrealloc(*items, *cap * sizeof(ControllerOutput));
    }
    memset(&(*items)[*count], 0, sizeof((*items)[*count]));
    (*items)[*count].name = dup_str(name ? name : "");
    copy_trunc((*items)[*count].hash_hex, sizeof((*items)[*count].hash_hex), hash_hex ? hash_hex : "");
    (*items)[*count].record_name = record_name ? dup_str(record_name) : NULL;
    (*items)[*count].relpath = relpath ? dup_str(relpath) : NULL;
    (*items)[*count].status = dup_str(status ? status : "");
    (*items)[*count].controller_count = controller_count;
    (*count)++;
}

static char *build_unique_named_output_relpath_dup(const char *folder, const char *basename, const char *ext, const PlayerTextureOutput *items, size_t count) {
    char candidate[512];
    size_t index = 1, i;
    snprintf(candidate, sizeof(candidate), "%s/%s%s", folder, basename, ext);
    while (1) {
        bool conflict = false;
        for (i = 0; i < count; ++i) {
            if (items[i].relpath && strcmp(items[i].relpath, candidate) == 0) {
                conflict = true;
                break;
            }
        }
        if (!conflict) return dup_str(candidate);
        index++;
        snprintf(candidate, sizeof(candidate), "%s/%s_%zu%s", folder, basename, index, ext);
    }
}

static bool parse_legacy_texture_payloads(const uint8_t *stage2, size_t size, const SourceShaEntry *entries, size_t entry_count, NamedBlob **out_items, size_t *out_count) {
    const SourceShaEntry *legacy_controller = NULL;
    Buffer trailer;
    const uint8_t *trailer_hit;
    size_t trailer_pos, trailer_size, pos, i;
    uint32_t texture_count;
    NamedBlob *items = NULL;
    *out_items = NULL;
    *out_count = 0;
    for (i = 0; i < entry_count; ++i) {
        if (source_sha_entry_is_controller(&entries[i]) && strchr(entries[i].logical_name, '/')) {
            legacy_controller = &entries[i];
            break;
        }
    }
    if (!legacy_controller) return false;
    if (!build_legacy_record_trailer(legacy_controller->logical_name, legacy_controller->hash_hex, &trailer)) return false;
    trailer_size = trailer.size;
    trailer_hit = find_bytes(stage2, size, trailer.data, trailer.size);
    buffer_free(&trailer);
    if (!trailer_hit) return false;
    trailer_pos = (size_t)(trailer_hit - stage2);
    pos = trailer_pos + trailer_size;
    if (!read_varint_bound(stage2, &pos, size, &texture_count) || texture_count == 0 || texture_count > 16) return false;
    items = (NamedBlob *)xcalloc(texture_count, sizeof(NamedBlob));
    for (i = 0; i < texture_count; ++i) {
        char *name = NULL;
        uint32_t rgba_size, width, height;
        Buffer png;
        if (!read_varstr_bound_dup(stage2, &pos, size, &name)) goto fail;
        if (!read_varint_bound(stage2, &pos, size, &rgba_size) || rgba_size == 0 || pos + rgba_size > size) {
            free(name);
            goto fail;
        }
        {
            size_t meta_pos = pos + rgba_size;
            if (!read_varint_bound(stage2, &meta_pos, size, &width) || !read_varint_bound(stage2, &meta_pos, size, &height) || meta_pos >= size) {
                free(name);
                goto fail;
            }
            meta_pos++;
            if (width == 0 || height == 0 || (size_t)width * (size_t)height * 4 != rgba_size) {
                free(name);
                goto fail;
            }
            png = make_png_rgba((int)width, (int)height, stage2 + pos);
            pos = meta_pos;
        }
        items[i].name = name;
        items[i].data = png;
    }
    *out_items = items;
    *out_count = texture_count;
    return true;

fail:
    free_named_blobs(items, texture_count);
    return false;
}

static bool parse_legacy_named_hash_trailer_bounds(const uint8_t *stage2, size_t size, const SourceShaEntry *entries, size_t entry_count, size_t *out_start, size_t *out_end) {
    Buffer trailer;
    const uint8_t *first_hit;
    size_t first_pos, start;
    if (!entries || entry_count == 0) return false;
    if (!build_legacy_record_trailer(entries[0].logical_name, entries[0].hash_hex, &trailer)) return false;
    first_hit = find_bytes(stage2, size, trailer.data, trailer.size);
    buffer_free(&trailer);
    if (!first_hit) return false;
    first_pos = (size_t)(first_hit - stage2);
    for (start = (first_pos > 5 ? first_pos - 5 : 0); start <= first_pos; ++start) {
        uint32_t count;
        size_t pos = start, i;
        bool ok = true;
        if (!read_varint_bound(stage2, &pos, size, &count) || count != entry_count) continue;
        for (i = 0; i < entry_count; ++i) {
            char *name = NULL;
            if (!read_varstr_bound_dup(stage2, &pos, size, &name)) { ok = false; break; }
            if (strcmp(name, entries[i].logical_name) != 0 || pos >= size || stage2[pos] != '@') {
                free(name);
                ok = false;
                break;
            }
            free(name);
            pos++;
            if (pos + 64 > size || memcmp(stage2 + pos, entries[i].hash_hex, 64) != 0) {
                ok = false;
                break;
            }
            pos += 64;
        }
        if (ok) {
            *out_start = start;
            *out_end = pos;
            return true;
        }
    }
    return false;
}

static bool parse_legacy_sound_payloads(const uint8_t *stage2, size_t size, const SourceShaEntry *entries, size_t entry_count, NamedBlob **out_items, size_t *out_count) {
    SourceShaEntry *sound_entries = NULL;
    size_t sound_count = 0, sound_cap = 0;
    size_t trailer_start = 0, trailer_end = 0, i, candidate_count = 0, candidate_cap = 0;
    size_t *candidate_starts = NULL;
    NamedBlob *best_items = NULL;
    size_t best_score_count = 0;
    ptrdiff_t best_gap = -1, best_span = -1;
    *out_items = NULL;
    *out_count = 0;
    for (i = 0; i < entry_count; ++i) {
        if (entries[i].group_kind != SHA_GROUP_GLOBAL || strcmp(entries[i].tag, "sound") != 0) continue;
        if (sound_count == sound_cap) {
            sound_cap = sound_cap ? sound_cap * 2 : 8;
            sound_entries = (SourceShaEntry *)xrealloc(sound_entries, sound_cap * sizeof(SourceShaEntry));
        }
        sound_entries[sound_count++] = entries[i];
    }
    if (sound_count == 0) {
        free(sound_entries);
        return false;
    }
    if (!parse_legacy_named_hash_trailer_bounds(stage2, size, sound_entries, sound_count, &trailer_start, &trailer_end)) {
        free(sound_entries);
        return false;
    }
    for (i = 0; i < sound_count; ++i) {
        Buffer prefix;
        const uint8_t *occ;
        size_t search_pos = 0;
        memset(&prefix, 0, sizeof(prefix));
        append_varint(&prefix, (uint32_t)strlen(sound_entries[i].logical_name));
        buffer_append(&prefix, sound_entries[i].logical_name, strlen(sound_entries[i].logical_name));
        while ((occ = find_bytes(stage2 + search_pos, trailer_start - search_pos, prefix.data, prefix.size)) != NULL) {
            size_t occ_pos = search_pos + (size_t)(occ - (stage2 + search_pos));
            size_t start_min = occ_pos > 5 ? occ_pos - 5 : 0, start_max = occ_pos;
            size_t start;
            for (start = start_min; start <= start_max; ++start) {
                if (!buffer_contains_size_t(candidate_starts, candidate_count, start)) {
                    if (candidate_count == candidate_cap) {
                        candidate_cap = candidate_cap ? candidate_cap * 2 : 16;
                        candidate_starts = (size_t *)xrealloc(candidate_starts, candidate_cap * sizeof(size_t));
                    }
                    candidate_starts[candidate_count++] = start;
                }
            }
            search_pos = occ_pos + 1;
            if (search_pos >= trailer_start) break;
        }
        buffer_free(&prefix);
    }
    for (i = 0; i < candidate_count; ++i) {
        uint32_t count;
        size_t pos = candidate_starts[i], j;
        NamedBlob *items;
        bool ok = true;
        ptrdiff_t gap, span;
        if (!read_varint_bound(stage2, &pos, trailer_start, &count) || count != sound_count) continue;
        items = (NamedBlob *)xcalloc(sound_count, sizeof(NamedBlob));
        for (j = 0; j < sound_count; ++j) {
            char *name = NULL;
            uint32_t payload_size;
            if (!read_varstr_bound_dup(stage2, &pos, trailer_start, &name) || !read_varint_bound(stage2, &pos, trailer_start, &payload_size) || pos + payload_size > trailer_start) {
                free(name);
                ok = false;
                break;
            }
            if (payload_size < 4 || memcmp(stage2 + pos, "OggS", 4) != 0) {
                free(name);
                ok = false;
                break;
            }
            items[j].name = name;
            buffer_append(&items[j].data, stage2 + pos, payload_size);
            pos += payload_size;
        }
        if (!ok) {
            free_named_blobs(items, sound_count);
            continue;
        }
        gap = (ptrdiff_t)(trailer_start - pos);
        span = (ptrdiff_t)(trailer_start - candidate_starts[i]);
        if (gap < 0 || gap > 8) {
            free_named_blobs(items, sound_count);
            continue;
        }
        for (j = 0; j < (size_t)gap; ++j) {
            if (!(stage2[pos + j] == 0 || stage2[pos + j] == 1)) {
                ok = false;
                break;
            }
        }
        if (!ok) {
            free_named_blobs(items, sound_count);
            continue;
        }
        if (best_items == NULL || (sound_count > best_score_count) || (sound_count == best_score_count && gap < best_gap) || (sound_count == best_score_count && gap == best_gap && span > best_span)) {
            free_named_blobs(best_items, best_score_count);
            best_items = items;
            best_score_count = sound_count;
            best_gap = gap;
            best_span = span;
        } else {
            free_named_blobs(items, sound_count);
        }
    }
    free(sound_entries);
    free(candidate_starts);
    if (!best_items) return false;
    *out_items = best_items;
    *out_count = best_score_count;
    return true;
}

static void materialize_metadata_texture_aliases(const SourceShaEntry *entries, size_t entry_count, const wchar_t *pack_dir, PlayerTextureOutput **items, size_t *count, size_t *cap) {
    size_t i;
    for (i = 0; i < entry_count; ++i) {
        const char *name;
        char *relpath;
        wchar_t *dst_path;
        char base[128], candidate_rel[512];
        const char *variant;
        wchar_t *src_path = NULL;
        const char *slash;
        if (!(entries[i].group_kind == SHA_GROUP_PLAYER || entries[i].group_kind == SHA_GROUP_GLOBAL)) continue;
        if (strcmp(entries[i].tag, "texture") != 0) continue;
        name = entries[i].logical_name[0] ? entries[i].logical_name : "skin";
        relpath = texture_relpath_from_name_dup(name, "skin");
        dst_path = build_rel_wpath(pack_dir, relpath);
        if (file_exists_w(dst_path)) {
            append_player_texture_output(items, count, cap, name, relpath);
            free(dst_path);
            free(relpath);
            continue;
        }
        slash = strchr(name, '/');
        if (slash) {
            size_t base_len = (size_t)(slash - name);
            if (base_len >= sizeof(base)) base_len = sizeof(base) - 1;
            memcpy(base, name, base_len);
            base[base_len] = 0;
            variant = slash + 1;
        } else {
            copy_trunc(base, sizeof(base), name);
            variant = "uv";
        }
        if (strcmp(variant, "specular") == 0) {
            snprintf(candidate_rel, sizeof(candidate_rel), "textures/texture_00_%s_s.png", base);
            src_path = build_rel_wpath(pack_dir, candidate_rel);
            if (!file_exists_w(src_path)) {
                free(src_path);
                snprintf(candidate_rel, sizeof(candidate_rel), "textures/%s_s.png", base);
                src_path = build_rel_wpath(pack_dir, candidate_rel);
            }
            if (!file_exists_w(src_path)) {
                free(src_path);
                snprintf(candidate_rel, sizeof(candidate_rel), "textures/%s_specular.png", base);
                src_path = build_rel_wpath(pack_dir, candidate_rel);
            }
        } else if (strcmp(variant, "normal") == 0) {
            snprintf(candidate_rel, sizeof(candidate_rel), "textures/texture_00_%s_n.png", base);
            src_path = build_rel_wpath(pack_dir, candidate_rel);
            if (!file_exists_w(src_path)) {
                free(src_path);
                snprintf(candidate_rel, sizeof(candidate_rel), "textures/%s_n.png", base);
                src_path = build_rel_wpath(pack_dir, candidate_rel);
            }
            if (!file_exists_w(src_path)) {
                free(src_path);
                snprintf(candidate_rel, sizeof(candidate_rel), "textures/%s_normal.png", base);
                src_path = build_rel_wpath(pack_dir, candidate_rel);
            }
        } else {
            snprintf(candidate_rel, sizeof(candidate_rel), "textures/texture_00_%s.png", base);
            src_path = build_rel_wpath(pack_dir, candidate_rel);
            if (!file_exists_w(src_path)) {
                free(src_path);
                snprintf(candidate_rel, sizeof(candidate_rel), "textures/%s.png", base);
                src_path = build_rel_wpath(pack_dir, candidate_rel);
            }
        }
        if (src_path && file_exists_w(src_path)) {
            copy_file_w(src_path, dst_path);
            append_player_texture_output(items, count, cap, name, relpath);
        }
        free(src_path);
        free(dst_path);
        free(relpath);
    }
}

static void materialize_resource_texture_aliases(const SourceShaEntry *entries, size_t entry_count, const ResourceRecord *resources, size_t resource_count, const wchar_t *restored_dir, const wchar_t *pack_dir, PlayerTextureOutput **items, size_t *count, size_t *cap) {
    size_t i, j;
    for (i = 0; i < entry_count; ++i) {
        const char *name;
        char *relpath;
        wchar_t *dst_path;
        if (!(entries[i].group_kind == SHA_GROUP_PLAYER || entries[i].group_kind == SHA_GROUP_GLOBAL)) continue;
        if (strcmp(entries[i].tag, "texture") != 0) continue;
        name = entries[i].logical_name[0] ? entries[i].logical_name : "skin";
        relpath = texture_relpath_from_name_dup(name, "skin");
        dst_path = build_rel_wpath(pack_dir, relpath);
        if (file_exists_w(dst_path)) {
            append_player_texture_output(items, count, cap, name, relpath);
            free(dst_path);
            free(relpath);
            continue;
        }
        for (j = 0; j < resource_count; ++j) {
            wchar_t *src_path;
            if (!resources[j].rel_path || !strstr(resources[j].rel_path, ".png")) continue;
            if (!(resources[j].name && strcmp(resources[j].name, name) == 0)) continue;
            src_path = build_rel_wpath(restored_dir, resources[j].rel_path);
            if (file_exists_w(src_path)) {
                copy_file_w(src_path, dst_path);
                append_player_texture_output(items, count, cap, name, relpath);
                free(src_path);
                break;
            }
            free(src_path);
        }
        free(dst_path);
        free(relpath);
    }
}

static void materialize_resource_sound_aliases(const SourceShaEntry *entries, size_t entry_count, const ResourceRecord *resources, size_t resource_count, const wchar_t *restored_dir, const wchar_t *pack_dir, PlayerTextureOutput **items, size_t *count, size_t *cap) {
    size_t i, j;
    for (i = 0; i < entry_count; ++i) {
        const char *name;
        char *base_name, *relpath;
        wchar_t *dst_path;
        if (!(entries[i].group_kind == SHA_GROUP_GLOBAL && strcmp(entries[i].tag, "sound") == 0)) continue;
        name = entries[i].logical_name[0] ? entries[i].logical_name : entries[i].hash_hex;
        if (find_player_texture_output(*items, *count, name) >= 0) continue;
        base_name = sanitize_output_basename_dup(name, "sound");
        relpath = build_unique_named_output_relpath_dup("sounds", base_name, ".ogg", *items, *count);
        dst_path = build_rel_wpath(pack_dir, relpath);
        if (file_exists_w(dst_path)) {
            append_player_texture_output(items, count, cap, name, relpath);
            free(dst_path);
            free(relpath);
            free(base_name);
            continue;
        }
        for (j = 0; j < resource_count; ++j) {
            wchar_t *src_path;
            if (!resources[j].rel_path || !strstr(resources[j].rel_path, ".ogg")) continue;
            if (!(resources[j].name && strcmp(resources[j].name, name) == 0)) continue;
            src_path = build_rel_wpath(restored_dir, resources[j].rel_path);
            if (file_exists_w(src_path)) {
                copy_file_w(src_path, dst_path);
                append_player_texture_output(items, count, cap, name, relpath);
                free(src_path);
                break;
            }
            free(src_path);
        }
        free(dst_path);
        free(relpath);
        free(base_name);
    }
}

static bool recover_pack_controllers(const uint8_t *stage2, size_t size, const char *metadata_text, const wchar_t *pack_dir, ControllerOutput **out_items, size_t *out_count) {
    SourceShaEntry *entries = NULL;
    size_t entry_count = 0, i;
    ControllerOutput *items = NULL;
    size_t count = 0, cap = 0;
    bool declared = false;
    *out_items = NULL;
    *out_count = 0;
    if (parse_source_sha256_entries(metadata_text, &entries, &entry_count)) {
        for (i = 0; i < entry_count; ++i) {
            ControllerRecord record;
            size_t section_end = size;
            const char *name_hint;
            char *relpath;
            Buffer json;
            wchar_t *controller_path;
            bool duplicate_hash = false;
            size_t j;
            if (!source_sha_entry_is_controller(&entries[i]) || !entries[i].hash_hex[0]) continue;
            declared = true;
            for (j = 0; j < i; ++j) {
                if (source_sha_entry_is_controller(&entries[j]) && strcmp(entries[j].hash_hex, entries[i].hash_hex) == 0) {
                    duplicate_hash = true;
                    break;
                }
            }
            if (duplicate_hash) continue;
            name_hint = entries[i].logical_name[0] ? entries[i].logical_name : "animation_controllers";
            if (!find_section_bounds_by_hash(stage2, size, metadata_text, entries[i].hash_hex, &j, &section_end)) section_end = size;
            memset(&record, 0, sizeof(record));
            memset(&json, 0, sizeof(json));
            if (!parse_animation_controller_record_by_hash(stage2, size, entries[i].hash_hex, name_hint, section_end, &record)) {
                append_controller_output(&items, &count, &cap, name_hint, entries[i].hash_hex, NULL, NULL, "direct_parse_error", 0);
                continue;
            }
            relpath = controller_relpath_from_name_dup(name_hint[0] ? name_hint : (record.record_name ? record.record_name : "animation_controllers"));
            if (find_controller_output_relpath(items, count, relpath) >= 0) {
                free(relpath);
                free_controller_record(&record);
                continue;
            }
            serialize_controller_record_json(&record, &json);
            controller_path = build_rel_wpath(pack_dir, relpath);
            write_all_file(controller_path, json.data, json.size);
            append_controller_output(&items, &count, &cap, name_hint, entries[i].hash_hex, record.record_name, relpath, "ok", record.controller_count);
            free(controller_path);
            free(relpath);
            buffer_free(&json);
            free_controller_record(&record);
        }
        free(entries);
    }
    if (count == 0) {
        ControllerRecord record;
        Buffer json;
        char *relpath;
        wchar_t *controller_path;
        memset(&record, 0, sizeof(record));
        memset(&json, 0, sizeof(json));
        if (parse_animation_controller_record_auto(stage2, size, &record)) {
            relpath = controller_relpath_from_name_dup(record.record_name ? record.record_name : "main.animation_controllers");
            controller_path = build_rel_wpath(pack_dir, relpath);
            serialize_controller_record_json(&record, &json);
            write_all_file(controller_path, json.data, json.size);
            append_controller_output(&items, &count, &cap, "main.animation_controllers", "", record.record_name, relpath, "ok_fallback_scan", record.controller_count);
            free(controller_path);
            free(relpath);
            buffer_free(&json);
            free_controller_record(&record);
        } else {
            append_controller_output(&items, &count, &cap, "main.animation_controllers", "", NULL, NULL, declared ? "fallback_scan_error" : "not_declared_and_not_found", 0);
        }
    }
    *out_items = items;
    *out_count = count;
    for (i = 0; i < count; ++i) if (items[i].relpath && items[i].relpath[0]) return true;
    return false;
}

static void recover_sound_outputs(const uint8_t *stage2, size_t size, const char *metadata_text, const wchar_t *pack_dir, PlayerTextureOutput **out_items, size_t *out_count) {
    SourceShaEntry *entries = NULL;
    size_t entry_count = 0, i;
    NamedBlob *legacy_items = NULL;
    size_t legacy_count = 0;
    PlayerTextureOutput *items = NULL;
    size_t count = 0, cap = 0;
    if (!parse_source_sha256_entries(metadata_text, &entries, &entry_count)) {
        *out_items = NULL;
        *out_count = 0;
        return;
    }
    parse_legacy_sound_payloads(stage2, size, entries, entry_count, &legacy_items, &legacy_count);
    for (i = 0; i < entry_count; ++i) {
        const uint8_t *payload = NULL;
        size_t payload_size = 0;
        char *base_name, *relpath;
        const char *name;
        const char *ext;
        wchar_t *dst_path;
        ptrdiff_t legacy_index;
        bool duplicate_hash = false;
        size_t j;
        if (!(entries[i].group_kind == SHA_GROUP_GLOBAL && strcmp(entries[i].tag, "sound") == 0)) continue;
        for (j = 0; j < i; ++j) {
            if (entries[j].group_kind == SHA_GROUP_GLOBAL && strcmp(entries[j].tag, "sound") == 0 && strcmp(entries[j].hash_hex, entries[i].hash_hex) == 0) {
                duplicate_hash = true;
                break;
            }
        }
        if (duplicate_hash) continue;
        name = entries[i].logical_name[0] ? entries[i].logical_name : entries[i].hash_hex;
        if (!extract_hashed_payload(stage2, size, entries[i].hash_hex, &payload, &payload_size) || !(payload_size >= 4 && memcmp(payload, "OggS", 4) == 0)) {
            legacy_index = find_named_blob(legacy_items, legacy_count, name);
            if (legacy_index >= 0) {
                payload = legacy_items[legacy_index].data.data;
                payload_size = legacy_items[legacy_index].data.size;
            } else {
                continue;
            }
        }
        ext = (payload_size >= 4 && memcmp(payload, "OggS", 4) == 0) ? ".ogg" : ".bin";
        base_name = sanitize_output_basename_dup(name, "sound");
        relpath = build_unique_named_output_relpath_dup("sounds", base_name, ext, items, count);
        dst_path = build_rel_wpath(pack_dir, relpath);
        write_all_file(dst_path, payload, payload_size);
        append_player_texture_output(&items, &count, &cap, name, relpath);
        free(dst_path);
        free(relpath);
        free(base_name);
    }
    free(entries);
    free_named_blobs(legacy_items, legacy_count);
    *out_items = items;
    *out_count = count;
}

static void recover_function_outputs(const uint8_t *stage2, size_t size, const char *metadata_text, const wchar_t *pack_dir, PlayerTextureOutput **out_items, size_t *out_count) {
    SourceShaEntry *entries = NULL;
    size_t entry_count = 0, i;
    PlayerTextureOutput *items = NULL;
    size_t count = 0, cap = 0;
    if (!parse_source_sha256_entries(metadata_text, &entries, &entry_count)) {
        *out_items = NULL;
        *out_count = 0;
        return;
    }
    for (i = 0; i < entry_count; ++i) {
        const uint8_t *payload = NULL;
        size_t payload_size = 0;
        char *base_name, *relpath;
        const char *name;
        wchar_t *dst_path;
        bool duplicate_hash = false;
        size_t j;
        if (!(entries[i].group_kind == SHA_GROUP_GLOBAL && strcmp(entries[i].tag, "function") == 0)) continue;
        for (j = 0; j < i; ++j) {
            if (entries[j].group_kind == SHA_GROUP_GLOBAL && strcmp(entries[j].tag, "function") == 0 && strcmp(entries[j].hash_hex, entries[i].hash_hex) == 0) {
                duplicate_hash = true;
                break;
            }
        }
        if (duplicate_hash) continue;
        if (!extract_hashed_payload(stage2, size, entries[i].hash_hex, &payload, &payload_size)) continue;
        name = entries[i].logical_name[0] ? entries[i].logical_name : entries[i].hash_hex;
        base_name = sanitize_output_basename_dup(name, "function");
        relpath = build_unique_named_output_relpath_dup("functions", base_name, ".molang", items, count);
        dst_path = build_rel_wpath(pack_dir, relpath);
        write_all_file(dst_path, payload, payload_size);
        append_player_texture_output(&items, &count, &cap, name, relpath);
        free(dst_path);
        free(relpath);
        free(base_name);
    }
    free(entries);
    *out_items = items;
    *out_count = count;
}

static void recover_player_texture_outputs(const uint8_t *stage2, size_t size, const char *metadata_text, const wchar_t *pack_dir, PlayerTextureOutput **out_items, size_t *out_count) {
    SourceShaEntry *entries = NULL;
    size_t entry_count = 0, i;
    NamedBlob *legacy_items = NULL;
    size_t legacy_count = 0;
    PlayerTextureOutput *items = NULL;
    size_t count = 0, cap = 0;
    if (!parse_source_sha256_entries(metadata_text, &entries, &entry_count)) {
        *out_items = NULL;
        *out_count = 0;
        return;
    }
    parse_legacy_texture_payloads(stage2, size, entries, entry_count, &legacy_items, &legacy_count);
    for (i = 0; i < entry_count; ++i) {
        const uint8_t *payload = NULL;
        size_t payload_size = 0;
        Buffer decoded;
        const char *ext = NULL;
        char *relpath;
        const char *name;
        wchar_t *dst_path;
        ptrdiff_t legacy_index;
        memset(&decoded, 0, sizeof(decoded));
        if (!(entries[i].group_kind == SHA_GROUP_PLAYER || entries[i].group_kind == SHA_GROUP_GLOBAL)) continue;
        if (strcmp(entries[i].tag, "texture") != 0) continue;
        name = entries[i].logical_name[0] ? entries[i].logical_name : "skin";
        if (extract_hashed_payload(stage2, size, entries[i].hash_hex, &payload, &payload_size)) {
            if (!decode_texture_payload(payload, payload_size, &decoded, &ext)) buffer_free(&decoded);
        }
        legacy_index = find_named_blob(legacy_items, legacy_count, name);
        if (decoded.size == 0 && legacy_index >= 0) {
            buffer_append(&decoded, legacy_items[legacy_index].data.data, legacy_items[legacy_index].data.size);
            ext = ".png";
        }
        if (decoded.size == 0) continue;
        relpath = texture_relpath_from_name_dup(name, "skin");
        if (ext && strcmp(ext, ".png") != 0) {
            size_t rel_len = strlen(relpath), ext_len = strlen(ext);
            if (rel_len >= 4 && strcmp(relpath + rel_len - 4, ".png") == 0) {
                relpath = (char *)xrealloc(relpath, rel_len + ext_len + 1);
                memcpy(relpath + rel_len - 4, ext, ext_len + 1);
            }
        }
        dst_path = build_rel_wpath(pack_dir, relpath);
        write_all_file(dst_path, decoded.data, decoded.size);
        append_player_texture_output(&items, &count, &cap, name, relpath);
        free(dst_path);
        free(relpath);
        buffer_free(&decoded);
    }
    free(entries);
    free_named_blobs(legacy_items, legacy_count);
    *out_items = items;
    *out_count = count;
}

static char *derive_default_texture_name_dup(const PlayerTextureOutput *items, size_t count, bool have_skin) {
    size_t i;
    for (i = 0; i < count; ++i) {
        const char *name = items[i].name;
        const char *slash;
        char *out;
        size_t len;
        if (!name || !name[0]) continue;
        slash = strchr(name, '/');
        len = slash ? (size_t)(slash - name) : strlen(name);
        if (len == 0) continue;
        out = (char *)xmalloc(len + 1);
        memcpy(out, name, len);
        out[len] = 0;
        return out;
    }
    (void)have_skin;
    return NULL;
}

static void free_animation_recovery(AnimationRecoveryResult *result) {
    size_t i;
    if (!result) return;
    for (i = 0; i < result->section_count; ++i) free(result->sections[i].label);
    free(result->sections);
    memset(result, 0, sizeof(*result));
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
                    if (strcmp(key, "name") == 0) { if (!info->name) info->name = value; else free(value); }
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

static void json_write_nullable_cstring(FILE *fp, const char *value) {
    if (value) json_write_string(fp, value);
    else fprintf(fp, "null");
}

static void json_write_python_relativized_string(FILE *fp, const char *value) {
    if (value && value[0] == '/') {
        char cwd[4096];
        char tmp[8192];
        size_t i, cwd_segments = 0, out_len = 0;
        if (getcwd(cwd, sizeof(cwd))) {
            for (i = 1; cwd[i]; ++i) if (cwd[i] == '/' && cwd[i - 1] != '/') cwd_segments++;
            if (cwd[0] == '/' && cwd[1]) cwd_segments++;
            tmp[0] = 0;
            for (i = 0; i < cwd_segments; ++i) {
                if (out_len + 3 >= sizeof(tmp)) break;
                memcpy(tmp + out_len, "../", 3);
                out_len += 3;
            }
            if (out_len + strlen(value + 1) >= sizeof(tmp)) {
                json_write_string(fp, value);
                return;
            }
            memcpy(tmp + out_len, value + 1, strlen(value + 1) + 1);
            json_write_string(fp, tmp);
            return;
        }
    }
    json_write_string(fp, value ? value : "");
}

static void write_restore_manifest_model_entry(
    FILE *fp,
    const char *role,
    const Node *nodes,
    size_t node_count,
    size_t hash_offset,
    size_t payload_start,
    size_t node_scan_start,
    size_t section_end,
    size_t leading_cube_count,
    const char *mode,
    const GeometryDescription *geo_desc,
    const char *obj_relpath,
    const char *json_relpath,
    const ObjStats *stats
) {
    const Node *first_node = node_count ? &nodes[0] : NULL;
    const char *leading_cube_owner_name = (leading_cube_count > 0 && first_node && first_node->name) ? first_node->name : NULL;
    const char *leading_cube_semantics = leading_cube_count > 0 ? "prefixed_first_node_cubes" : "none";
    const char *node_cube_layout = "cubes_precede_node_header";

    fprintf(fp, "    \"%s\": {\n      \"hash_offset\": %zu,\n      \"payload_start\": %zu,\n      \"node_scan_start\": %zu,\n      \"section_end\": ", role, hash_offset, payload_start, node_scan_start);
    if (section_end) fprintf(fp, "%zu", section_end); else fprintf(fp, "null");
    fprintf(fp, ",\n      \"mode\": ");
    json_write_string(fp, mode ? mode : "");
    fprintf(fp, ",\n      \"first_node_name\": ");
    json_write_nullable_cstring(fp, first_node ? first_node->name : NULL);
    fprintf(fp, ",\n      \"first_node_alias\": ");
    if (first_node) json_write_string(fp, first_node->alias ? first_node->alias : ""); else fprintf(fp, "null");
    fprintf(fp, ",\n      \"leading_cube_count\": %zu,\n      \"leading_cube_owner_name\": ", leading_cube_count);
    json_write_nullable_cstring(fp, leading_cube_owner_name);
    fprintf(fp, ",\n      \"leading_cube_semantics\": ");
    json_write_string(fp, leading_cube_semantics);
    fprintf(fp, ",\n      \"node_cube_layout\": ");
    json_write_string(fp, node_cube_layout);
    if (geo_desc && geo_desc->present) {
        fprintf(fp, ",\n      \"geometry_description\": {\n        \"identifier\": ");
        json_write_string(fp, geo_desc->identifier[0] ? geo_desc->identifier : "");
        fprintf(fp, ",\n        \"texture_width\": %d,\n        \"texture_height\": %d,\n        \"visible_bounds_width\": %.6f,\n        \"visible_bounds_height\": %.6f,\n        \"visible_bounds_offset\": [%.6f, %.6f, %.6f]",
                geo_desc->texture_width, geo_desc->texture_height,
                geo_desc->visible_bounds_width, geo_desc->visible_bounds_height,
                geo_desc->visible_bounds_offset[0], geo_desc->visible_bounds_offset[1], geo_desc->visible_bounds_offset[2]);
        if (geo_desc->has_ysm_height_scale) fprintf(fp, ",\n        \"ysm_height_scale\": %.6f", geo_desc->ysm_height_scale);
        if (geo_desc->has_ysm_width_scale) fprintf(fp, ",\n        \"ysm_width_scale\": %.6f", geo_desc->ysm_width_scale);
        fprintf(fp, "\n      }");
    }
    fprintf(fp, ",\n      \"node_count\": %zu,\n      \"obj\": ", node_count);
    json_write_string(fp, obj_relpath);
    fprintf(fp, ",\n      \"json\": ");
    json_write_string(fp, json_relpath);
    fprintf(fp, ",\n      \"stats\": {\n        \"nodes_with_geometry\": %zu,\n        \"quads\": %zu,\n        \"vertices_written\": %zu,\n        \"texcoords_written\": %zu,\n        \"normals_written\": %zu,\n        \"face_vertices_written\": %zu\n      }\n    }", stats->nodes_with_geometry, stats->quads, stats->vertices_written, stats->texcoords_written, stats->normals_written, stats->face_vertices_written);
}

static void write_restore_manifest(const wchar_t *path, size_t stage2_size, const ResourceRecord *resources, size_t resource_count, const ModelResolution *models, const GeometryDescription *main_geo_desc, const GeometryDescription *arm_geo_desc, const ObjStats *main_stats, const ObjStats *arm_stats, const ExtraModelInfo *extra_models, size_t extra_model_count) {
    FILE *fp = _wfopen(path, L"wb"); size_t i;
    if (!fp) die("failed to open restore manifest");
    fprintf(fp, "{\n  \"stage2_size\": %zu,\n  \"resource_count\": %zu,\n  \"resources\": [\n", stage2_size, resource_count);
    for (i = 0; i < resource_count; ++i) {
        fprintf(fp, "    {\n      \"name\": "); json_write_python_relativized_string(fp, resources[i].name); fprintf(fp, ",\n      \"sha256\": "); json_write_string(fp, resources[i].sha256 ? resources[i].sha256 : ""); fprintf(fp, ",\n      \"offset\": %zu,\n      \"size\": %zu,\n      \"path\": ", resources[i].offset, resources[i].size); json_write_string(fp, resources[i].rel_path); fprintf(fp, ",\n      \"resource_mode\": "); json_write_string(fp, resources[i].mode ? resources[i].mode : ""); fprintf(fp, "\n    }%s\n", i + 1 < resource_count ? "," : "");
    }
    fprintf(fp, "  ],\n  \"model_ranges\": {\n");
    write_restore_manifest_model_entry(fp, "main", models->main_nodes, models->main_count, models->main_hash_offset, models->main_payload_start, models->main_node_scan_start, models->main_section_end, models->main_leading_cube_count, models->main_mode, main_geo_desc, "restored/meshes/player_main.obj", "restored/main.json", main_stats);
    fprintf(fp, ",\n");
    write_restore_manifest_model_entry(fp, "arm", models->arm_nodes, models->arm_count, models->arm_hash_offset, models->arm_payload_start, models->arm_node_scan_start, models->arm_section_end, models->arm_leading_cube_count, models->arm_mode, arm_geo_desc, "restored/meshes/player_arm.obj", "restored/arm.json", arm_stats);
    fprintf(fp, "\n  },\n  \"extra_models\": [\n");
    for (i = 0; i < extra_model_count; ++i) {
        char *obj_utf8 = wide_to_utf8(extra_models[i].obj_path);
        char *json_utf8 = wide_to_utf8(extra_models[i].json_path);
        fprintf(fp, "    {\n      \"name\": ");
        json_write_string(fp, extra_models[i].name ? extra_models[i].name : "");
        fprintf(fp, ",\n      \"identifier\": ");
        json_write_string(fp, extra_models[i].identifier ? extra_models[i].identifier : "");
        fprintf(fp, ",\n      \"node_count\": %zu,\n      \"node_scan_start\": %zu,\n      \"hash_offset\": ", extra_models[i].node_count, extra_models[i].node_scan_start);
        if (extra_models[i].hash_offset) fprintf(fp, "%zu", extra_models[i].hash_offset); else fprintf(fp, "null");
        fprintf(fp, ",\n      \"hash_hex\": ");
        if (extra_models[i].hash_hex[0]) json_write_string(fp, extra_models[i].hash_hex); else fprintf(fp, "null");
        fprintf(fp, ",\n      \"obj\": ");
        json_write_string(fp, obj_utf8);
        fprintf(fp, ",\n      \"json\": ");
        json_write_string(fp, json_utf8);
        fprintf(fp, ",\n      \"stats\": {\n        \"nodes_with_geometry\": %zu,\n        \"quads\": %zu,\n        \"vertices_written\": %zu,\n        \"texcoords_written\": %zu,\n        \"normals_written\": %zu,\n        \"face_vertices_written\": %zu\n      }\n    }%s\n", extra_models[i].stats.nodes_with_geometry, extra_models[i].stats.quads, extra_models[i].stats.vertices_written, extra_models[i].stats.texcoords_written, extra_models[i].stats.normals_written, extra_models[i].stats.face_vertices_written, i + 1 < extra_model_count ? "," : "");
        free(obj_utf8);
        free(json_utf8);
    }
    fprintf(fp, "  ],\n  \"detected_model_candidates\": []\n}\n");
    fclose(fp);
}

static void write_non_player_files_value(FILE *fp, const NonPlayerOutput *items, size_t count) {
    size_t i;
    bool all_normalized = count > 0;
    for (i = 0; i < count; ++i) {
        char match_id[128];
        if (!infer_non_player_match_id(items[i].name, match_id)) {
            all_normalized = false;
            break;
        }
    }
    if (all_normalized) {
        fprintf(fp, "[\n");
        for (i = 0; i < count; ++i) {
            char match_id[128];
            infer_non_player_match_id(items[i].name, match_id);
            fprintf(fp, "      {\n        \"match\": [");
            json_write_string(fp, match_id);
            fprintf(fp, "]");
            if (items[i].model_rel) {
                fprintf(fp, ",\n        \"model\": ");
                json_write_string(fp, items[i].model_rel);
            }
            if (items[i].animation_rel) {
                fprintf(fp, ",\n        \"animation\": ");
                json_write_string(fp, items[i].animation_rel);
            }
            if (items[i].texture_rel) {
                fprintf(fp, ",\n        \"texture\": ");
                json_write_string(fp, items[i].texture_rel);
            }
            fprintf(fp, "\n      }%s\n", i + 1 < count ? "," : "");
        }
        fprintf(fp, "    ]");
        return;
    }
    fprintf(fp, "{\n");
    for (i = 0; i < count; ++i) {
        fprintf(fp, "      ");
        json_write_string(fp, items[i].name ? items[i].name : "");
        fprintf(fp, ": {\n");
        if (items[i].model_rel) {
            fprintf(fp, "        \"model\": ");
            json_write_string(fp, items[i].model_rel);
            if (items[i].animation_rel || items[i].texture_rel) fprintf(fp, ",");
            fprintf(fp, "\n");
        }
        if (items[i].animation_rel) {
            fprintf(fp, "        \"animation\": ");
            json_write_string(fp, items[i].animation_rel);
            if (items[i].texture_rel) fprintf(fp, ",");
            fprintf(fp, "\n");
        }
        if (items[i].texture_rel) {
            fprintf(fp, "        \"texture\": ");
            json_write_string(fp, items[i].texture_rel);
            fprintf(fp, "\n");
        }
        fprintf(fp, "      }%s\n", i + 1 < count ? "," : "");
    }
    fprintf(fp, "    }");
}

static void split_texture_entry_name(const char *name, char *base, size_t base_size, char *slot, size_t slot_size) {
    const char *slash = name ? strchr(name, '/') : NULL;
    if (base_size) base[0] = 0;
    if (slot_size) slot[0] = 0;
    if (!name || !name[0]) {
        copy_trunc(base, base_size, "skin");
        copy_trunc(slot, slot_size, "uv");
        return;
    }
    if (!slash) {
        copy_trunc(base, base_size, name);
        copy_trunc(slot, slot_size, "uv");
        return;
    }
    {
        size_t base_len = (size_t)(slash - name);
        if (base_len >= base_size) base_len = base_size ? base_size - 1 : 0;
        if (base_size) {
            memcpy(base, name, base_len);
            base[base_len] = 0;
        }
    }
    copy_trunc(slot, slot_size, slash[1] ? slash + 1 : "uv");
}

static void write_named_relpath_map(FILE *fp, const PlayerTextureOutput *items, size_t count) {
    size_t i;
    fprintf(fp, "{");
    if (count) fprintf(fp, "\n");
    for (i = 0; i < count; ++i) {
        fprintf(fp, "    ");
        json_write_string(fp, items[i].name ? items[i].name : "");
        fprintf(fp, ": ");
        json_write_string(fp, items[i].relpath ? items[i].relpath : "");
        fprintf(fp, "%s\n", i + 1 < count ? "," : "");
    }
    fprintf(fp, "  }");
}

static void write_controller_relpath_array(FILE *fp, const ControllerOutput *items, size_t count) {
    size_t i, emitted = 0, total = 0;
    for (i = 0; i < count; ++i) if (items[i].relpath && items[i].relpath[0]) total++;
    fprintf(fp, "[");
    if (total) fprintf(fp, "\n");
    for (i = 0; i < count; ++i) {
        if (!(items[i].relpath && items[i].relpath[0])) continue;
        fprintf(fp, "        ");
        json_write_string(fp, items[i].relpath);
        emitted++;
        fprintf(fp, "%s\n", emitted < total ? "," : "");
    }
    if (total) fprintf(fp, "      ");
    fprintf(fp, "]");
}

static void write_controller_record_name_array(FILE *fp, const ControllerOutput *items, size_t count) {
    size_t i, emitted = 0, total = 0;
    for (i = 0; i < count; ++i) if (items[i].record_name && items[i].record_name[0] && items[i].relpath && items[i].relpath[0]) total++;
    fprintf(fp, "[");
    if (total) fprintf(fp, "\n");
    for (i = 0; i < count; ++i) {
        if (!(items[i].record_name && items[i].record_name[0] && items[i].relpath && items[i].relpath[0])) continue;
        fprintf(fp, "    ");
        json_write_string(fp, items[i].record_name);
        emitted++;
        fprintf(fp, "%s\n", emitted < total ? "," : "");
    }
    if (total) fprintf(fp, "  ");
    fprintf(fp, "]");
}

static void write_controller_diagnostics_json(FILE *fp, const ControllerOutput *items, size_t count) {
    size_t i;
    fprintf(fp, "[");
    if (count) fprintf(fp, "\n");
    for (i = 0; i < count; ++i) {
        fprintf(fp, "    {\n      \"name\": ");
        json_write_string(fp, items[i].name ? items[i].name : "");
        if (items[i].hash_hex[0]) {
            fprintf(fp, ",\n      \"hash_hex\": ");
            json_write_string(fp, items[i].hash_hex);
        }
        fprintf(fp, ",\n      \"status\": ");
        json_write_string(fp, items[i].status ? items[i].status : "");
        if (items[i].record_name && items[i].record_name[0]) {
            fprintf(fp, ",\n      \"record_name\": ");
            json_write_string(fp, items[i].record_name);
        }
        if (items[i].relpath && items[i].relpath[0]) {
            fprintf(fp, ",\n      \"path\": ");
            json_write_string(fp, items[i].relpath);
        }
        if (items[i].controller_count) fprintf(fp, ",\n      \"controller_count\": %zu", items[i].controller_count);
        fprintf(fp, "\n    }%s\n", i + 1 < count ? "," : "");
    }
    fprintf(fp, "  ]");
}

static void write_player_texture_entries_json(FILE *fp, const PlayerTextureOutput *items, size_t count, bool have_skin) {
    size_t i, j, base_count = 0, base_cap = 0;
    char **bases = NULL;
    for (i = 0; i < count; ++i) {
        char base[128], slot[64];
        bool seen = false;
        split_texture_entry_name(items[i].name, base, sizeof(base), slot, sizeof(slot));
        for (j = 0; j < base_count; ++j) {
            if (strcmp(bases[j], base) == 0) {
                seen = true;
                break;
            }
        }
        if (!seen) {
            if (base_count == base_cap) {
                base_cap = base_cap ? base_cap * 2 : 4;
                bases = (char **)xrealloc(bases, base_cap * sizeof(char *));
            }
            bases[base_count++] = dup_str(base);
        }
    }
    fprintf(fp, "[");
    if (base_count == 0 && have_skin) {
        fprintf(fp, "{\"uv\": \"textures/skin.png\"}]");
        free(bases);
        return;
    }
    if (base_count) fprintf(fp, "\n");
    for (i = 0; i < base_count; ++i) {
        const char *base = bases[i];
        const char *single_rel = NULL;
        char single_slot[64];
        bool has_uv = false;
        size_t match_count = 0, emitted = 0;
        single_slot[0] = 0;
        for (j = 0; j < count; ++j) {
            char item_base[128], item_slot[64];
            split_texture_entry_name(items[j].name, item_base, sizeof(item_base), item_slot, sizeof(item_slot));
            if (strcmp(item_base, base) != 0) continue;
            match_count++;
            single_rel = items[j].relpath;
            copy_trunc(single_slot, sizeof(single_slot), item_slot);
            if (strcmp(item_slot, "uv") == 0) has_uv = true;
        }
        fprintf(fp, "        ");
        if (!has_uv && match_count == 1 && single_rel) {
            json_write_string(fp, single_rel);
        } else {
            bool wrote_any = false;
            fprintf(fp, "{");
            {
                static const char *ordered_slots[] = {"uv", "specular", "normal"};
                size_t k;
                for (k = 0; k < sizeof(ordered_slots) / sizeof(ordered_slots[0]); ++k) {
                    for (j = 0; j < count; ++j) {
                        char item_base[128], item_slot[64];
                        split_texture_entry_name(items[j].name, item_base, sizeof(item_base), item_slot, sizeof(item_slot));
                        if (strcmp(item_base, base) == 0 && strcmp(item_slot, ordered_slots[k]) == 0) {
                            if (wrote_any) fprintf(fp, ", ");
                            json_write_string(fp, ordered_slots[k]);
                            fprintf(fp, ": ");
                            json_write_string(fp, items[j].relpath ? items[j].relpath : "");
                            wrote_any = true;
                            emitted++;
                            break;
                        }
                    }
                }
                for (j = 0; j < count; ++j) {
                    char item_base[128], item_slot[64];
                    split_texture_entry_name(items[j].name, item_base, sizeof(item_base), item_slot, sizeof(item_slot));
                    if (strcmp(item_base, base) != 0) continue;
                    if (strcmp(item_slot, "uv") == 0 || strcmp(item_slot, "specular") == 0 || strcmp(item_slot, "normal") == 0) continue;
                    if (wrote_any) fprintf(fp, ", ");
                    json_write_string(fp, item_slot);
                    fprintf(fp, ": ");
                    json_write_string(fp, items[j].relpath ? items[j].relpath : "");
                    wrote_any = true;
                    emitted++;
                }
            }
            if (!emitted) {
                json_write_string(fp, "uv");
                fprintf(fp, ": ");
                json_write_string(fp, "textures/skin.png");
            }
            fprintf(fp, "}");
        }
        fprintf(fp, "%s\n", i + 1 < base_count ? "," : "");
        free(bases[i]);
    }
    free(bases);
    fprintf(fp, "      ]");
}

static void write_pack_ysm_json(const wchar_t *path, const MetadataInfo *meta, bool have_skin, bool have_main_mesh, bool have_arm_mesh, const GeometryDescription *main_geo_desc, const AnimationRecoveryResult *animations, const ControllerOutput *controllers, size_t controller_count, const PlayerTextureOutput *player_textures, size_t player_texture_count, const char *default_texture_name, bool have_gui_fg, bool have_gui_bg, const NonPlayerOutput *projectiles, size_t projectile_count, const NonPlayerOutput *vehicles, size_t vehicle_count, bool have_sounds) {
    size_t i, emitted = 0, total_emitted = 0;
    bool have_animations = false;
    bool have_non_player = projectile_count > 0 || vehicle_count > 0;
    bool have_controller = false;
    FILE *fp = _wfopen(path, L"wb");
    if (animations) for (i = 0; i < animations->section_count; ++i) if (animations->sections[i].parsed_count > 0 && animations->sections[i].group_kind == SHA_GROUP_PLAYER) total_emitted++;
    for (i = 0; i < controller_count; ++i) if (controllers[i].relpath && controllers[i].relpath[0]) have_controller = true;
    have_animations = total_emitted > 0;
    if (!fp) die("failed to open recovered ysm json");
    fprintf(fp, "{\n  \"spec\": 2,\n  \"metadata\": {\n    \"name\": "); json_write_string(fp, meta->name ? meta->name : ""); fprintf(fp, ",\n    \"license\": "); json_write_string(fp, meta->license_name ? meta->license_name : ""); fprintf(fp, ",\n    \"free\": %s\n  },\n  \"properties\": {\n    \"extra_animation\": {\n      \"extra0\": \"\",\n      \"extra1\": \"\",\n      \"extra2\": \"\",\n      \"extra3\": \"\",\n      \"extra4\": \"\",\n      \"extra5\": \"\",\n      \"extra6\": \"\",\n      \"extra7\": \"\"\n    },\n    \"default_texture\": ", meta->has_free_flag ? (meta->free_flag ? "true" : "false") : "true");
    if (default_texture_name) json_write_string(fp, default_texture_name); else fprintf(fp, "null");
    fprintf(fp, ",\n    \"free\": %s,\n    \"preview_animation\": \"gui\"", meta->has_free_flag ? (meta->free_flag ? "true" : "false") : "true");
    if (have_gui_fg) fprintf(fp, ",\n    \"gui_foreground\": \"textures/gui/foreground.png\"");
    if (have_gui_bg) fprintf(fp, ",\n    \"gui_background\": \"textures/gui/background.png\"");
    if (main_geo_desc && main_geo_desc->present) {
        if (main_geo_desc->has_ysm_height_scale) fprintf(fp, ",\n    \"height_scale\": %.6f", main_geo_desc->ysm_height_scale);
        if (main_geo_desc->has_ysm_width_scale) fprintf(fp, ",\n    \"width_scale\": %.6f", main_geo_desc->ysm_width_scale);
    }
    fprintf(fp, "\n  },\n  \"files\": {\n    \"player\": {\n      \"model\": {\n        \"main\": \"main.json\",\n        \"arm\": \"arm.json\"\n      }");
    if (player_texture_count > 0) {
        fprintf(fp, ",\n      \"texture\": ");
        write_player_texture_entries_json(fp, player_textures, player_texture_count, have_skin);
    }
    if (have_animations) {
        fprintf(fp, ",\n      \"animation\": {\n");
        for (i = 0; i < animations->section_count; ++i) {
            char *filename = animation_output_filename_dup(animations->sections[i].label);
            if (animations->sections[i].parsed_count == 0 || animations->sections[i].group_kind != SHA_GROUP_PLAYER) {
                free(filename);
                continue;
            }
            fprintf(fp, "        ");
            json_write_string(fp, animations->sections[i].label ? animations->sections[i].label : "");
            emitted++;
            fprintf(fp, ": \"animations/%s\"%s\n", filename, emitted < total_emitted ? "," : "");
            free(filename);
        }
        fprintf(fp, "      }");
    }
    if (have_controller) {
        fprintf(fp, ",\n      \"animation_controllers\": ");
        write_controller_relpath_array(fp, controllers, controller_count);
    }
    fprintf(fp, "\n    }");
    if (have_sounds) fprintf(fp, ",\n    \"sound_path\": \"sounds\"");
    if (projectile_count > 0) {
        fprintf(fp, ",\n    \"projectiles\": ");
        write_non_player_files_value(fp, projectiles, projectile_count);
    }
    if (vehicle_count > 0) {
        fprintf(fp, ",\n    \"vehicles\": ");
        write_non_player_files_value(fp, vehicles, vehicle_count);
    }
    fprintf(fp, "\n  },\n  \"_analysis\": {\n    \"note\": \"Recovered analysis bundle. main.json/arm.json are synthesized geometry JSONs, not exact originals. OBJ exports remain the most faithful geometry dump.\",\n    \"obj_model\": {\n      \"main\": \"meshes/player_main.obj\",\n      \"arm\": \"meshes/player_arm.obj\"\n    }");
    if (have_main_mesh || have_arm_mesh) {
        fprintf(fp, ",\n    \"bbmodel\": {"); if (have_main_mesh) { fprintf(fp, "\n      \"main\": \"main_mesh.bbmodel\""); if (have_arm_mesh) fprintf(fp, ","); } if (have_arm_mesh) fprintf(fp, "\n      \"arm\": \"arm_mesh.bbmodel\""); fprintf(fp, "\n    }");
    }
    if (have_non_player) {
        fprintf(fp, ",\n    \"non_player_schema\": ");
        json_write_string(fp, "Recovered `projectile-model` / `vehicle-model` groups normalize to ordered `match` lists when a canonical entity id can be inferred. Original source packages may instead use dict or top-level shorthand forms.");
    }
    fprintf(fp, "\n  }\n}\n"); fclose(fp);
}

static void write_pack_manifest_non_player_map(FILE *fp, const NonPlayerOutput *items, size_t count) {
    size_t i;
    fprintf(fp, "{\n");
    for (i = 0; i < count; ++i) {
        fprintf(fp, "    ");
        json_write_string(fp, items[i].name ? items[i].name : "");
        fprintf(fp, ": {\n");
        if (items[i].model_rel) {
            fprintf(fp, "      \"model\": ");
            json_write_string(fp, items[i].model_rel);
            if (items[i].animation_rel || items[i].texture_rel) fprintf(fp, ",");
            fprintf(fp, "\n");
        }
        if (items[i].animation_rel) {
            fprintf(fp, "      \"animation\": ");
            json_write_string(fp, items[i].animation_rel);
            if (items[i].texture_rel) fprintf(fp, ",");
            fprintf(fp, "\n");
        }
        if (items[i].texture_rel) {
            fprintf(fp, "      \"texture\": ");
            json_write_string(fp, items[i].texture_rel);
            fprintf(fp, "\n");
        }
        fprintf(fp, "    }%s\n", i + 1 < count ? "," : "");
    }
    fprintf(fp, "  }");
}

static void write_pack_manifest(const wchar_t *path, const char **warnings, size_t warning_count, bool have_main_mesh, bool have_arm_mesh, bool have_animations, const ControllerOutput *controllers, size_t controller_count, bool have_gui_fg, bool have_gui_bg, LangRecord *langs, size_t lang_count, const PlayerTextureOutput *sounds, size_t sound_count, const PlayerTextureOutput *functions, size_t function_count, const NonPlayerOutput *projectiles, size_t projectile_count, const NonPlayerOutput *vehicles, size_t vehicle_count, char **extra_models, size_t extra_model_file_count) {
    FILE *fp = _wfopen(path, L"wb"); size_t i;
    const char *first_record_name = NULL;
    const char *first_relpath = NULL;
    if (!fp) die("failed to open pack manifest");
    for (i = 0; i < controller_count; ++i) {
        if (controllers[i].relpath && controllers[i].relpath[0]) {
            if (!first_relpath) first_relpath = controllers[i].relpath;
            if (!first_record_name && controllers[i].record_name && controllers[i].record_name[0]) first_record_name = controllers[i].record_name;
        }
    }
    fprintf(fp, "{\n  \"languages\": {\n    \"en_us\": \"pack_recovered/lang/en_us.json\",\n    \"zh_cn\": \"pack_recovered/lang/zh_cn.json\"\n  },\n  \"available_languages\": [");
    for (i = 0; i < lang_count; ++i) {
        if (i) fprintf(fp, ", ");
        json_write_string(fp, langs[i].name);
    }
    fprintf(fp, "],\n  \"controller_record_name\": ");
    if (first_record_name) json_write_string(fp, first_record_name); else fprintf(fp, "null");
    fprintf(fp, ",\n  \"controller_record_names\": ");
    write_controller_record_name_array(fp, controllers, controller_count);
    fprintf(fp, ",\n  \"controllers\": ");
    write_controller_relpath_array(fp, controllers, controller_count);
    fprintf(fp, ",\n  \"controller_diagnostics\": ");
    write_controller_diagnostics_json(fp, controllers, controller_count);
    fprintf(fp, ",\n  \"controller\": ");
    if (first_relpath) {
        char relbuf[512];
        snprintf(relbuf, sizeof(relbuf), "pack_recovered/%s", first_relpath);
        json_write_string(fp, relbuf);
    } else fprintf(fp, "null");
    fprintf(fp, ",\n  \"gui_textures\": {\n    \"foreground\": ");
    if (have_gui_fg) json_write_string(fp, "pack_recovered/textures/gui/foreground.png"); else fprintf(fp, "null");
    fprintf(fp, ",\n    \"background\": ");
    if (have_gui_bg) json_write_string(fp, "pack_recovered/textures/gui/background.png"); else fprintf(fp, "null");
    fprintf(fp, "\n  },\n  \"animations\": ");
    if (have_animations) json_write_string(fp, "pack_recovered/animations/manifest.json"); else fprintf(fp, "null");
    fprintf(fp, ",\n  \"sounds\": ");
    write_named_relpath_map(fp, sounds, sound_count);
    fprintf(fp, ",\n  \"functions\": ");
    write_named_relpath_map(fp, functions, function_count);
    fprintf(fp, ",\n  \"metadata\": \"pack_recovered/metadata.recovered.json\",\n  \"recovered_ysm_json\": \"pack_recovered/ysm.recovered.json\",\n  \"recovered_models\": {\n    \"main_json\": \"pack_recovered/main.json\",\n    \"arm_json\": \"pack_recovered/arm.json\",\n    \"main_obj\": \"pack_recovered/meshes/player_main.obj\",\n    \"arm_obj\": \"pack_recovered/meshes/player_arm.obj\"\n  },\n  \"projectiles\": ");
    if (projectile_count > 0) write_pack_manifest_non_player_map(fp, projectiles, projectile_count); else fprintf(fp, "{}");
    fprintf(fp, ",\n  \"vehicles\": ");
    if (vehicle_count > 0) write_pack_manifest_non_player_map(fp, vehicles, vehicle_count); else fprintf(fp, "{}");
    fprintf(fp, ",\n  \"extra_models\": [");
    for (i = 0; i < extra_model_file_count; ++i) {
        if (i) fprintf(fp, ", ");
        json_write_string(fp, extra_models[i]);
    }
    fprintf(fp, "],\n  \"bbmodel\": {\n    \"main\": "); if (have_main_mesh) json_write_string(fp, "pack_recovered/main_mesh.bbmodel"); else fprintf(fp, "null"); fprintf(fp, ",\n    \"arm\": "); if (have_arm_mesh) json_write_string(fp, "pack_recovered/arm_mesh.bbmodel"); else fprintf(fp, "null"); fprintf(fp, "\n  },\n  \"readme\": \"pack_recovered/BLOCKBENCH_IMPORT.txt\",\n  \"warnings\": [\n");
    for (i = 0; i < warning_count; ++i) { fprintf(fp, "    "); json_write_string(fp, warnings[i]); fprintf(fp, "%s\n", i + 1 < warning_count ? "," : ""); }
    fprintf(fp, "  ]\n}\n"); fclose(fp);
}

static void write_text_file_utf8(const wchar_t *path, const char *text) { write_all_file(path, text, strlen(text)); }

