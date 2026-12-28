/* SPDX-License-Identifier: MIT
 * Optional dynamic visual remix plugin adapter for saturnllr (MODE_3D).
 * Loads an external runtime visual plugin via RECOMP_REMIX_LIB using the
 * versioned recomp_remix_abi.h contract. When inactive, no work is performed.
 */
#include "saturn_remix.h"
#include "recomp_remix_abi.h"

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
typedef HMODULE SaturnRemixLib;
static SaturnRemixLib remix_dlopen(const char *path) { return LoadLibraryA(path); }
static void *remix_dlsym(SaturnRemixLib lib, const char *sym) { return (void *)GetProcAddress(lib, sym); }
static void remix_dlclose(SaturnRemixLib lib) { if (lib) FreeLibrary(lib); }
#else
#include <dlfcn.h>
typedef void *SaturnRemixLib;
static SaturnRemixLib remix_dlopen(const char *path) { return dlopen(path, RTLD_NOW | RTLD_LOCAL); }
static void *remix_dlsym(SaturnRemixLib lib, const char *sym) { return dlsym(lib, sym); }
static void remix_dlclose(SaturnRemixLib lib) { if (lib) dlclose(lib); }
#endif

enum {
    VDP1_CMD_BYTES = 32,
    VDP1_DRAW_END = 0x8000,
    VDP1_MESH_BIT = 0x0100,
    VDP1_VRAM_SIZE = 512 * 1024,
    VDP1_MAX_CMDS = VDP1_VRAM_SIZE / VDP1_CMD_BYTES
};

struct SaturnRemix {
    SaturnRemixLib lib;
    RrmxPluginV1 api;
    RrmxAbiContext *ctx;
    uint32_t *argb_buf;
    size_t argb_cap;
    RrmxAbiDrawCall3D draws[RRMX_ABI_MAX_DRAWS_3D];
    bool has_submit_3d;
};

