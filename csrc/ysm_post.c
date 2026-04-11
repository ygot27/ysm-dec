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
#include <zlib.h>
#ifdef _WIN32
#include <direct.h>
#include <windows.h>
#include <objbase.h>
#include <objidl.h>
#include <wincodec.h>
#else
#include <unistd.h>
#endif

#include "ysm_common.h"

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
    size_t main_payload_start;
    size_t main_node_scan_start;
    size_t main_section_end;
    size_t main_leading_cube_count;
    size_t arm_hash_offset;
    size_t arm_payload_start;
    size_t arm_node_scan_start;
    size_t arm_section_end;
    size_t arm_leading_cube_count;
} ModelResolution;

typedef struct {
    bool present;
    char identifier[80];
    int texture_width;
    int texture_height;
    float visible_bounds_width;
    float visible_bounds_height;
    float visible_bounds_offset[3];
    bool has_ysm_height_scale;
    bool has_ysm_width_scale;
    float ysm_height_scale;
    float ysm_width_scale;
} GeometryDescription;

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
    char *name;
    char *role;
    KeyValue *contacts;
    size_t contact_count;
    char *comment;
} TailAuthor;

typedef struct {
    char *type;
    char *title;
    char *description;
    char *value;
    bool is_range;
    float range_step;
    float range_min;
    float range_max;
    KeyValue *labels;
    size_t label_count;
    float raw_floats[3];
} TailButtonForm;

typedef struct {
    char *id;
    char *name;
    uint8_t separator;
    TailButtonForm *forms;
    size_t form_count;
} TailButton;

typedef struct {
    char *id;
    KeyValue *items;
    size_t item_count;
} TailClassifyGroup;

typedef struct {
    char *owner_name;
    uint8_t unknown_prefix[2];
    uint16_t unknown_prefix_u16_le;
} TailAvatarEntry;

typedef struct {
    bool present;
    size_t stream_size;
    size_t full_size;
    size_t tail_size;
    float texture_width;
    float texture_height;
    float visible_bounds_height;
    float visible_bounds_width;
    float visible_bounds_offset[8];
    size_t visible_bounds_offset_count;
    float ysm_height_scale;
    float ysm_width_scale;
    float unknown_tail_f32;
    uint8_t closing_hash_len;
    char *closing_hash;
    uint8_t info_tag;
    char *metadata_name;
    char *metadata_tips;
    char *metadata_license_type;
    uint8_t author_separator;
    TailAuthor *authors;
    size_t author_count;
    KeyValue *links;
    size_t link_count;
    float height_scale;
    float width_scale;
    KeyValue *extra_animation;
    size_t extra_animation_count;
    TailButton *buttons;
    size_t button_count;
    bool have_classify_separator;
    uint8_t classify_separator;
    TailClassifyGroup *classify_groups;
    size_t classify_group_count;
    char *default_texture;
    char *preview_animation;
    bool free_flag;
    bool render_layers_first;
    bool all_cutout;
    bool disable_preview_rotation;
    bool gui_no_lighting;
    uint8_t avatar_reserved_after_flags[3];
    size_t avatar_reserved_count;
    TailAvatarEntry *avatar_entries;
    size_t avatar_entry_count;
    size_t tail_parse_end;
} Stage2FullTailInfo;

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

typedef enum {
    SHA_GROUP_GLOBAL = 0,
    SHA_GROUP_PLAYER,
    SHA_GROUP_PROJECTILE,
    SHA_GROUP_VEHICLE
} SourceShaGroupKind;

typedef struct {
    SourceShaGroupKind group_kind;
    char group_name[64];
    char tag[64];
    char logical_name[128];
    char hash_hex[65];
} SourceShaEntry;

typedef struct {
    char *label;
    SourceShaGroupKind group_kind;
    char hash_hex[65];
    size_t hash_offset;
    size_t section_start;
    size_t section_end;
    size_t parsed_count;
    char mode[64];
} AnimationSectionInfo;

typedef struct {
    AnimationSectionInfo *sections;
    size_t section_count;
    size_t animation_count;
} AnimationRecoveryResult;

typedef struct {
    size_t nodes_with_geometry;
    size_t quads;
    size_t vertices_written;
    size_t texcoords_written;
    size_t normals_written;
    size_t face_vertices_written;
} ObjStats;

typedef struct {
    char *name;
    char *identifier;
    size_t node_count;
    size_t node_scan_start;
    size_t hash_offset;
    char hash_hex[65];
    wchar_t *obj_path;
    wchar_t *json_path;
    ObjStats stats;
} ExtraModelInfo;

typedef struct {
    char *name;
    SourceShaGroupKind kind;
    char model_hash[65];
    char animation_hash[65];
    char texture_hash[65];
} NonPlayerGroup;

