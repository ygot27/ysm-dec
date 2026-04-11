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
    if (name_len < 1 || name_len > 64 || pos + 1 + name_len > size) return false;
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

static void free_cubes_array(Cube *cubes, size_t count);

static bool quick_node_header_prefilter(const uint8_t *data, size_t pos, size_t end) {
    size_t name_len, flag_off;
    unsigned char first_ch;
    if (pos >= end) return false;
    name_len = data[pos];
    if (name_len < 1 || name_len > 64) return false;
    if (pos + 1 + name_len + 30 >= end) return false;
    first_ch = data[pos + 1];
    if (!((first_ch >= 'a' && first_ch <= 'z') ||
          (first_ch >= 'A' && first_ch <= 'Z') ||
          first_ch == '_' ||
          (first_ch >= '0' && first_ch <= '9'))) return false;
    flag_off = pos + 1 + name_len;
    return data[flag_off] <= 1;
}

static bool scan_nodes_with_leading(const uint8_t *data, size_t start, size_t end, size_t leading_start, bool has_leading_start, Node **out_nodes, size_t *out_count) {
    Node *headers = NULL, *nodes = NULL; size_t header_count = 0, header_cap = 0, node_count = 0, node_cap = 0, pos; ptrdiff_t last_header_end = -1;
    for (pos = start; pos < end;) {
        Node node;
        if (!quick_node_header_prefilter(data, pos, end)) {
            pos++;
            continue;
        }
        if (!parse_node_at(data, end, pos, &node)) {
            pos++;
            continue;
        }
        if ((ptrdiff_t)node.offset < last_header_end) { free_node(&node); pos++; continue; }
        last_header_end = (ptrdiff_t)node.end;
        if (header_count == header_cap) { header_cap = header_cap ? header_cap * 2 : 32; headers = (Node *)xrealloc(headers, header_cap * sizeof(Node)); }
        headers[header_count++] = node;
        pos = node.end;
    }
    for (pos = 0; pos < header_count; ++pos) {
        Node node; memset(&node, 0, sizeof(node));
        node.offset = headers[pos].offset; node.end = headers[pos].end; node.name = dup_str(headers[pos].name); node.alias = dup_str(headers[pos].alias); node.flag = headers[pos].flag; memcpy(node.transform, headers[pos].transform, sizeof(node.transform));
        if (pos == 0 && has_leading_start && leading_start < headers[pos].offset) {
            /* Tolerate cube parse failure — keep node with zero cubes */
            parse_cubes_between(data, leading_start, headers[pos].offset, &node.cubes, &node.cube_count);
        } else if (pos > 0) {
            parse_cubes_between(data, headers[pos - 1].end, headers[pos].offset, &node.cubes, &node.cube_count);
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
    size_t payload_start;
    size_t node_scan_start;
    size_t leading_cube_count;
    char first_node_name[64];
    char first_node_alias[128];
} ModelCandidate;

typedef struct {
    Node *nodes;
    size_t count;
} NodeChain;

static void free_nodes(Node *nodes, size_t count);
static void synthesize_arm_from_main(const Node *main_nodes, size_t main_count, Node **out_arm, size_t *out_count);
static void score_main_chain_fallback(const Node *nodes, size_t count, int *score_out, int *cube_count_out, int *node_count_out);
static void score_arm_chain_fallback(const Node *nodes, size_t count, int *score_out, int *cube_count_out, int *node_count_out);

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
    for (pos = start; pos < end;) {
        Node node;
        if (!quick_node_header_prefilter(data, pos, end)) {
            pos++;
            continue;
        }
        if (!parse_node_at(data, end, pos, &node)) {
            pos++;
            continue;
        }
        if ((ptrdiff_t)node.offset < last_header_end) {
            free_node(&node);
            pos++;
            continue;
        }
        last_header_end = (ptrdiff_t)node.end;
        if (count == cap) {
            cap = cap ? cap * 2 : 64;
            headers = (Node *)xrealloc(headers, cap * sizeof(Node));
        }
        headers[count++] = node;
        pos = node.end;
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

static bool parse_leading_cube_prefix(const uint8_t *stage2, size_t payload_start, size_t section_end, bool padded_cube_trailer, size_t *out_cube_count, size_t *out_node_pos) {
    size_t pos = payload_start, cube_idx;
    uint8_t cube_count;
    /* Source-backed arm models show this "leading" span is really the first
       node's cube block, serialized before that node header. */
    if (pos >= section_end) return false;
    cube_count = stage2[pos++];
    if (cube_count < 1 || cube_count > 96) return false;
    for (cube_idx = 0; cube_idx < cube_count; ++cube_idx) {
        uint8_t face_count;
        size_t need;
        while (pos < section_end && stage2[pos] == 0) pos++;
        if (pos >= section_end) return false;
        face_count = stage2[pos++];
        if (face_count < 1 || face_count > 12) return false;
        need = (size_t)face_count * 92;
        if (pos + need > section_end) return false;
        pos += need;
        if (padded_cube_trailer) {
            if (pos + 3 > section_end) return false;
            pos += 3;
        }
    }
    *out_cube_count = cube_count;
    *out_node_pos = pos;
    return true;
}

static bool find_first_model_node(const uint8_t *stage2, size_t size, size_t payload_start, size_t section_end, size_t max_probe, size_t *out_node_pos, Node *out_node, size_t *out_leading_cube_count) {
    size_t probe_end, probe;
    if (section_end > size) section_end = size;
    if (parse_node_at(stage2, section_end, payload_start, out_node)) {
        *out_node_pos = payload_start;
        *out_leading_cube_count = 0;
        return true;
    }
    for (probe = 0; probe < 2; ++probe) {
        size_t leading_cube_count = 0, node_pos = 0;
        if (!parse_leading_cube_prefix(stage2, payload_start, section_end, probe != 0, &leading_cube_count, &node_pos)) continue;
        if (parse_node_at(stage2, section_end, node_pos, out_node)) {
            *out_node_pos = node_pos;
            *out_leading_cube_count = leading_cube_count;
            return true;
        }
    }
    probe_end = payload_start + max_probe < section_end ? payload_start + max_probe : section_end;
    for (probe = payload_start; probe < probe_end; ++probe) {
        Cube *leading_cubes = NULL;
        size_t leading_cube_count = 0;
        if (!parse_node_at(stage2, section_end, probe, out_node)) continue;
        if (!parse_cubes_between(stage2, payload_start, probe, &leading_cubes, &leading_cube_count)) {
            free_node(out_node);
            continue;
        }
        free_cubes_array(leading_cubes, leading_cube_count);
        *out_node_pos = probe;
        *out_leading_cube_count = leading_cube_count;
        return true;
    }
    return false;
}

static void detect_model_ranges(const uint8_t *stage2, size_t size, ModelCandidate **out_items, size_t *out_count) {
    ModelCandidate *items = NULL; size_t count = 0, cap = 0, pos;
    for (pos = 0; pos + 64 < size; ++pos) {
        size_t cursor, payload_start, node_pos, leading_cube_count = 0; uint32_t payload_size; Node probe;
        if (!is_hex64_at(stage2, size, pos)) continue;
        cursor = pos + 64;
        if (!read_varint(stage2, size, &cursor, &payload_size)) continue;
        { int zero_skip = 0; while (cursor < size && stage2[cursor] == 0 && zero_skip < 8) { cursor++; zero_skip++; } }
        payload_start = cursor;
        if (!find_first_model_node(stage2, size, payload_start, size, 65536, &node_pos, &probe, &leading_cube_count)) continue;
        if (count == cap) { cap = cap ? cap * 2 : 32; items = (ModelCandidate *)xrealloc(items, cap * sizeof(ModelCandidate)); }
        memset(&items[count], 0, sizeof(items[count]));
        memcpy(items[count].hash_hex, stage2 + pos, 64); items[count].hash_hex[64] = 0;
        items[count].hash_offset = pos; items[count].payload_start = payload_start; items[count].node_scan_start = node_pos; items[count].leading_cube_count = leading_cube_count;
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

static ptrdiff_t find_model_candidate_index_by_hash(const ModelCandidate *items, size_t count, const char *hash_hex) {
    size_t i;
    if (!hash_hex || !hash_hex[0]) return -1;
    for (i = 0; i < count; ++i) {
        if (strcmp(items[i].hash_hex, hash_hex) == 0) return (ptrdiff_t)i;
    }
    return -1;
}

static bool parse_metadata_model_hashes(const char *metadata_text, char main_hash[65], char arm_hash[65]) {
    SourceShaEntry *entries = NULL;
    size_t count = 0, i;
    bool ok = false;
    main_hash[0] = 0;
    arm_hash[0] = 0;
    if (!parse_source_sha256_entries(metadata_text, &entries, &count)) return false;
    for (i = 0; i < count; ++i) {
        if (strcmp(entries[i].tag, "model-main") == 0) copy_trunc(main_hash, 65, entries[i].hash_hex);
        else if (strcmp(entries[i].tag, "model-arm") == 0) copy_trunc(arm_hash, 65, entries[i].hash_hex);
        else if (strcmp(entries[i].tag, "main-model") == 0 && !main_hash[0]) copy_trunc(main_hash, 65, entries[i].hash_hex);
        else if (strcmp(entries[i].tag, "arm-model") == 0 && !arm_hash[0]) copy_trunc(arm_hash, 65, entries[i].hash_hex);
    }
    ok = main_hash[0] || arm_hash[0];
    free(entries);
    return ok;
}

static bool resolve_nodes_from_section(const uint8_t *stage2, size_t size, size_t hash_pos, size_t section_end, const char *role, const char *hash_hex, Node **out_nodes, size_t *out_count, char mode_out[64], size_t *payload_start_out, size_t *node_scan_start_out, size_t *leading_cube_count_out) {
    size_t cursor = hash_pos + 64, node_pos = 0, leading_cube_count = 0;
    uint32_t node_count_like = 0;
    Node first_node;
    bool ok;
    memset(&first_node, 0, sizeof(first_node));
    if (!read_varint(stage2, size, &cursor, &node_count_like)) return false;
    { int zero_skip = 0; while (cursor < section_end && stage2[cursor] == 0 && zero_skip < 8) { cursor++; zero_skip++; } }
    if (!find_first_model_node(stage2, size, cursor, section_end, 65536, &node_pos, &first_node, &leading_cube_count)) return false;
    ok = scan_nodes_with_leading(stage2, node_pos, section_end, cursor, true, out_nodes, out_count);
    if (ok) {
        copy_trunc(mode_out, 64, "metadata_ordered_section");
    } else {
        NodeChain *chains = NULL;
        size_t chain_count = 0;
        if (!partition_node_chains(stage2, size, node_pos, section_end, 2, 0, &chains, &chain_count) || chain_count == 0) {
            free_node_chains(chains, chain_count);
            free_node(&first_node);
            return false;
        }
        flatten_node_chains(chains, chain_count, out_nodes, out_count);
        copy_trunc(mode_out, 64, "metadata_ordered_section_chain_fallback");
    }
    *payload_start_out = cursor;
    *node_scan_start_out = node_pos;
    *leading_cube_count_out = leading_cube_count;
    (void)node_count_like;
    (void)role;
    (void)hash_hex;
    free_node(&first_node);
    return true;
}

static void synthesize_arm_from_main(const Node *, size_t, Node **, size_t *);
static void resolve_main_arm_nodes(const uint8_t *stage2, size_t size, const char *metadata_text, ModelResolution *out) {
    memset(out, 0, sizeof(*out));
    if (metadata_text && metadata_text[0]) {
        SourceShaEntry *entries = NULL;
        size_t entry_count = 0, i;
        char preferred_main[65], preferred_arm[65];
        if (parse_source_sha256_entries(metadata_text, &entries, &entry_count)) {
            size_t *entry_offsets = NULL;
            size_t main_hash_pos = 0, arm_hash_pos = 0, main_end = size, arm_end = size;
            bool have_main = false, have_arm = false;
            preferred_main[0] = 0;
            preferred_arm[0] = 0;
            entry_offsets = (size_t *)xcalloc(entry_count ? entry_count : 1, sizeof(size_t));
            parse_metadata_model_hashes(metadata_text, preferred_main, preferred_arm);
            for (i = 0; i < entry_count; ++i) {
                const uint8_t *hit = find_ascii_bytes(stage2, size, entries[i].hash_hex);
                if (!hit) continue;
                entry_offsets[i] = (size_t)(hit - stage2);
            }
            for (i = 0; i < entry_count; ++i) {
                size_t next_index;
                if (!entry_offsets[i]) continue;
                if (preferred_main[0] && strcmp(entries[i].hash_hex, preferred_main) == 0) {
                    main_hash_pos = entry_offsets[i];
                    main_end = size;
                    for (next_index = 0; next_index < entry_count; ++next_index) {
                        if (entry_offsets[next_index] > main_hash_pos && entry_offsets[next_index] < main_end) main_end = entry_offsets[next_index];
                    }
                    have_main = true;
                } else if (preferred_arm[0] && strcmp(entries[i].hash_hex, preferred_arm) == 0) {
                    arm_hash_pos = entry_offsets[i];
                    arm_end = size;
                    for (next_index = 0; next_index < entry_count; ++next_index) {
                        if (entry_offsets[next_index] > arm_hash_pos && entry_offsets[next_index] < arm_end) arm_end = entry_offsets[next_index];
                    }
                    have_arm = true;
                }
            }
            if (have_main && have_arm &&
                resolve_nodes_from_section(stage2, size, main_hash_pos, main_end, "main", preferred_main, &out->main_nodes, &out->main_count, out->main_mode, &out->main_payload_start, &out->main_node_scan_start, &out->main_leading_cube_count) &&
                resolve_nodes_from_section(stage2, size, arm_hash_pos, arm_end, "arm", preferred_arm, &out->arm_nodes, &out->arm_count, out->arm_mode, &out->arm_payload_start, &out->arm_node_scan_start, &out->arm_leading_cube_count)) {
                out->main_hash_offset = main_hash_pos;
                out->main_section_end = main_end;
                out->arm_hash_offset = arm_hash_pos;
                out->arm_section_end = arm_end;
                free(entry_offsets);
                free(entries);
                return;
            }
            free_nodes(out->main_nodes, out->main_count); out->main_nodes = NULL; out->main_count = 0;
            free_nodes(out->arm_nodes, out->arm_count); out->arm_nodes = NULL; out->arm_count = 0;
            memset(out->main_mode, 0, sizeof(out->main_mode));
            memset(out->arm_mode, 0, sizeof(out->arm_mode));
            free(entry_offsets);
            free(entries);
        }
    }
    {
        ModelCandidate *items = NULL; size_t count = 0, main_idx = (size_t)-1, arm_idx = (size_t)-1, i;
        char preferred_main[65], preferred_arm[65];
        detect_model_ranges(stage2, size, &items, &count);
        preferred_main[0] = 0;
        preferred_arm[0] = 0;
        if (metadata_text && metadata_text[0]) parse_metadata_model_hashes(metadata_text, preferred_main, preferred_arm);
        if (count >= 2 && (preferred_main[0] || preferred_arm[0])) {
            ptrdiff_t main_idx_pref = find_model_candidate_index_by_hash(items, count, preferred_main);
            ptrdiff_t arm_idx_pref = find_model_candidate_index_by_hash(items, count, preferred_arm);
            if (main_idx_pref >= 0) main_idx = (size_t)main_idx_pref;
            if (arm_idx_pref >= 0) arm_idx = (size_t)arm_idx_pref;
            if (main_idx == arm_idx) {
                main_idx = (size_t)-1;
                arm_idx = (size_t)-1;
            }
        }
        if (count >= 2) {
            if (main_idx == (size_t)-1 || arm_idx == (size_t)-1) {
                size_t a = count - 2;
                size_t b = count - 1;
                main_idx = score_main_candidate(&items[a]) >= score_main_candidate(&items[b]) ? a : b;
                arm_idx = score_arm_candidate(&items[a]) >= score_arm_candidate(&items[b]) ? a : b;
                if (main_idx == arm_idx) arm_idx = (main_idx == a) ? b : a;
            }
        }
        if (main_idx == (size_t)-1) {
            for (i = 0; i < count; ++i) if (main_idx == (size_t)-1 || score_main_candidate(&items[i]) > score_main_candidate(&items[main_idx])) main_idx = i;
        }
        if (arm_idx == (size_t)-1) {
            for (i = 0; i < count; ++i) if (i != main_idx && (arm_idx == (size_t)-1 || score_arm_candidate(&items[i]) > score_arm_candidate(&items[arm_idx]))) arm_idx = i;
        }
        if (main_idx != (size_t)-1 && arm_idx != (size_t)-1) {
            size_t main_end = items[main_idx].hash_offset < items[arm_idx].hash_offset ? items[arm_idx].hash_offset - 2 : size;
            size_t arm_end = items[arm_idx].hash_offset < items[main_idx].hash_offset ? items[main_idx].hash_offset - 2 : size;
            bool main_ok = false, arm_ok = false;
            main_ok = scan_nodes_with_leading(stage2, items[main_idx].node_scan_start, main_end, items[main_idx].payload_start, true, &out->main_nodes, &out->main_count);
            if (!main_ok) {
                NodeChain *main_chains = NULL;
                size_t main_chain_count = 0;
                if (partition_node_chains(stage2, size, items[main_idx].node_scan_start, main_end, 2, 0, &main_chains, &main_chain_count) && main_chain_count > 0) {
                    flatten_node_chains(main_chains, main_chain_count, &out->main_nodes, &out->main_count);
                    copy_trunc(out->main_mode, sizeof(out->main_mode), preferred_main[0] && strcmp(preferred_main, items[main_idx].hash_hex) == 0 ? "metadata_hash_candidate_scan_chain_fallback" : "candidate_scan_chain_fallback");
                    main_ok = true;
                } else {
                    free_node_chains(main_chains, main_chain_count);
                }
            } else {
                copy_trunc(out->main_mode, sizeof(out->main_mode), preferred_main[0] && strcmp(preferred_main, items[main_idx].hash_hex) == 0 ? "metadata_hash_candidate_scan" : "candidate_scan");
            }
            arm_ok = scan_nodes_with_leading(stage2, items[arm_idx].node_scan_start, arm_end, items[arm_idx].payload_start, true, &out->arm_nodes, &out->arm_count);
            if (!arm_ok) {
                NodeChain *arm_chains = NULL;
                size_t arm_chain_count = 0;
                if (partition_node_chains(stage2, size, items[arm_idx].node_scan_start, arm_end, 2, 0, &arm_chains, &arm_chain_count) && arm_chain_count > 0) {
                    flatten_node_chains(arm_chains, arm_chain_count, &out->arm_nodes, &out->arm_count);
                    copy_trunc(out->arm_mode, sizeof(out->arm_mode), preferred_arm[0] && strcmp(preferred_arm, items[arm_idx].hash_hex) == 0 ? "metadata_hash_candidate_scan_chain_fallback" : "candidate_scan_chain_fallback");
                    arm_ok = true;
                } else {
                    free_node_chains(arm_chains, arm_chain_count);
                }
            } else {
                copy_trunc(out->arm_mode, sizeof(out->arm_mode), preferred_arm[0] && strcmp(preferred_arm, items[arm_idx].hash_hex) == 0 ? "metadata_hash_candidate_scan" : "candidate_scan");
            }
            if (main_ok && arm_ok) {
                out->main_hash_offset = items[main_idx].hash_offset;
                out->main_payload_start = items[main_idx].payload_start;
                out->main_node_scan_start = items[main_idx].node_scan_start;
                out->main_section_end = main_end;
                out->main_leading_cube_count = items[main_idx].leading_cube_count;
                out->arm_hash_offset = items[arm_idx].hash_offset;
                out->arm_payload_start = items[arm_idx].payload_start;
                out->arm_node_scan_start = items[arm_idx].node_scan_start;
                out->arm_section_end = arm_end;
                out->arm_leading_cube_count = items[arm_idx].leading_cube_count;
                free(items);
                return;
            }
            free_nodes(out->main_nodes, out->main_count); out->main_nodes = NULL; out->main_count = 0;
            free_nodes(out->arm_nodes, out->arm_count); out->arm_nodes = NULL; out->arm_count = 0;
        }
        if (count > 0) {
            for (i = count; i-- > 0;) {
                if (scan_nodes_with_leading(stage2, items[i].node_scan_start, size, items[i].payload_start, true, &out->main_nodes, &out->main_count)) {
                    strcpy(out->main_mode, "last_candidate_fallback");
                    out->main_hash_offset = items[i].hash_offset;
                    out->main_payload_start = items[i].payload_start;
                    out->main_node_scan_start = items[i].node_scan_start;
                    out->main_section_end = size;
                    out->main_leading_cube_count = items[i].leading_cube_count;
                    break;
                }
            }
            if (out->main_nodes && count > 1) {
                for (i = count - 1; i-- > 0;) {
                    if (items[i].hash_offset == out->main_hash_offset) continue;
                    if (scan_nodes_with_leading(stage2, items[i].node_scan_start, size, items[i].payload_start, true, &out->arm_nodes, &out->arm_count)) {
                        strcpy(out->arm_mode, "last_candidate_fallback");
                        out->arm_hash_offset = items[i].hash_offset;
                        out->arm_payload_start = items[i].payload_start;
                        out->arm_node_scan_start = items[i].node_scan_start;
                        out->arm_section_end = size;
                        out->arm_leading_cube_count = items[i].leading_cube_count;
                        break;
                    }
                }
            }
            if (out->main_nodes) {
                if (!out->arm_nodes) {
                    synthesize_arm_from_main(out->main_nodes, out->main_count, &out->arm_nodes, &out->arm_count);
                    if (out->arm_nodes) {
                        strcpy(out->arm_mode, "main_arm_projection_fallback");
                    } else {
                        strcpy(out->arm_mode, "empty_fallback");
                    }
                    out->arm_hash_offset = 0;
                    out->arm_node_scan_start = 0;
                    out->arm_section_end = 0;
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
        if (partition_node_chains(stage2, size, 0, size, 2, 0, &chains, &chain_count) && chain_count >= 2) {
            size_t best_main = 0, best_arm = 1, ci;
            int best_main_score = -999999, best_main_cube_count = -1, best_main_node_count = -1;
            int best_arm_score = -999999, best_arm_cube_count = -1, best_arm_node_count = -1;
            for (ci = 0; ci < chain_count; ++ci) {
                int score, cube_count, node_count;
                score_main_chain_fallback(chains[ci].nodes, chains[ci].count, &score, &cube_count, &node_count);
                if (score > best_main_score ||
                    (score == best_main_score && cube_count > best_main_cube_count) ||
                    (score == best_main_score && cube_count == best_main_cube_count && node_count > best_main_node_count)) {
                    best_main_score = score;
                    best_main_cube_count = cube_count;
                    best_main_node_count = node_count;
                    best_main = ci;
                }
            }
            for (ci = 0; ci < chain_count; ++ci) {
                int score, cube_count, node_count;
                if (ci == best_main) continue;
                score_arm_chain_fallback(chains[ci].nodes, chains[ci].count, &score, &cube_count, &node_count);
                if (score > best_arm_score ||
                    (score == best_arm_score && cube_count > best_arm_cube_count) ||
                    (score == best_arm_score && cube_count == best_arm_cube_count && node_count > best_arm_node_count)) {
                    best_arm_score = score;
                    best_arm_cube_count = cube_count;
                    best_arm_node_count = node_count;
                    best_arm = ci;
                }
            }
            if (best_arm == best_main) best_arm = (best_main == 0) ? 1 : 0;
            take_chain_nodes(&chains[best_main], &out->main_nodes, &out->main_count);
            take_chain_nodes(&chains[best_arm], &out->arm_nodes, &out->arm_count);
            strcpy(out->main_mode, "chain_fallback");
            strcpy(out->arm_mode, "chain_fallback");
            out->main_hash_offset = 0;
            out->main_node_scan_start = out->main_count ? out->main_nodes[0].offset : 0;
            out->main_section_end = size;
            out->arm_hash_offset = 0;
            out->arm_node_scan_start = out->arm_count ? out->arm_nodes[0].offset : 0;
            out->arm_section_end = size;
            {
                size_t i;
                for (i = 0; i < chain_count; ++i) {
                    if (i == best_main || i == best_arm) continue;
                    free_nodes(chains[i].nodes, chains[i].count);
                }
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

static size_t count_chain_name_overlap(const Node *a, size_t a_count, const Node *b, size_t b_count) {
    size_t i, j, overlap = 0;
    for (i = 0; i < a_count; ++i) {
        for (j = 0; j < b_count; ++j) {
            if (strcmp(a[i].name, b[j].name) == 0) {
                overlap++;
                break;
            }
        }
    }
    return overlap;
}

static void score_main_chain_fallback(const Node *nodes, size_t count, int *score_out, int *cube_count_out, int *node_count_out) {
    bool has_root = false, has_body = false, has_head = false, has_left_leg = false, has_right_leg = false, has_left_arm = false, has_right_arm = false;
    int cube_count = 0, score;
    size_t i;
    for (i = 0; i < count; ++i) {
        if (nodes[i].cube_count > 0) cube_count++;
        if (strcmp(nodes[i].name, "Root") == 0) has_root = true;
        if (strcmp(nodes[i].name, "AllBody") == 0 || strcmp(nodes[i].name, "MAllBody") == 0) has_body = true;
        if (strcmp(nodes[i].name, "Head") == 0) has_head = true;
        if (strcmp(nodes[i].name, "LeftLeg") == 0) has_left_leg = true;
        if (strcmp(nodes[i].name, "RightLeg") == 0) has_right_leg = true;
        if (strcmp(nodes[i].name, "LeftArm") == 0) has_left_arm = true;
        if (strcmp(nodes[i].name, "RightArm") == 0) has_right_arm = true;
    }
    score = cube_count * 20 + (int)count;
    if (has_root) score += 500;
    if (has_body) score += 300;
    if (has_head) score += 200;
    if (has_left_leg && has_right_leg) score += 200;
    if (has_left_arm && has_right_arm) score += 100;
    *score_out = score;
    *cube_count_out = cube_count;
    *node_count_out = (int)count;
}

static void score_arm_chain_fallback(const Node *nodes, size_t count, int *score_out, int *cube_count_out, int *node_count_out) {
    bool has_left_arm = false, has_right_arm = false, has_forearm = false, has_locator = false, has_root = false, has_legs = false;
    int cube_count = 0, score;
    size_t i;
    for (i = 0; i < count; ++i) {
        if (nodes[i].cube_count > 0) cube_count++;
        if (strcmp(nodes[i].name, "LeftArm") == 0) has_left_arm = true;
        if (strcmp(nodes[i].name, "RightArm") == 0) has_right_arm = true;
        if (strcmp(nodes[i].name, "LeftForeArm") == 0 || strcmp(nodes[i].name, "RightForeArm") == 0) has_forearm = true;
        if (strcmp(nodes[i].name, "LeftHandLocator") == 0 || strcmp(nodes[i].name, "RightHandLocator") == 0) has_locator = true;
        if (strcmp(nodes[i].name, "Root") == 0) has_root = true;
        if (strstr(nodes[i].name, "LeftLeg") || strstr(nodes[i].name, "RightLeg")) has_legs = true;
    }
    score = cube_count * 20 + (int)count;
    if (has_left_arm) score += 400;
    if (has_right_arm) score += 400;
    if (has_forearm) score += 250;
    if (has_locator) score += 250;
    if (has_root) score -= 500;
    if (has_legs) score -= 300;
    *score_out = score;
    *cube_count_out = cube_count;
    *node_count_out = (int)count;
}

/* Arm synthesis: project arm-related nodes from main model when arm section is empty. */
static int arm_name_score(const char *name) {
    if (!name) return 0;
    if (strstr(name, "BackpackLocator") || strstr(name, "ElytraLocator") ||
        strstr(name, "PistolLocator") || strstr(name, "RifleLocator") ||
        strstr(name, "ShoulderLocator")) return -100;
    if ((strncmp(name, "Left", 4) == 0 || strncmp(name, "Right", 5) == 0) &&
        (strstr(name, "Arm") || strstr(name, "ForeArm") || strstr(name, "Hand"))) return 10;
    if (_stricmp(name, "Arm") == 0 || strstr(name, "BladeLocator") ||
        strstr(name, "SheathLocator") || strstr(name, "WaistLocator")) return 3;
    if (strstr(name, "sleeve") || strstr(name, "Sleeve")) return 6;
    return 0;
}

static void synthesize_arm_from_main(const Node *main_nodes, size_t main_count, Node **out_arm, size_t *out_count) {
    int *scores; size_t i, best_start = 0, best_end = 0, best_strong = 0;
    size_t span_start, span_end, strong;
    *out_arm = NULL; *out_count = 0;
    if (main_count < 4) return;
    scores = (int *)xcalloc(main_count, sizeof(int));
    for (i = 0; i < main_count; ++i) {
        int base = arm_name_score(main_nodes[i].name);
        int neighborhood = 0; size_t j;
        scores[i] = base;
        if (base < 0) continue;
        /* Alias bonus */
        if (main_nodes[i].alias && arm_name_score(main_nodes[i].alias) >= 10) scores[i] += 4;
        /* Neighborhood bonus */
        for (j = (i > 2 ? i - 2 : 0); j < main_count && j <= i + 2; ++j) {
            if (j == i) continue;
            int ns = arm_name_score(main_nodes[j].name);
            if (ns >= 10) neighborhood += 2;
            else if (ns > 0) neighborhood += 1;
        }
        scores[i] += (neighborhood > 4 ? 4 : neighborhood);
    }
    /* Find best contiguous span of high-scoring nodes */
    i = 0;
    while (i < main_count) {
        if (scores[i] < 6) { i++; continue; }
        span_start = i; span_end = i; strong = 0;
        while (span_end + 1 < main_count && (scores[span_end + 1] >= 6 || (span_end + 1 - span_start < 10 && scores[span_end + 1] >= 0))) span_end++;
        /* Expand to include context nodes */
        while (span_start > 0 && scores[span_start - 1] >= 3) span_start--;
        while (span_end + 1 < main_count && scores[span_end + 1] >= 3) span_end++;
        for (size_t k = span_start; k <= span_end; ++k)
            if (arm_name_score(main_nodes[k].name) >= 10) strong++;
        if (strong > best_strong) { best_strong = strong; best_start = span_start; best_end = span_end; }
        i = span_end + 1;
    }
    if (best_strong < 4) { free(scores); return; }
    /* Collect nodes with positive base score */
    { size_t count = 0, cap = 0; Node *arm = NULL;
      for (i = best_start; i <= best_end; ++i) {
          if (arm_name_score(main_nodes[i].name) <= 0) continue;
          if (count == cap) { cap = cap ? cap * 2 : 16; arm = (Node *)xrealloc(arm, cap * sizeof(Node)); }
          clone_node_deep(&main_nodes[i], &arm[count++]);
      }
      if (count < 4) { size_t j; for (j = 0; j < count; ++j) free_node(&arm[j]); free(arm); free(scores); return; }
      *out_arm = arm; *out_count = count;
    }
    free(scores);
}

static void resolve_extra_model_chains(const uint8_t *stage2, size_t size, const Node *main_nodes, size_t main_count, const Node *arm_nodes, size_t arm_count, NodeChain **out_chains, size_t *out_count) {
    NodeChain *chains = NULL, *extras = NULL;
    size_t chain_count = 0, extra_count = 0, extra_cap = 0, i, main_start = main_count ? main_nodes[0].offset : (size_t)-1, arm_start = arm_count ? arm_nodes[0].offset : (size_t)-1;
    if (!partition_node_chains(stage2, size, 0, size, 2, 0, &chains, &chain_count)) {
        *out_chains = NULL;
        *out_count = 0;
        return;
    }
    for (i = 0; i < chain_count; ++i) {
        bool have_cubes = false;
        size_t j, overlap_main, overlap_arm;
        if (chains[i].count == 0) continue;
        if (chains[i].nodes[0].offset == main_start || chains[i].nodes[0].offset == arm_start) continue;
        for (j = 0; j < chains[i].count; ++j) if (chains[i].nodes[j].cube_count > 0) { have_cubes = true; break; }
        if (!have_cubes) continue;
        overlap_main = count_chain_name_overlap(chains[i].nodes, chains[i].count, main_nodes, main_count);
        overlap_arm = count_chain_name_overlap(chains[i].nodes, chains[i].count, arm_nodes, arm_count);
        if (overlap_main >= ((chains[i].count / 2) > 2 ? (chains[i].count / 2) : 2) || overlap_arm >= ((chains[i].count / 2) > 2 ? (chains[i].count / 2) : 2)) continue;
        if (extra_count == extra_cap) {
            extra_cap = extra_cap ? extra_cap * 2 : 8;
            extras = (NodeChain *)xrealloc(extras, extra_cap * sizeof(NodeChain));
        }
        extras[extra_count++] = chains[i];
        memset(&chains[i], 0, sizeof(chains[i]));
    }
    free_node_chains(chains, chain_count);
    *out_chains = extras;
    *out_count = extra_count;
}

static char *slugify_identifier_dup(const char *text) {
    Buffer out;
    size_t i;
    memset(&out, 0, sizeof(out));
    if (!text) return dup_str("extra_model");
    for (i = 0; text[i]; ++i) {
        unsigned char ch = (unsigned char)text[i];
        if (isalnum(ch)) {
            char lower = (char)tolower(ch);
            buffer_append(&out, &lower, 1);
        } else if (out.size && out.data[out.size - 1] != '_') {
            buffer_append_u8(&out, '_');
        }
    }
    while (out.size && out.data[out.size - 1] == '_') out.size--;
    if (out.size == 0) buffer_append(&out, "extra_model", 11);
    buffer_append_u8(&out, 0);
    return (char *)out.data;
}

static void free_extra_model_infos(ExtraModelInfo *items, size_t count) {
    size_t i;
    for (i = 0; i < count; ++i) {
        free(items[i].name);
        free(items[i].identifier);
        free(items[i].obj_path);
        free(items[i].json_path);
    }
    free(items);
}

static void free_non_player_groups(NonPlayerGroup *groups, size_t count) {
    size_t i;
    for (i = 0; i < count; ++i) free(groups[i].name);
    free(groups);
}

static void free_non_player_outputs(NonPlayerOutput *items, size_t count) {
    size_t i;
    for (i = 0; i < count; ++i) {
        free(items[i].name);
        free(items[i].model_rel);
        free(items[i].animation_rel);
        free(items[i].texture_rel);
    }
    free(items);
}

static void free_player_texture_outputs(PlayerTextureOutput *items, size_t count) {
    size_t i;
    for (i = 0; i < count; ++i) {
        free(items[i].name);
        free(items[i].relpath);
    }
    free(items);
}

static void free_controller_outputs(ControllerOutput *items, size_t count) {
    size_t i;
    for (i = 0; i < count; ++i) {
        free(items[i].name);
        free(items[i].record_name);
        free(items[i].relpath);
        free(items[i].status);
    }
    free(items);
}

static void free_named_blobs(NamedBlob *items, size_t count) {
    size_t i;
    for (i = 0; i < count; ++i) {
        free(items[i].name);
        buffer_free(&items[i].data);
    }
    free(items);
}
static void stage2_to_model_vertex(float x, float y, float z, float *ox, float *oy, float *oz) { *ox = -x * 16.0f; *oy = y * 16.0f; *oz = z * 16.0f; }
static void stage2_to_model_normal(const float normal[3], float *ox, float *oy, float *oz) { *ox = -normal[0]; *oy = normal[1]; *oz = normal[2]; }

static void write_mtl(const wchar_t *path, const char *material_name, const char *texture_name) {
    FILE *fp = _wfopen(path, L"wb");
    if (!fp) die("failed to open mtl");
    fprintf(fp, "newmtl %s\nKa 1.0 1.0 1.0\nKd 1.0 1.0 1.0\nKs 0.0 0.0 0.0\nd 1.0\nmap_Kd %s\n", material_name, texture_name);
    fclose(fp);
}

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