static uint16_t read_be16(const uint8_t *p)
{
    return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

static int vdp1_coord(const uint8_t *cmd, unsigned off)
{
    int v = (int)(read_be16(cmd + off) & 0x1fffu);
    if (v & 0x1000)
        v -= 0x2000;
    return v;
}

static uint64_t fnv1a_init(void)
{
    return UINT64_C(0xcbf29ce484222325);
}

static uint64_t fnv1a_u32(uint64_t h, uint32_t v)
{
    for (unsigned i = 0; i < 4; ++i) {
        h ^= (uint8_t)(v >> (i * 8));
        h *= UINT64_C(0x100000001b3);
    }
    return h;
}

static uint64_t fnv1a_bytes(uint64_t h, const uint8_t *data, size_t len)
{
    for (size_t i = 0; i < len; ++i) {
        h ^= data[i];
        h *= UINT64_C(0x100000001b3);
    }
    return h;
}

static size_t collect_vdp1_draws(const SaturnMachine *machine, unsigned width, unsigned height,
                                 RrmxAbiDrawCall3D *out, size_t max_draws)
{
    size_t vram_bytes = 0;
    uint32_t cmd_off = 0;
    const uint8_t *vram = saturn_machine_vdp1_ram(machine, &vram_bytes, &cmd_off);
    if (!vram || vram_bytes < VDP1_CMD_BYTES)
        return 0;

    uint64_t visited_main[VDP1_MAX_CMDS / 64] = {0};
    uint64_t visited_call[VDP1_MAX_CMDS / 64] = {0};
    bool in_call = false;
    uint32_t return_addr = 0;
    uint32_t visited_return = UINT32_MAX;
    uint32_t addr = 0;

    int local_x = 0, local_y = 0;
    size_t count = 0;
    size_t poly_count = 0;
    const uint32_t addr_mask = (uint32_t)((vram_bytes - VDP1_CMD_BYTES) & ~(uint32_t)(VDP1_CMD_BYTES - 1));

    for (unsigned iter = 0; iter < 4096 && count < max_draws; ++iter) {
        if (addr + VDP1_CMD_BYTES > vram_bytes)
            break;
        const unsigned idx = addr / VDP1_CMD_BYTES;
        const uint64_t bit = UINT64_C(1) << (idx % 64);
        uint64_t *visited = visited_main;
        if (in_call) {
            if (return_addr != visited_return) {
                memset(visited_call, 0, sizeof(visited_call));
                visited_return = return_addr;
            }
            visited = visited_call;
        }
        if (visited[idx / 64] & bit)
            break;
        visited[idx / 64] |= bit;

        const uint8_t *cmd = vram + addr;
        const uint16_t ctrl = read_be16(cmd);
        if (ctrl & VDP1_DRAW_END)
            break;

        const unsigned jump = (ctrl >> 12) & 7u;
        const unsigned type = ctrl & 15u;
        if (!(jump & 4u)) {
            if (type == 10u) {
                local_x = vdp1_coord(cmd, 0x0c);
                local_y = vdp1_coord(cmd, 0x0e);
            } else if (type <= 6u && type != 3u) {
                int xs[4], ys[4];
                unsigned npts = 4;
                if (type == 0u) {
                    const uint16_t sz = read_be16(cmd + 0x0a);
                    const int sw = (int)(((sz >> 8) & 63u) * 8u);
                    const int sh = (int)(sz & 255u);
                    xs[0] = vdp1_coord(cmd, 0x0c) + local_x;
                    ys[0] = vdp1_coord(cmd, 0x0e) + local_y;
                    xs[1] = xs[0] + sw - 1;
                    ys[1] = ys[0];
                    xs[2] = xs[0] + sw - 1;
                    ys[2] = ys[0] + sh - 1;
                    xs[3] = xs[0];
                    ys[3] = ys[0] + sh - 1;
                } else if (type == 1u) {
                    const uint16_t sz = read_be16(cmd + 0x0a);
                    const int sw = (int)(((sz >> 8) & 63u) * 8u);
                    const int sh = (int)(sz & 255u);
                    const unsigned zp = (ctrl >> 8) & 15u;
                    const int ax = vdp1_coord(cmd, 0x0c) + local_x;
                    const int ay = vdp1_coord(cmd, 0x0e) + local_y;
                    int x0 = ax, y0 = ay, x1 = ax + sw - 1, y1 = ay + sh - 1;
                    if (zp == 0u) {
                        x1 = vdp1_coord(cmd, 0x14) + local_x;
                        y1 = vdp1_coord(cmd, 0x16) + local_y;
                    } else {
                        const int dw = vdp1_coord(cmd, 0x10);
                        const int dh = vdp1_coord(cmd, 0x12);
                        const int hx = (zp & 3u) == 2u ? dw / 2 : ((zp & 3u) == 3u ? dw : 0);
                        const int hy = ((zp >> 2) & 3u) == 2u ? dh / 2 : (((zp >> 2) & 3u) == 3u ? dh : 0);
                        x0 = ax - hx;
                        y0 = ay - hy;
                        x1 = x0 + dw;
                        y1 = y0 + dh;
                    }
                    xs[0] = x0; ys[0] = y0;
                    xs[1] = x1; ys[1] = y0;
                    xs[2] = x1; ys[2] = y1;
                    xs[3] = x0; ys[3] = y1;
                } else if (type == 6u) {
                    npts = 2;
                    xs[0] = vdp1_coord(cmd, 0x0c) + local_x;
                    ys[0] = vdp1_coord(cmd, 0x0e) + local_y;
                    xs[1] = vdp1_coord(cmd, 0x10) + local_x;
                    ys[1] = vdp1_coord(cmd, 0x12) + local_y;
                } else {
                    for (unsigned p = 0; p < 4; ++p) {
                        xs[p] = vdp1_coord(cmd, 0x0c + 4u * p) + local_x;
                        ys[p] = vdp1_coord(cmd, 0x0e + 4u * p) + local_y;
                    }
                }

                int min_x = xs[0], max_x = xs[0], min_y = ys[0], max_y = ys[0];
                for (unsigned p = 1; p < npts; ++p) {
                    if (xs[p] < min_x) min_x = xs[p];
                    if (xs[p] > max_x) max_x = xs[p];
                    if (ys[p] < min_y) min_y = ys[p];
                    if (ys[p] > max_y) max_y = ys[p];
                }
                if (max_x >= 0 && max_y >= 0 && min_x < (int)width && min_y < (int)height) {
                    if (min_x < 0) min_x = 0;
                    if (min_y < 0) min_y = 0;
                    if (max_x >= (int)width) max_x = (int)width - 1;
                    if (max_y >= (int)height) max_y = (int)height - 1;
                    const int bw = max_x - min_x + 1;
                    const int bh = max_y - min_y + 1;
                    if (bw > 0 && bh > 0) {
                        const uint16_t mode = read_be16(cmd + 4);
                        const uint16_t color = read_be16(cmd + 6);
                        const uint32_t char_addr = (uint32_t)read_be16(cmd + 8) * 8u;
                        const uint16_t char_size = read_be16(cmd + 10);

                        uint64_t tex_hash = 0;
                        if (type < 3u && char_addr < vram_bytes) {
                            tex_hash = fnv1a_init();
                            tex_hash = fnv1a_u32(tex_hash, char_addr);
                            tex_hash = fnv1a_u32(tex_hash, char_size);
                            tex_hash = fnv1a_u32(tex_hash, (uint32_t)(mode & 0x38u));
                            tex_hash = fnv1a_u32(tex_hash, color);
                            const size_t avail = vram_bytes - char_addr;
                            const size_t sample = avail < 64u ? avail : 64u;
                            tex_hash = fnv1a_bytes(tex_hash, vram + char_addr, sample);
                        }

                        uint64_t mesh_hash = fnv1a_init();
                        mesh_hash = fnv1a_u32(mesh_hash, type);
                        mesh_hash = fnv1a_u32(mesh_hash, mode);
                        mesh_hash = fnv1a_u32(mesh_hash, color);
                        mesh_hash = fnv1a_u32(mesh_hash, (uint32_t)((bw & ~3) << 16 | (bh & ~3)));

                        uint32_t flags = RRMX_3D_DRAW_NONE;
                        if ((mode & 7u) == 3u || (mode & VDP1_MESH_BIT))
                            flags |= RRMX_3D_DRAW_TRANSLUCENT;
                        if (type == 2u || type == 4u)
                            ++poly_count;

                        RrmxAbiDrawCall3D *dr = &out[count++];
                        memset(dr, 0, sizeof(*dr));
                        dr->struct_size = (uint32_t)sizeof(*dr);
                        dr->mesh_hash64 = mesh_hash;
                        dr->texture_hash64 = tex_hash;
                        dr->flags = flags;
                        dr->bbox_x = (int16_t)min_x;
                        dr->bbox_y = (int16_t)min_y;
                        dr->bbox_w = (int16_t)bw;
                        dr->bbox_h = (int16_t)bh;
                        /* Temporarily tag normal/scaled sprites via world_pos[2] for HUD pass. */
                        dr->world_pos[0] = (float)(min_x + max_x) * 0.5f;
                        dr->world_pos[1] = (float)(min_y + max_y) * 0.5f;
                        dr->world_pos[2] = (type <= 1u) ? 1.0f : 0.0f;
                    }
                }
            }
        }

        uint32_t next = (addr + VDP1_CMD_BYTES) & addr_mask;
        switch (jump & 3u) {
        case 0u: break;
        case 2u:
            if (in_call)
                return count;
            in_call = true;
            return_addr = next;
            /* fall through */
        case 1u:
            next = ((uint32_t)read_be16(cmd + 2) * 8u) & addr_mask;
            break;
        case 3u:
            if (in_call) {
                next = return_addr;
                in_call = false;
            }
            break;
        }
        addr = next;
    }

    /* Assign painter's-order depth hints (Saturn VDP1 draws far-to-near). */
    const float inv_count = count > 1 ? 1.0f / (float)(count - 1) : 1.0f;
    const float inv_h = height > 1 ? 1.0f / (float)(height - 1) : 1.0f;
    for (size_t i = 0; i < count; ++i) {
        RrmxAbiDrawCall3D *dr = &out[i];
        const bool is_2d_sprite = dr->world_pos[2] > 0.5f;
        const float cy_norm = dr->world_pos[1] * inv_h;
        const bool edge_band = (dr->bbox_y + dr->bbox_h <= (int)(height / 5)) ||
                               (dr->bbox_y >= (int)(height * 4 / 5));
        const bool small_hud = dr->bbox_w <= (int)(width / 2) && dr->bbox_h <= (int)(height / 4);
        if (poly_count >= 16 && is_2d_sprite && edge_band && small_hud && i > (count * 2) / 3) {
            dr->flags |= RRMX_3D_DRAW_HUD;
            dr->depth_min = 0.01f;
            dr->depth_max = 0.01f;
        } else {
            const float painter = (float)i * inv_count;
            float d = 0.92f - 0.72f * painter;
            d = d * 0.75f + (0.92f - 0.65f * cy_norm) * 0.25f;
            if (d < 0.06f) d = 0.06f;
            if (d > 0.96f) d = 0.96f;
            dr->depth_min = d;
            dr->depth_max = d;
        }
        dr->world_pos[2] = dr->depth_min;
    }

    return count;
}

SaturnRemix *saturn_remix_create(const char *game_id, const char *display_name)
{
    const char *lib_path = getenv("RECOMP_REMIX_LIB");
    if (!lib_path || !lib_path[0])
        return NULL;

    SaturnRemixLib lib = remix_dlopen(lib_path);
    if (!lib) {
        fprintf(stderr, "[saturn-remix] Failed to load plugin '%s'\n", lib_path);
        return NULL;
    }

    RrmxAbiGetV1Fn get_v1 = (RrmxAbiGetV1Fn)remix_dlsym(lib, RRMX_ABI_ENTRYPOINT_NAME);
    if (!get_v1) {
        fprintf(stderr, "[saturn-remix] Missing entrypoint '%s' in '%s'\n",
                RRMX_ABI_ENTRYPOINT_NAME, lib_path);
        remix_dlclose(lib);
        return NULL;
    }

    RrmxPluginV1 api;
    memset(&api, 0, sizeof(api));
    api.struct_size = (uint32_t)sizeof(api);
    if (!get_v1(&api) || api.abi_version != RRMX_ABI_VERSION ||
        api.struct_size < RRMX_PLUGIN_V1_MIN_SIZE ||
        !api.create_from_env || !api.destroy || !api.on_frame_argb) {
        fprintf(stderr, "[saturn-remix] Incompatible plugin ABI in '%s'\n", lib_path);
        remix_dlclose(lib);
        return NULL;
    }

    const bool supports_3d = (api.supported_modes & RRMX_ABI_MODE_3D) != 0u;
    const char *env_game = getenv("SATURN_REMIX_GAME_ID");
    const char *cfg_path = getenv("RECOMP_REMIX_CONFIG");

    RrmxAbiConfig cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.struct_size = (uint32_t)sizeof(cfg);
    cfg.abi_version = RRMX_ABI_VERSION;
    cfg.mode = supports_3d ? RRMX_ABI_MODE_3D : RRMX_ABI_MODE_2D;
    cfg.engine = "saturnllr";
    cfg.platform = "saturn";
    cfg.game_id = (env_game && env_game[0]) ? env_game : (game_id && game_id[0] ? game_id : "saturn-title");
    cfg.display_name = (display_name && display_name[0]) ? display_name : "Sega Saturn";
    cfg.config_path = (cfg_path && cfg_path[0]) ? cfg_path : NULL;
    cfg.allow_dev_control = false;

    RrmxAbiContext *ctx = api.create_from_env(&cfg);
    if (!ctx) {
        fprintf(stderr, "[saturn-remix] Plugin create_from_env returned NULL\n");
        remix_dlclose(lib);
        return NULL;
    }

    SaturnRemix *remix = calloc(1, sizeof(*remix));
    if (!remix) {
        api.destroy(ctx);
        remix_dlclose(lib);
        return NULL;
    }

    remix->lib = lib;
    remix->api = api;
    remix->ctx = ctx;
    remix->has_submit_3d = supports_3d &&
        api.struct_size >= (offsetof(RrmxPluginV1, submit_frame_3d) + sizeof(api.submit_frame_3d)) &&
        api.submit_frame_3d != NULL;
    return remix;
}

void saturn_remix_destroy(SaturnRemix *remix)
{
    if (!remix)
        return;
    if (remix->ctx && remix->api.destroy)
        remix->api.destroy(remix->ctx);
    remix_dlclose(remix->lib);
    free(remix->argb_buf);
    free(remix);
}

bool saturn_remix_is_active(const SaturnRemix *remix)
{
    return remix != NULL && remix->ctx != NULL;
}

bool saturn_remix_process_frame(SaturnRemix *remix, const SaturnMachine *machine,
                                const uint8_t *rgb24, unsigned width, unsigned height,
                                SaturnRemixFrame *out)
{
    if (!remix || !remix->ctx || !rgb24 || !width || !height || !out)
        return false;

    const size_t pixels = (size_t)width * (size_t)height;
    if (pixels > remix->argb_cap) {
        uint32_t *nb = realloc(remix->argb_buf, pixels * sizeof(*nb));
        if (!nb)
            return false;
        remix->argb_buf = nb;
        remix->argb_cap = pixels;
    }

    for (size_t i = 0; i < pixels; ++i) {
        remix->argb_buf[i] = UINT32_C(0xff000000) |
                             ((uint32_t)rgb24[i * 3 + 0] << 16) |
                             ((uint32_t)rgb24[i * 3 + 1] << 8) |
                             (uint32_t)rgb24[i * 3 + 2];
    }

    if (remix->api.poll) {
        bool paused = false;
        remix->api.poll(remix->ctx, &paused);
    }

    if (remix->has_submit_3d && machine) {
        const size_t draw_count = collect_vdp1_draws(machine, width, height,
                                                     remix->draws, RRMX_ABI_MAX_DRAWS_3D);
        RrmxAbiFrame3D frame3d;
        memset(&frame3d, 0, sizeof(frame3d));
        frame3d.struct_size = (uint32_t)sizeof(frame3d);
        frame3d.width = (int)width;
        frame3d.height = (int)height;
        frame3d.draws = draw_count ? remix->draws : NULL;
        frame3d.draw_count = draw_count;
        frame3d.draw_stride_bytes = (uint32_t)sizeof(RrmxAbiDrawCall3D);
        remix->api.submit_frame_3d(remix->ctx, &frame3d);
    }

    const bool applied = remix->api.on_frame_argb(remix->ctx, remix->argb_buf,
                                                  width, (int)width, (int)height);
    if (remix->api.get_hd_frame_argb) {
        const uint32_t *hd_pixels = NULL;
        int hd_w = 0, hd_h = 0, hd_scale = 1;
        if (remix->api.get_hd_frame_argb(remix->ctx, &hd_pixels, &hd_w, &hd_h, &hd_scale) &&
            hd_pixels && hd_w > 0 && hd_h > 0) {
            out->argb = hd_pixels;
            out->width = (unsigned)hd_w;
            out->height = (unsigned)hd_h;
            out->scale = hd_scale;
            return true;
        }
    }

    if (applied) {
        out->argb = remix->argb_buf;
        out->width = width;
        out->height = height;
        out->scale = 1;
        return true;
    }
    return false;
}