typedef struct {
    char *name;
    SourceShaGroupKind kind;
    char *model_rel;
    char *animation_rel;
    char *texture_rel;
    char mode[64];
} NonPlayerOutput;

typedef struct {
    char *name;
    char *relpath;
} PlayerTextureOutput;

typedef struct {
    char *name;
    char hash_hex[65];
    char *record_name;
    char *relpath;
    char *status;
    size_t controller_count;
} ControllerOutput;

typedef struct {
    char *name;
    Buffer data;
} NamedBlob;

typedef struct {
    char label[32];
    AnimationRecord *records;
    size_t record_count;
} GenericAnimChunk;

typedef struct {
    size_t total;
    size_t marker_count;
    size_t arrow_env_count;
    size_t parallel_count;
    size_t pre_parallel_count;
    size_t extra_like_count;
    size_t arm_action_count;
    size_t main_hint_count;
    size_t tlm_like_count;
    size_t zero_bone_count;
    size_t explicit_arrow_count;
    size_t explicit_tac_count;
    size_t explicit_carryon_count;
    size_t explicit_parcool_count;
    size_t explicit_swem_count;
    size_t explicit_iss_count;
    size_t explicit_slashblade_count;
    size_t explicit_extra_count;
} AnimChunkFeatures;

static void copy_trunc(char *dst, size_t dst_size, const char *src);
static const char *normalize_section_label(const char *name);
static char *animation_output_filename_dup(const char *label);
static bool parse_source_sha256_entries(const char *metadata_text, SourceShaEntry **out_entries, size_t *out_count);
static bool find_section_bounds_by_hash(const uint8_t *stage2, size_t size, const char *metadata_text, const char *hash_hex, size_t *out_hash_pos, size_t *out_section_end);
static void free_animation_recovery(AnimationRecoveryResult *result);

#include "ysm_post_platform.inc"

#include "ysm_post_models.inc"

#include "ysm_post_animations.inc"

#include "ysm_post_geometry.inc"

#include "ysm_post_pack.inc"

