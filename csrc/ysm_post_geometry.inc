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

/* Find the first previous node whose name matches any of the given targets. */
static const char *find_prev_node_any(const Node *nodes, size_t index, const char **targets, size_t target_count) {
    size_t j, t;
    for (j = index; j-- > 0;)
        for (t = 0; t < target_count; ++t)
            if (strcmp(nodes[j].name, targets[t]) == 0) return nodes[j].name;
    return NULL;
}

static const char *find_next_node_any_limited(const Node *nodes, size_t count, size_t index, const char **targets, size_t target_count, size_t limit) {
    size_t stop = index + 1 + limit;
    size_t j, t;
    if (stop > count) stop = count;
    for (j = index + 1; j < stop; ++j)
        for (t = 0; t < target_count; ++t)
            if (strcmp(nodes[j].name, targets[t]) == 0) return nodes[j].name;
    return NULL;
}

/* Structural parent overrides validated across 10+ source models. */
static const char *infer_structural_parent(const Node *nodes, size_t count, size_t index) {
    const char *name = nodes[index].name;
    /* Core skeleton */
    if (strcmp(name, "Breast") == 0) { const char *t[] = {"UpperBody", "MUpperBody"}; return find_prev_node_any(nodes, index, t, 2); }
    if (strcmp(name, "AllHead") == 0) { const char *t[] = {"UpperBody", "MUpperBody", "UpBody"}; return find_prev_node_any(nodes, index, t, 3); }
    if (strcmp(name, "Eyes") == 0) { const char *t[] = {"Face", "Head", "AllHead"}; return find_prev_node_any(nodes, index, t, 3); }
    if (strcmp(name, "Arm") == 0) { const char *t[] = {"UpperBody", "UpBody", "AllBody", "Body"}; return find_prev_node_any(nodes, index, t, 4); }
    if (strcmp(name, "LeftForeArm") == 0) { const char *t[] = {"LeftArm"}; return find_prev_node_any(nodes, index, t, 1); }
    if (strcmp(name, "RightForeArm") == 0) { const char *t[] = {"RightArm"}; return find_prev_node_any(nodes, index, t, 1); }
    if (strcmp(name, "LeftHand") == 0) { const char *t[] = {"LeftForeArm"}; return find_prev_node_any(nodes, index, t, 1); }
    if (strcmp(name, "RightHand") == 0) { const char *t[] = {"RightForeArm"}; return find_prev_node_any(nodes, index, t, 1); }
    if (strcmp(name, "Leg") == 0) { const char *t[] = {"DownBody", "Body", "AllBody"}; return find_prev_node_any(nodes, index, t, 3); }
    if (strcmp(name, "LeftLowerLeg") == 0) { const char *t[] = {"LeftLeg"}; return find_prev_node_any(nodes, index, t, 1); }
    if (strcmp(name, "RightLowerLeg") == 0) { const char *t[] = {"RightLeg"}; return find_prev_node_any(nodes, index, t, 1); }
    if (strcmp(name, "LeftFoot") == 0) { const char *t[] = {"LeftLowerLeg"}; return find_prev_node_any(nodes, index, t, 1); }
    if (strcmp(name, "RightFoot") == 0) { const char *t[] = {"RightLowerLeg"}; return find_prev_node_any(nodes, index, t, 1); }
    if (strcmp(name, "DownBody") == 0) { const char *t[] = {"AllBody"}; return find_prev_node_any(nodes, index, t, 1); }
    if (strcmp(name, "MUpperBody") == 0) { const char *t[] = {"UpBody", "UpperBody"}; return find_prev_node_any(nodes, index, t, 2); }
    if (strcmp(name, "LeftArm") == 0) { const char *t[] = {"Arm"}; return find_prev_node_any(nodes, index, t, 1); }
    if (strcmp(name, "RightArm") == 0) { const char *t[] = {"Arm"}; return find_prev_node_any(nodes, index, t, 1); }
    if (strcmp(name, "UpBody") == 0) { const char *t[] = {"AllBody"}; return find_prev_node_any(nodes, index, t, 1); }
    if (strcmp(name, "LeftHandLocator") == 0) { const char *t[] = {"LeftHand"}; return find_prev_node_any(nodes, index, t, 1); }
    if (strcmp(name, "RightHandLocator") == 0) { const char *t[] = {"RightHand"}; return find_prev_node_any(nodes, index, t, 1); }
    if (strcmp(name, "LeftLeg") == 0) { const char *t[] = {"Leg"}; return find_prev_node_any(nodes, index, t, 1); }
    if (strcmp(name, "RightLeg") == 0) { const char *t[] = {"Leg"}; return find_prev_node_any(nodes, index, t, 1); }
    if (strcmp(name, "Hair") == 0) { const char *t[] = {"Head"}; return find_prev_node_any(nodes, index, t, 1); }
    if (strcmp(name, "UpperBody") == 0) { const char *t[] = {"MUpperBody"}; return find_prev_node_any(nodes, index, t, 1); }
    if (strcmp(name, "AllBody") == 0) { const char *t[] = {"MAllBody", "Root"}; return find_prev_node_any(nodes, index, t, 2); }
    if (strcmp(name, "MAllBody") == 0) { const char *t[] = {"Root"}; return find_prev_node_any(nodes, index, t, 1); }
    if (strcmp(name, "MHead") == 0) { const char *t[] = {"AllHead"}; return find_prev_node_any(nodes, index, t, 1); }
    if (strcmp(name, "Face") == 0) { const char *t[] = {"Head"}; return find_prev_node_any(nodes, index, t, 1); }
    if (strcmp(name, "Head") == 0) { const char *t[] = {"MHead", "AllHead"}; return find_prev_node_any(nodes, index, t, 2); }
    if (strcmp(name, "Eyelid") == 0) { const char *t[] = {"Eyes"}; return find_prev_node_any(nodes, index, t, 1); }
    if (strcmp(name, "Eyebrow") == 0 || strcmp(name, "EyeBrow") == 0) { const char *t[] = {"Eyes"}; return find_prev_node_any(nodes, index, t, 1); }
    if (strcmp(name, "RightEyelid") == 0) { const char *t[] = {"Eyelid"}; return find_prev_node_any(nodes, index, t, 1); }
    if (strcmp(name, "LeftEyelid") == 0) { const char *t[] = {"Eyelid"}; return find_prev_node_any(nodes, index, t, 1); }
    /* Locators */
    if (strcmp(name, "BackpackLocator") == 0) { const char *t[] = {"UpperBody"}; return find_prev_node_any(nodes, index, t, 1); }
    if (strcmp(name, "PistolLocator") == 0) { const char *t[] = {"UpBody"}; return find_prev_node_any(nodes, index, t, 1); }
    if (strcmp(name, "RifleLocator") == 0) { const char *t[] = {"UpperBody"}; return find_prev_node_any(nodes, index, t, 1); }
    if (strcmp(name, "ElytraLocator") == 0) { const char *t[] = {"UpperBody"}; return find_prev_node_any(nodes, index, t, 1); }
    if (strcmp(name, "BladeLocator") == 0) { const char *t[] = {"RightHand"}; return find_prev_node_any(nodes, index, t, 1); }
    if (strcmp(name, "SheathLocator") == 0) { const char *t[] = {"LeftHand"}; return find_prev_node_any(nodes, index, t, 1); }
    if (strcmp(name, "molang") == 0) { const char *t[] = {"Root"}; return find_prev_node_any(nodes, index, t, 1); }
    if (strcmp(name, "LeftShoulderLocator") == 0 || strcmp(name, "RightShoulderLocator") == 0) { const char *t[] = {"Head"}; return find_prev_node_any(nodes, index, t, 1); }
    if (strcmp(name, "LeftWaistLocator") == 0) { const char *t[] = {"LeftHand"}; return find_prev_node_any(nodes, index, t, 1); }
    if (strcmp(name, "RightWaistLocator") == 0) {
        const char *next_targets[] = {"DownBody", "Waist"};
        const char *prev_targets[] = {"UpBody"};
        if (find_next_node_any_limited(nodes, count, index, next_targets, 2, 3)) return find_prev_node_any(nodes, index, prev_targets, 1);
    }
    return NULL;
}