int wmain(int argc, wchar_t **argv) {
    wchar_t *root_dir, *stage2_path, *stage2_full_path, *metadata_path, *restored_dir, *pack_dir, *mesh_dir, *resources_dir, *lang_dir, *sounds_dir, *functions_dir, *textures_dir, *meshes_out_dir, *animations_dir, *pack_animations_dir, *controller_dir, *models_dir, *extra_models_pack_dir;
    Buffer stage2, stage2_full, metadata_text, metadata_nul, gui_fg_png, gui_bg_png; ResourceRecord *resources = NULL; size_t resource_count = 0, resource_cap = 0; const ResourceRecord *texture_record; wchar_t *skin_src = NULL, *skin_mesh = NULL, *skin_pack = NULL; ModelResolution models; ObjStats main_stats, arm_stats; MetadataInfo meta; LangRecord *langs = NULL; size_t lang_count = 0; const char *warnings[8]; size_t warning_count = 0; size_t animation_count = 0; bool have_controller = false, have_gui_fg = false, have_gui_bg = false, have_sounds = false; ControllerOutput *controller_outputs = NULL; size_t controller_output_count = 0; PlayerTextureOutput *player_textures = NULL, *sound_outputs = NULL, *function_outputs = NULL; size_t player_texture_count = 0, player_texture_cap = 0, sound_output_count = 0, sound_output_cap = 0, function_output_count = 0; char *default_texture_name = NULL; AnimationRecoveryResult animation_result; char *metadata_cstr = NULL; ExtraModelInfo *extra_model_infos = NULL; size_t extra_model_count = 0; NonPlayerGroup *non_player_groups = NULL; size_t non_player_group_count = 0; NonPlayerOutput *projectile_outputs = NULL, *vehicle_outputs = NULL; size_t projectile_count = 0, projectile_cap = 0, vehicle_count = 0, vehicle_cap = 0; char **copied_extra_models = NULL; size_t copied_extra_model_count = 0, copied_extra_model_cap = 0; SourceShaEntry *source_entries = NULL; size_t source_entry_count = 0; GeometryDescription main_geo_desc; bool have_main_geo_desc = false; int geometry_tex_w = 128, geometry_tex_h = 128; Stage2FullTailInfo stage2_full_tail; bool have_stage2_full_tail = false; char stage2_full_tail_error[256];
    if (argc != 2) { write_wide_streamf(stderr, L"usage: ysm-post-c <decoder-output-dir>\n"); return 1; }
    memset(&gui_fg_png, 0, sizeof(gui_fg_png));
    memset(&gui_bg_png, 0, sizeof(gui_bg_png));
    memset(&stage2_full, 0, sizeof(stage2_full));
    memset(&metadata_nul, 0, sizeof(metadata_nul));
    memset(&animation_result, 0, sizeof(animation_result));
    memset(&stage2_full_tail, 0, sizeof(stage2_full_tail));
    stage2_full_tail_error[0] = 0;
    root_dir = argv[1]; stage2_path = path_join(root_dir, L"stage2_stream.bin"); stage2_full_path = path_join(root_dir, L"stage2_full.bin"); metadata_path = path_join(root_dir, L"metadata.txt"); restored_dir = path_join(root_dir, L"restored"); pack_dir = path_join(root_dir, L"pack_recovered"); mesh_dir = path_join(restored_dir, L"meshes"); resources_dir = path_join(restored_dir, L"resources"); animations_dir = path_join(restored_dir, L"animations"); lang_dir = path_join(pack_dir, L"lang"); sounds_dir = path_join(pack_dir, L"sounds"); functions_dir = path_join(pack_dir, L"functions"); textures_dir = path_join(pack_dir, L"textures"); meshes_out_dir = path_join(pack_dir, L"meshes"); pack_animations_dir = path_join(pack_dir, L"animations"); controller_dir = path_join(pack_dir, L"controller"); models_dir = path_join(pack_dir, L"models"); extra_models_pack_dir = path_join(pack_dir, L"extra_models");
    ensure_dir(restored_dir); ensure_dir(mesh_dir); ensure_dir(resources_dir); ensure_dir(animations_dir); ensure_dir(pack_dir); ensure_dir(lang_dir); ensure_dir(sounds_dir); ensure_dir(functions_dir); ensure_dir(textures_dir); ensure_dir(meshes_out_dir); ensure_dir(pack_animations_dir); ensure_dir(controller_dir); ensure_dir(models_dir);
    stage2 = read_all_file(stage2_path); metadata_text = read_all_file(metadata_path);
    buffer_append(&metadata_nul, metadata_text.data, metadata_text.size);
    buffer_append_u8(&metadata_nul, 0);
    metadata_cstr = (char *)metadata_nul.data;
    collect_non_player_groups(metadata_cstr, &non_player_groups, &non_player_group_count);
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
    have_controller = recover_pack_controllers(stage2.data, stage2.size, metadata_cstr, pack_dir, &controller_outputs, &controller_output_count);
    extract_named_hash_resources(stage2.data, stage2.size, restored_dir, &resources, &resource_count, &resource_cap); if (resource_count == 0) extract_inline_raw_textures(stage2.data, stage2.size, restored_dir, &resources, &resource_count, &resource_cap); if (resource_count == 0) extract_inline_named_rgba_textures(stage2.data, stage2.size, restored_dir, &resources, &resource_count, &resource_cap);
    texture_record = pick_texture_resource(resources, resource_count);
    if (texture_record) {
        skin_src = build_rel_wpath(restored_dir, texture_record->rel_path); skin_mesh = path_join(mesh_dir, L"skin.png"); skin_pack = path_join(textures_dir, L"skin.png"); copy_file_w(skin_src, skin_mesh); copy_file_w(skin_src, skin_pack);
    } else {
        skin_mesh = path_join(mesh_dir, L"skin.png"); skin_pack = path_join(textures_dir, L"skin.png"); write_placeholder_png(skin_mesh, 128, 128); write_placeholder_png(skin_pack, 128, 128); warnings[warning_count++] = "No parseable PNG texture was found in stage2; a placeholder skin.png was synthesized.";
    }
    animation_count = recover_stage2_animations(stage2.data, stage2.size, metadata_cstr, animations_dir, &animation_result);
    resolve_main_arm_nodes(stage2.data, stage2.size, metadata_cstr, &models);
    {
        size_t main_hash_offset = models.main_hash_offset;
        size_t main_section_end = models.arm_hash_offset ? models.arm_hash_offset : stage2.size;
        if (main_hash_offset >= main_section_end) main_section_end = stage2.size;
        if (main_hash_offset < stage2.size && main_section_end <= stage2.size && main_hash_offset < main_section_end) {
            have_main_geo_desc = extract_geometry_description(stage2.data, main_hash_offset, main_section_end, &main_geo_desc);
        }
    }
    if (have_main_geo_desc) {
        geometry_tex_w = main_geo_desc.texture_width;
        geometry_tex_h = main_geo_desc.texture_height;
    } else if (!parse_png_size(skin_mesh, &geometry_tex_w, &geometry_tex_h)) {
        geometry_tex_w = 128;
        geometry_tex_h = 128;
    }
    maybe_graft_leg_chains(stage2.data, stage2.size, &models);
    {
        NodeChain *extra_chains = NULL;
        size_t chain_count = 0, i;
        ModelCandidate *detected_candidates = NULL;
        size_t detected_count = 0;
        wchar_t *extra_models_dir = path_join(restored_dir, L"extra_models");
        detect_model_ranges(stage2.data, stage2.size, &detected_candidates, &detected_count);
        resolve_extra_model_chains(stage2.data, stage2.size, models.main_nodes, models.main_count, models.arm_nodes, models.arm_count, &extra_chains, &chain_count);
        if (chain_count > 0) {
            extra_model_infos = (ExtraModelInfo *)xcalloc(chain_count, sizeof(ExtraModelInfo));
            ensure_dir(extra_models_dir);
            for (i = 0; i < chain_count; ++i) {
                char *base_slug = slugify_identifier_dup(extra_chains[i].nodes[0].name);
                char slug_buf[128];
                size_t j;
                wchar_t *obj_path, *mtl_path, *json_path;
                snprintf(slug_buf, sizeof(slug_buf), "%s", base_slug);
                for (j = 0; j < i; ++j) {
                    if (extra_model_infos[j].identifier && strcmp(extra_model_infos[j].identifier, slug_buf) == 0) {
                        size_t suffix = 2;
                        do {
                            bool conflict = false;
                            size_t k;
                            snprintf(slug_buf, sizeof(slug_buf), "%s_%zu", base_slug, suffix++);
                            for (k = 0; k < i; ++k) {
                                if (extra_model_infos[k].identifier && strcmp(extra_model_infos[k].identifier, slug_buf) == 0) {
                                    conflict = true;
                                    break;
                                }
                            }
                            if (!conflict) break;
                        } while (1);
                        break;
                    }
                }
                free(base_slug);
                extra_model_infos[extra_model_count].name = dup_str(extra_chains[i].nodes[0].name);
                extra_model_infos[extra_model_count].identifier = dup_str(slug_buf);
                extra_model_infos[extra_model_count].node_count = extra_chains[i].count;
                extra_model_infos[extra_model_count].node_scan_start = extra_chains[i].nodes[0].offset;
                for (j = 0; j < detected_count; ++j) {
                    if (detected_candidates[j].node_scan_start == extra_chains[i].nodes[0].offset) {
                        extra_model_infos[extra_model_count].hash_offset = detected_candidates[j].hash_offset;
                        copy_trunc(extra_model_infos[extra_model_count].hash_hex, sizeof(extra_model_infos[extra_model_count].hash_hex), detected_candidates[j].hash_hex);
                        break;
                    }
                }
                {
                    wchar_t *obj_name = utf8_to_wide(slug_buf), *json_name = utf8_to_wide(slug_buf);
                    size_t len;
                    len = wcslen(obj_name); obj_name = (wchar_t *)xrealloc(obj_name, (len + 5) * sizeof(wchar_t)); wcscat(obj_name, L".obj");
                    len = wcslen(json_name); json_name = (wchar_t *)xrealloc(json_name, (len + 6) * sizeof(wchar_t)); wcscat(json_name, L".json");
                    obj_path = path_join(extra_models_dir, obj_name);
                    json_path = path_join(extra_models_dir, json_name);
                    free(obj_name);
                    free(json_name);
                }
                mtl_path = dup_wstr(obj_path);
                {
                    char *mtl_name_utf8;
                    free(mtl_path);
                    mtl_path = replace_extension_w(obj_path, L".mtl");
                    write_mtl(mtl_path, "skin", "skin.png");
                    mtl_name_utf8 = wide_to_utf8(path_file_name_w(mtl_path));
                    extra_model_infos[extra_model_count].stats = write_obj(extra_chains[i].nodes, extra_chains[i].count, obj_path, mtl_name_utf8, "skin");
                    free(mtl_name_utf8);
                }
                write_geometry_json(extra_chains[i].nodes, extra_chains[i].count, json_path, extra_model_infos[extra_model_count].identifier, NULL, 128, 128);
                extra_model_infos[extra_model_count].obj_path = obj_path;
                extra_model_infos[extra_model_count].json_path = json_path;
                free(mtl_path);
                extra_model_count++;
            }
        }
        free(extra_models_dir);
        free_node_chains(extra_chains, chain_count);
        free(detected_candidates);
    }
    {
        wchar_t *main_obj = path_join(mesh_dir, L"player_main.obj"), *main_mtl = path_join(mesh_dir, L"player_main.mtl"), *arm_obj = path_join(mesh_dir, L"player_arm.obj"), *arm_mtl = path_join(mesh_dir, L"player_arm.mtl"), *main_json = path_join(restored_dir, L"main.json"), *arm_json = path_join(restored_dir, L"arm.json"), *restore_manifest = path_join(restored_dir, L"restore_manifest.json");
        write_mtl(main_mtl, "skin", "skin.png"); write_mtl(arm_mtl, "skin", "skin.png"); main_stats = write_obj(models.main_nodes, models.main_count, main_obj, "player_main.mtl", "skin"); arm_stats = write_obj(models.arm_nodes, models.arm_count, arm_obj, "player_arm.mtl", "skin"); write_geometry_json(models.main_nodes, models.main_count, main_json, "geometry.recovered_main", have_main_geo_desc ? &main_geo_desc : NULL, geometry_tex_w, geometry_tex_h); write_geometry_json(models.arm_nodes, models.arm_count, arm_json, "geometry.recovered_arm", NULL, geometry_tex_w, geometry_tex_h); write_restore_manifest(restore_manifest, stage2.size, resources, resource_count, &models, have_main_geo_desc ? &main_geo_desc : NULL, NULL, &main_stats, &arm_stats, extra_model_infos, extra_model_count); free(main_obj); free(main_mtl); free(arm_obj); free(arm_mtl); free(main_json); free(arm_json); free(restore_manifest);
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
    metadata_info_init(&meta); parse_outer_metadata_text(metadata_cstr, &meta);
    {
        wchar_t *meta_json = path_join(pack_dir, L"metadata.recovered.json"), *ysm_json = path_join(pack_dir, L"ysm.recovered.json"), *readme = path_join(pack_dir, L"BLOCKBENCH_IMPORT.txt"), *pack_manifest = path_join(pack_dir, L"pack_manifest.json"), *main_json_src = path_join(restored_dir, L"main.json"), *arm_json_src = path_join(restored_dir, L"arm.json"), *main_json_dst = path_join(pack_dir, L"main.json"), *arm_json_dst = path_join(pack_dir, L"arm.json"), *main_obj_src = path_join(mesh_dir, L"player_main.obj"), *main_obj_dst = path_join(meshes_out_dir, L"player_main.obj"), *main_mtl_src = path_join(mesh_dir, L"player_main.mtl"), *main_mtl_dst = path_join(meshes_out_dir, L"player_main.mtl"), *arm_obj_src = path_join(mesh_dir, L"player_arm.obj"), *arm_obj_dst = path_join(meshes_out_dir, L"player_arm.obj"), *arm_mtl_src = path_join(mesh_dir, L"player_arm.mtl"), *arm_mtl_dst = path_join(meshes_out_dir, L"player_arm.mtl"), *mesh_skin_dst = path_join(meshes_out_dir, L"skin.png"), *main_bb = path_join(pack_dir, L"main_mesh.bbmodel"), *arm_bb = path_join(pack_dir, L"arm_mesh.bbmodel"); size_t i; bool *used_extra_models = extra_model_count ? (bool *)xcalloc(extra_model_count, sizeof(bool)) : NULL;
        copy_file_w(main_json_src, main_json_dst); copy_file_w(arm_json_src, arm_json_dst); copy_file_w(main_obj_src, main_obj_dst); copy_file_w(main_mtl_src, main_mtl_dst); copy_file_w(arm_obj_src, arm_obj_dst); copy_file_w(arm_mtl_src, arm_mtl_dst); copy_file_w(skin_mesh, mesh_skin_dst);
        recover_player_texture_outputs(stage2.data, stage2.size, metadata_cstr, pack_dir, &player_textures, &player_texture_count);
        player_texture_cap = player_texture_count;
        recover_sound_outputs(stage2.data, stage2.size, metadata_cstr, pack_dir, &sound_outputs, &sound_output_count);
        sound_output_cap = sound_output_count;
        recover_function_outputs(stage2.data, stage2.size, metadata_cstr, pack_dir, &function_outputs, &function_output_count);
        if (sound_output_count > 0) have_sounds = true;
        for (i = 0; i < resource_count; ++i) {
            if (resources[i].rel_path && strstr(resources[i].rel_path, ".ogg")) {
                wchar_t *src = build_rel_wpath(restored_dir, resources[i].rel_path), *name = utf8_to_wide(resources[i].name), *dst = path_join(sounds_dir, name); size_t len; free(name); len = wcslen(dst); dst = (wchar_t *)xrealloc(dst, (len + 5) * sizeof(wchar_t)); wcscat(dst, L".ogg"); copy_file_w(src, dst); free(src); free(dst); have_sounds = true;
            } else if (resources[i].rel_path && strstr(resources[i].rel_path, ".png")) {
                wchar_t *src = build_rel_wpath(restored_dir, resources[i].rel_path), *slash = wcsrchr(src, L'\\'), *slash2 = wcsrchr(src, L'/'), *dst;
                if (slash2 && (!slash || slash2 > slash)) slash = slash2;
                dst = path_join(textures_dir, slash ? slash + 1 : src);
                copy_file_w(src, dst);
                free(src);
                free(dst);
            }
        }
        if (parse_source_sha256_entries(metadata_cstr, &source_entries, &source_entry_count)) {
            materialize_resource_sound_aliases(source_entries, source_entry_count, resources, resource_count, restored_dir, pack_dir, &sound_outputs, &sound_output_count, &sound_output_cap);
            materialize_resource_texture_aliases(source_entries, source_entry_count, resources, resource_count, restored_dir, pack_dir, &player_textures, &player_texture_count, &player_texture_cap);
            materialize_metadata_texture_aliases(source_entries, source_entry_count, pack_dir, &player_textures, &player_texture_count, &player_texture_cap);
            free(source_entries);
            source_entries = NULL;
            source_entry_count = 0;
        }
        if (sound_output_count > 0) have_sounds = true;
        if (player_texture_count > 0) {
            wchar_t *preferred_texture = build_rel_wpath(pack_dir, player_textures[0].relpath);
            size_t rel_len = strlen(player_textures[0].relpath ? player_textures[0].relpath : "");
            if (player_textures[0].relpath && rel_len >= 4 && strcmp(player_textures[0].relpath + rel_len - 4, ".png") == 0 && strcmp(player_textures[0].relpath, "textures/skin.png") != 0 && file_exists_w(preferred_texture)) {
                copy_file_w(preferred_texture, skin_pack);
                copy_file_w(preferred_texture, skin_mesh);
                copy_file_w(preferred_texture, mesh_skin_dst);
            }
            free(preferred_texture);
        }
        default_texture_name = derive_default_texture_name_dup(player_textures, player_texture_count, true);
        if (extra_model_count > 0) {
            ensure_dir(extra_models_pack_dir);
            for (i = 0; i < extra_model_count; ++i) {
                wchar_t *src_obj = extra_model_infos[i].obj_path;
                wchar_t *src_json = extra_model_infos[i].json_path;
                wchar_t *src_mtl = src_obj ? replace_extension_w(src_obj, L".mtl") : NULL;
                wchar_t *dst_obj = src_obj ? path_join(extra_models_pack_dir, path_file_name_w(src_obj)) : NULL;
                wchar_t *dst_json = src_json ? path_join(extra_models_pack_dir, path_file_name_w(src_json)) : NULL;
                wchar_t *dst_mtl = src_mtl ? path_join(extra_models_pack_dir, path_file_name_w(src_mtl)) : NULL;
                if (src_json && dst_json && file_exists_w(src_json)) {
                    char *name_utf8 = wide_to_utf8(path_file_name_w(dst_json));
                    char relbuf[512];
                    copy_file_w(src_json, dst_json);
                    snprintf(relbuf, sizeof(relbuf), "pack_recovered/extra_models/%s", name_utf8);
                    append_string_dup(&copied_extra_models, &copied_extra_model_count, &copied_extra_model_cap, relbuf);
                    free(name_utf8);
                }
                if (src_mtl && dst_mtl && file_exists_w(src_mtl)) {
                    char *name_utf8 = wide_to_utf8(path_file_name_w(dst_mtl));
                    char relbuf[512];
                    copy_file_w(src_mtl, dst_mtl);
                    snprintf(relbuf, sizeof(relbuf), "pack_recovered/extra_models/%s", name_utf8);
                    append_string_dup(&copied_extra_models, &copied_extra_model_count, &copied_extra_model_cap, relbuf);
                    free(name_utf8);
                }
                if (src_obj && dst_obj && file_exists_w(src_obj)) {
                    char *name_utf8 = wide_to_utf8(path_file_name_w(dst_obj));
                    char relbuf[512];
                    copy_file_w(src_obj, dst_obj);
                    snprintf(relbuf, sizeof(relbuf), "pack_recovered/extra_models/%s", name_utf8);
                    append_string_dup(&copied_extra_models, &copied_extra_model_count, &copied_extra_model_cap, relbuf);
                    free(name_utf8);
                }
                free(src_mtl);
                free(dst_obj);
                free(dst_json);
                free(dst_mtl);
            }
        }
        if (animation_count > 0) {
            for (i = 0; i < animation_result.section_count; ++i) {
                wchar_t *src_dir = utf8_to_wide(animation_result.sections[i].label);
                wchar_t *src_rel;
                char *dst_name_u8 = animation_output_filename_dup(animation_result.sections[i].label);
                wchar_t *dst_name = utf8_to_wide(dst_name_u8);
                wchar_t *src;
                if (animation_result.sections[i].parsed_count == 0) {
                    free(src_dir);
                    free(dst_name);
                    free(dst_name_u8);
                    continue;
                }
                src_rel = path_join(src_dir, L"bedrock.animation.json");
                free(src_dir);
                src = path_join(animations_dir, src_rel);
                free(src_rel);
                if (GetFileAttributesW(src) != INVALID_FILE_ATTRIBUTES) {
                    wchar_t *dst = path_join(pack_animations_dir, dst_name);
                    copy_file_w(src, dst);
                    free(dst);
                }
                free(dst_name);
                free(dst_name_u8);
                free(src);
            }
            {
                wchar_t *src = path_join(animations_dir, L"manifest.json");
                if (GetFileAttributesW(src) != INVALID_FILE_ATTRIBUTES) {
                    wchar_t *dst = path_join(pack_animations_dir, L"manifest.json");
                    copy_file_w(src, dst);
                    free(dst);
                }
                free(src);
            }
        }
        for (i = 0; i < non_player_group_count; ++i) {
            NonPlayerOutput item;
            const AnimationSectionInfo *anim_section = find_animation_section_for_group(&animation_result, non_player_groups[i].kind, non_player_groups[i].name);
            memset(&item, 0, sizeof(item));
            item.name = dup_str(non_player_groups[i].name);
            item.kind = non_player_groups[i].kind;
            if (anim_section) {
                char *anim_name = animation_output_filename_dup(anim_section->label);
                wchar_t *anim_name_w = utf8_to_wide(anim_name);
                wchar_t *anim_pack_path = path_join(pack_animations_dir, anim_name_w);
                if (file_exists_w(anim_pack_path)) {
                    char relbuf[512];
                    snprintf(relbuf, sizeof(relbuf), "animations/%s", anim_name);
                    item.animation_rel = dup_str(relbuf);
                }
                free(anim_name_w);
                free(anim_pack_path);
                free(anim_name);
            }
            if (non_player_groups[i].model_hash[0]) {
                ptrdiff_t extra_index = find_extra_model_by_hash(extra_model_infos, extra_model_count, non_player_groups[i].model_hash);
                char stem_buf[128];
                char relbuf[512];
                char mode_buf[64];
                size_t j;
                wchar_t *json_name, *dst_json;
                snprintf(stem_buf, sizeof(stem_buf), "%s", non_player_groups[i].name);
                for (j = 0; stem_buf[j]; ++j) {
                    unsigned char ch = (unsigned char)stem_buf[j];
                    if (!(isalnum(ch) || ch == '_' || ch == '.' || ch == '-')) stem_buf[j] = '_';
                }
                json_name = utf8_to_wide(stem_buf);
                json_name = (wchar_t *)xrealloc(json_name, (wcslen(json_name) + 6) * sizeof(wchar_t));
                wcscat(json_name, L".json");
                dst_json = path_join(models_dir, json_name);
                free(json_name);
                mode_buf[0] = 0;
                if (extra_index >= 0 && extra_model_infos[extra_index].json_path && file_exists_w(extra_model_infos[extra_index].json_path)) {
                    copy_file_w(extra_model_infos[extra_index].json_path, dst_json);
                    if (used_extra_models) used_extra_models[extra_index] = true;
                    copy_trunc(mode_buf, sizeof(mode_buf), "extra_model_hash");
                } else if (anim_section) {
                    wchar_t *raw_dir = utf8_to_wide(anim_section->label);
                    wchar_t *raw_rel = path_join(raw_dir, L"raw.json");
                    wchar_t *raw_path = path_join(animations_dir, raw_rel);
                    ptrdiff_t overlap_index = choose_extra_model_by_animation_overlap(raw_path, extra_model_infos, extra_model_count, used_extra_models);
                    if (overlap_index >= 0 && extra_model_infos[overlap_index].json_path && file_exists_w(extra_model_infos[overlap_index].json_path)) {
                        copy_file_w(extra_model_infos[overlap_index].json_path, dst_json);
                        if (used_extra_models) used_extra_models[overlap_index] = true;
                        copy_trunc(mode_buf, sizeof(mode_buf), "animation_bone_overlap");
                    }
                    free(raw_dir);
                    free(raw_rel);
                    free(raw_path);
                }
                if (!file_exists_w(dst_json) && recover_group_model_json(stage2.data, stage2.size, metadata_cstr, non_player_groups[i].model_hash, dst_json, stem_buf, mode_buf)) {
                    /* recovered directly from the declared metadata section */
                }
                if (file_exists_w(dst_json)) {
                    snprintf(relbuf, sizeof(relbuf), "models/%s.json", stem_buf);
                    item.model_rel = dup_str(relbuf);
                    copy_trunc(item.mode, sizeof(item.mode), mode_buf[0] ? mode_buf : "recovered");
                }
                free(dst_json);
            }
            if (item.model_rel || item.animation_rel || item.texture_rel) {
                if (item.kind == SHA_GROUP_PROJECTILE) append_non_player_output(&projectile_outputs, &projectile_count, &projectile_cap, &item);
                else append_non_player_output(&vehicle_outputs, &vehicle_count, &vehicle_cap, &item);
            } else {
                free(item.name);
                free(item.model_rel);
                free(item.animation_rel);
                free(item.texture_rel);
            }
        }
        write_bbmodel(models.main_nodes, models.main_count, skin_pack, main_bb, "main", "ysm_recovered_main_mesh");
        write_bbmodel(models.arm_nodes, models.arm_count, skin_pack, arm_bb, "arm", "ysm_recovered_arm_mesh");
        write_metadata_recovered(meta_json, &meta);
        write_pack_ysm_json(ysm_json, &meta, true, true, true, have_main_geo_desc ? &main_geo_desc : NULL, &animation_result, controller_outputs, controller_output_count, player_textures, player_texture_count, default_texture_name, have_gui_fg, have_gui_bg, projectile_outputs, projectile_count, vehicle_outputs, vehicle_count, have_sounds);
        write_text_file_utf8(readme, "Recovered Blockbench/YSM analysis bundle\r\n\r\n1. Preferred Blockbench import: open main_mesh.bbmodel for the most faithful editable mesh recovery.\r\n2. Recovered geometry JSON fallback: open main.json if you specifically need cube/bone JSON.\r\n3. Raw mesh fallback: import meshes/player_main.obj if you only want the closest mesh dump.\r\n4. Keep textures/skin.png available for JSON import, or meshes/player_main.mtl + meshes/skin.png for OBJ import.\r\n5. Recovered animations live under animations/*.animation.json.\r\n6. Recovered controllers live under controller/*.json.\r\n7. Recovered Molang functions live under functions/*.molang when present in stage2 metadata.\r\n8. main.json, arm.json, main_mesh.bbmodel, and ysm.recovered.json are synthesized recovery outputs, not exact originals.\r\n");
        warnings[warning_count++] = "Non-player projectile/vehicle pack outputs now reuse recovered extra models or direct metadata section recovery when available.";
        write_pack_manifest(pack_manifest, warnings, warning_count, true, true, animation_count > 0, controller_outputs, controller_output_count, have_gui_fg, have_gui_bg, langs, lang_count, sound_outputs, sound_output_count, function_outputs, function_output_count, projectile_outputs, projectile_count, vehicle_outputs, vehicle_count, copied_extra_models, copied_extra_model_count);
        free(used_extra_models);
        free(meta_json); free(ysm_json); free(readme); free(pack_manifest); free(main_json_src); free(arm_json_src); free(main_json_dst); free(arm_json_dst); free(main_obj_src); free(main_obj_dst); free(main_mtl_src); free(main_mtl_dst); free(arm_obj_src); free(arm_obj_dst); free(arm_mtl_src); free(arm_mtl_dst); free(mesh_skin_dst); free(main_bb); free(arm_bb);
    }
    write_wide_streamf(stdout, L"ok: restored=%ls pack=%ls resources=%zu animations=%zu controller=%d gui_fg=%d gui_bg=%d main_nodes=%zu arm_nodes=%zu\n", restored_dir, pack_dir, resource_count, animation_count, have_controller ? 1 : 0, have_gui_fg ? 1 : 0, have_gui_bg ? 1 : 0, models.main_count, models.arm_count);
    free(stage2_path); free(metadata_path); free(restored_dir); free(pack_dir); free(mesh_dir); free(resources_dir); free(animations_dir); free(lang_dir); free(sounds_dir); free(functions_dir); free(textures_dir); free(meshes_out_dir); free(pack_animations_dir); free(controller_dir); free(models_dir); free(extra_models_pack_dir); buffer_free(&stage2); buffer_free(&metadata_text); buffer_free(&metadata_nul); buffer_free(&gui_fg_png); buffer_free(&gui_bg_png); free_resources(resources, resource_count); free_nodes(models.main_nodes, models.main_count); free_nodes(models.arm_nodes, models.arm_count); free_langs(langs, lang_count); metadata_info_free(&meta); free_animation_recovery(&animation_result); free(skin_src); free(skin_mesh); free(skin_pack); free_extra_model_infos(extra_model_infos, extra_model_count); free_non_player_groups(non_player_groups, non_player_group_count); free_non_player_outputs(projectile_outputs, projectile_count); free_non_player_outputs(vehicle_outputs, vehicle_count); free_player_texture_outputs(player_textures, player_texture_count); free_player_texture_outputs(sound_outputs, sound_output_count); free_player_texture_outputs(function_outputs, function_output_count); free_controller_outputs(controller_outputs, controller_output_count); free(default_texture_name); free(source_entries); for (size_t i = 0; i < copied_extra_model_count; ++i) free(copied_extra_models[i]); free(copied_extra_models); return 0;
}