static const char *infer_parent_name(const Node *nodes, size_t count, size_t index, char **parents) {
    const Node *node = &nodes[index]; size_t j;
    const char *structural;
    if (index == 0) return NULL;
    /* Try structural override first */
    structural = infer_structural_parent(nodes, count, index);
    if (structural) return structural;
    if (nodes[index - 1].name[0] == 'M' && strcmp(nodes[index - 1].name + 1, node->name) == 0 && same_pivot(&nodes[index - 1], node)) return nodes[index - 1].name;
    if (node->alias && node->alias[0] && strcmp(node->alias, node->name) != 0 && strcmp(node->alias, "geometry.unknown") != 0)
        for (j = 0; j < index; ++j)
            if (strcmp(nodes[j].name, node->alias) == 0) return nodes[j].name;
    if (strstr(node->name, "Locator")) for (j = index; j-- > 0;) if (same_pivot(&nodes[j], node) && !strstr(nodes[j].name, "Locator")) return nodes[j].name;
    for (j = index; j-- > 0;) if (same_pivot(&nodes[j], node)) return nodes[j].name;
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

/* --- OBB cube decomposition for geometry JSON --- */

static float vec3_dot(const float *a, const float *b) { return a[0]*b[0] + a[1]*b[1] + a[2]*b[2]; }
static void vec3_cross(const float *a, const float *b, float *out) { out[0]=a[1]*b[2]-a[2]*b[1]; out[1]=a[2]*b[0]-a[0]*b[2]; out[2]=a[0]*b[1]-a[1]*b[0]; }
static float vec3_len(const float *v) { return sqrtf(v[0]*v[0]+v[1]*v[1]+v[2]*v[2]); }
static void vec3_normalize(const float *v, float *out) { float l=vec3_len(v); if(l<1e-10f){out[0]=out[1]=out[2]=0;return;} out[0]=v[0]/l;out[1]=v[1]/l;out[2]=v[2]/l; }
static void vec3_scale_to(const float *v, float s, float *out) { out[0]=v[0]*s;out[1]=v[1]*s;out[2]=v[2]*s; }

static void cube_rotation_matrix_to_xyz_deg(const float axes[3][3], float *rx, float *ry, float *rz) {
    float r20 = axes[0][2]; /* x_axis[2] */
    if (fabsf(r20) < 0.999999f) {
        float y = asinf(-r20);
        float x = atan2f(axes[1][2], axes[2][2]);
        float z = atan2f(axes[0][1], axes[0][0]);
        *rx = -x * (180.0f / 3.14159265358979323846f);
        *ry = -y * (180.0f / 3.14159265358979323846f);
        *rz =  z * (180.0f / 3.14159265358979323846f);
    } else {
        float y = (r20 <= -1.0f) ? (3.14159265358979323846f / 2.0f) : (-3.14159265358979323846f / 2.0f);
        float x = atan2f(-axes[2][1], axes[1][1]);
        *rx = -x * (180.0f / 3.14159265358979323846f);
        *ry = -y * (180.0f / 3.14159265358979323846f);
        *rz = 0.0f;
    }
    /* Cube rotation sign convention: negate Y and Z */
    *ry = -*ry;
    *rz = -*rz;
}

static void face_uv_bounds(const Face *face, float *min_u, float *min_v, float *max_u, float *max_v) {
    size_t v;
    *min_u = *max_u = face->verts[0][3];
    *min_v = *max_v = face->verts[0][4];
    for (v = 1; v < 4; ++v) {
        float u = face->verts[v][3], vv = face->verts[v][4];
        if (u < *min_u) *min_u = u; if (u > *max_u) *max_u = u;
        if (vv < *min_v) *min_v = vv; if (vv > *max_v) *max_v = vv;
    }
}

static void write_cube_json(FILE *fp, const Cube *cube, int tex_w, int tex_h) {
    float unique_axes[3][3];
    int axis_count = 0;
    size_t fi;
    int perm_table[6][3] = {{0,1,2},{0,2,1},{1,0,2},{1,2,0},{2,0,1},{2,1,0}};

    for (fi = 0; fi < cube->face_count && axis_count < 3; ++fi) {
        float n[3], nn[3]; int dup = 0, j;
        n[0] = -cube->faces[fi].normal[0]; n[1] = cube->faces[fi].normal[1]; n[2] = cube->faces[fi].normal[2];
        vec3_normalize(n, nn);
        if (vec3_len(nn) < 0.5f) { axis_count = 0; break; }
        for (j = 0; j < axis_count; ++j)
            if (fabsf(vec3_dot(nn, unique_axes[j])) > 0.99f) { dup = 1; break; }
        if (!dup) { memcpy(unique_axes[axis_count], nn, sizeof(float)*3); axis_count++; }
    }

    if (cube->face_count >= 6 && axis_count == 3) {
        float best_mapped[3][3]; float best_score = 1e30f; int found = 0;
        int pi, si;
        for (pi = 0; pi < 6; ++pi) {
            for (si = 0; si < 8; ++si) {
                float cand[3][3], cross[3], crx, cry, crz, score; int k;
                for (k = 0; k < 3; ++k) {
                    float sign = (si & (1 << k)) ? -1.0f : 1.0f;
                    vec3_scale_to(unique_axes[perm_table[pi][k]], sign, cand[k]);
                }
                vec3_cross(cand[0], cand[1], cross);
                if (vec3_dot(cross, cand[2]) < 0.5f) continue;
                cube_rotation_matrix_to_xyz_deg(cand, &crx, &cry, &crz);
                score = fabsf(crx) + fabsf(cry) + fabsf(crz);
                if (score < best_score) { best_score = score; memcpy(best_mapped, cand, sizeof(best_mapped)); found = 1; }
            }
        }
        if (found) {
            float proj_min[3], proj_max[3], size[3], center[3]={0,0,0}, origin[3];
            float crx, cry, crz; int k;
            proj_min[0]=proj_min[1]=proj_min[2]=1e30f; proj_max[0]=proj_max[1]=proj_max[2]=-1e30f;
            for (fi = 0; fi < cube->face_count; ++fi) {
                size_t v;
                for (v = 0; v < 4; ++v) {
                    float wx, wy, wz, vert[3];
                    stage2_to_model_vertex(cube->faces[fi].verts[v][0], cube->faces[fi].verts[v][1], cube->faces[fi].verts[v][2], &wx, &wy, &wz);
                    vert[0]=wx; vert[1]=wy; vert[2]=wz;
                    for (k = 0; k < 3; ++k) {
                        float d = vec3_dot(vert, best_mapped[k]);
                        if (d < proj_min[k]) proj_min[k] = d;
                        if (d > proj_max[k]) proj_max[k] = d;
                    }
                }
            }
            for (k = 0; k < 3; ++k) {
                size[k] = proj_max[k] - proj_min[k];
                float mid = (proj_min[k] + proj_max[k]) / 2.0f;
                center[0] += best_mapped[k][0] * mid; center[1] += best_mapped[k][1] * mid; center[2] += best_mapped[k][2] * mid;
            }
            for (k = 0; k < 3; ++k) origin[k] = center[k] - size[k] / 2.0f;
            cube_rotation_matrix_to_xyz_deg(best_mapped, &crx, &cry, &crz);
            fprintf(fp, "            {\n              \"origin\": [%.6f, %.6f, %.6f],\n              \"size\": [%.6f, %.6f, %.6f],\n              \"pivot\": [%.6f, %.6f, %.6f]",
                origin[0], origin[1], origin[2], size[0], size[1], size[2], center[0], center[1], center[2]);
            if (fabsf(crx) > 1e-4f || fabsf(cry) > 1e-4f || fabsf(crz) > 1e-4f)
                fprintf(fp, ",\n              \"rotation\": [%.6f, %.6f, %.6f]", crx, cry, crz);
            /* Per-face UV using OBB axes */
            { int has_uv = 0;
              for (fi = 0; fi < cube->face_count; ++fi) {
                float n[3], scores[3], mu, mv, xu, xv; int ai; float av; const char *fname;
                n[0]=-cube->faces[fi].normal[0]; n[1]=cube->faces[fi].normal[1]; n[2]=cube->faces[fi].normal[2];
                for (k=0;k<3;++k) scores[k]=vec3_dot(n,best_mapped[k]);
                ai=0; if(fabsf(scores[1])>fabsf(scores[ai]))ai=1; if(fabsf(scores[2])>fabsf(scores[ai]))ai=2;
                av=scores[ai];
                fname = ai==0?(av>=0?"west":"east"):ai==1?(av>=0?"up":"down"):(av>=0?"south":"north");
                face_uv_bounds(&cube->faces[fi],&mu,&mv,&xu,&xv);
                if (!has_uv) fprintf(fp, ",\n              \"uv\": {");
                else fprintf(fp, ",");
                fprintf(fp, "\n                \"%s\": {\"uv\": [%.4f, %.4f], \"uv_size\": [%.4f, %.4f]}",
                    fname, mu*(float)tex_w, mv*(float)tex_h, (xu-mu)*(float)tex_w, (xv-mv)*(float)tex_h);
                has_uv=1;
              }
              if (has_uv) fprintf(fp, "\n              }");
            }
            fprintf(fp, "\n            }");
            return;
        }
    }
    /* Fallback: AABB with simple UV */
    { float mins[3], maxs[3]; int has_uv = 0;
      cube_bounds(cube, mins, maxs);
      fprintf(fp, "            {\n              \"origin\": [%.6f, %.6f, %.6f],\n              \"size\": [%.6f, %.6f, %.6f]",
          mins[0], mins[1], mins[2], maxs[0]-mins[0], maxs[1]-mins[1], maxs[2]-mins[2]);
      for (fi = 0; fi < cube->face_count; ++fi) {
          float n[3], mu, mv, xu, xv; const char *fname;
          n[0]=-cube->faces[fi].normal[0]; n[1]=cube->faces[fi].normal[1]; n[2]=cube->faces[fi].normal[2];
          fname = (fabsf(n[0])>=fabsf(n[1])&&fabsf(n[0])>=fabsf(n[2]))?(n[0]>=0?"west":"east"):(fabsf(n[1])>=fabsf(n[2]))?(n[1]>=0?"up":"down"):(n[2]>=0?"south":"north");
          face_uv_bounds(&cube->faces[fi],&mu,&mv,&xu,&xv);
          if (!has_uv) fprintf(fp, ",\n              \"uv\": {");
          else fprintf(fp, ",");
          fprintf(fp, "\n                \"%s\": {\"uv\": [%.4f, %.4f], \"uv_size\": [%.4f, %.4f]}",
              fname, mu*(float)tex_w, mv*(float)tex_h, (xu-mu)*(float)tex_w, (xv-mv)*(float)tex_h);
          has_uv=1;
      }
      if (has_uv) fprintf(fp, "\n              }");
      fprintf(fp, "\n            }");
    }
}

static void write_geometry_json(const Node *nodes, size_t node_count, const wchar_t *path, const char *identifier, const GeometryDescription *geo_desc, int texture_width, int texture_height) {
    FILE *fp = _wfopen(path, L"wb"); char **parents; size_t i;
    const char *desc_identifier = (geo_desc && geo_desc->present && geo_desc->identifier[0]) ? geo_desc->identifier : identifier;
    int tex_w = (geo_desc && geo_desc->present && geo_desc->texture_width > 0) ? geo_desc->texture_width : (texture_width > 0 ? texture_width : 128);
    int tex_h = (geo_desc && geo_desc->present && geo_desc->texture_height > 0) ? geo_desc->texture_height : (texture_height > 0 ? texture_height : 128);
    float vbw = (geo_desc && geo_desc->present) ? geo_desc->visible_bounds_width : 32.0f;
    float vbh = (geo_desc && geo_desc->present) ? geo_desc->visible_bounds_height : 32.0f;
    float vbo0 = (geo_desc && geo_desc->present) ? geo_desc->visible_bounds_offset[0] : 0.0f;
    float vbo1 = (geo_desc && geo_desc->present) ? geo_desc->visible_bounds_offset[1] : 16.0f;
    float vbo2 = (geo_desc && geo_desc->present) ? geo_desc->visible_bounds_offset[2] : 0.0f;
    if (!fp) die("failed to open geometry json");
    parents = (char **)xcalloc(node_count ? node_count : 1, sizeof(char *));
    fprintf(fp, "{\n  \"format_version\": \"1.12.0\",\n  \"minecraft:geometry\": [\n    {\n      \"description\": {\n        \"identifier\": ");
    json_write_string(fp, desc_identifier ? desc_identifier : "");
    fprintf(fp, ",\n        \"texture_width\": %d,\n        \"texture_height\": %d,\n        \"visible_bounds_width\": %.6f,\n        \"visible_bounds_height\": %.6f,\n        \"visible_bounds_offset\": [%.6f, %.6f, %.6f]\n      },\n      \"bones\": [\n",
            tex_w, tex_h, vbw, vbh, vbo0, vbo1, vbo2);
    for (i = 0; i < node_count; ++i) {
        const char *parent = infer_parent_name(nodes, node_count, i, parents); float px = -nodes[i].transform[1], py = nodes[i].transform[2], pz = nodes[i].transform[3]; float rx = -nodes[i].transform[4] * (180.0f / 3.14159265358979323846f), ry = -nodes[i].transform[5] * (180.0f / 3.14159265358979323846f), rz = nodes[i].transform[6] * (180.0f / 3.14159265358979323846f); size_t cube_idx;
        parents[i] = parent ? dup_str(parent) : NULL;
        fprintf(fp, "        {\n          \"name\": "); json_write_string(fp, nodes[i].name); fprintf(fp, ",\n          \"pivot\": [%.6f, %.6f, %.6f]", px, py, pz);
        if (parent) { fprintf(fp, ",\n          \"parent\": "); json_write_string(fp, parent); }
        if (fabs(rx) > 1e-4f || fabs(ry) > 1e-4f || fabs(rz) > 1e-4f) fprintf(fp, ",\n          \"rotation\": [%.6f, %.6f, %.6f]", rx, ry, rz);
        if (nodes[i].cube_count > 0) {
            fprintf(fp, ",\n          \"cubes\": [\n");
            for (cube_idx = 0; cube_idx < nodes[i].cube_count; ++cube_idx) {
                write_cube_json(fp, &nodes[i].cubes[cube_idx], tex_w, tex_h);
                fprintf(fp, "%s\n", cube_idx + 1 < nodes[i].cube_count ? "," : "");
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
    fname_w = dup_wstr(texture_path); slash = wcsrchr(fname_w, L'\\'); if (!slash) slash = wcsrchr(fname_w, L'/'); texture_name_utf8 = (char *)xmalloc(1024); WideCharToMultiByte(CP_UTF8, 0, slash ? slash + 1 : fname_w, -1, texture_name_utf8, 1024, NULL, NULL);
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
