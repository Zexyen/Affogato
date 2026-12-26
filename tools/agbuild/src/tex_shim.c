/* `agbuild textures`' way into runtime/tex_decode.c: one packaged 2D texture as its BNTX header describes it.
 * layout: the first layout word (byte 0 block height, byte 1 block width), read as nvn_gl.c tex_lay reads the builder's. */
#include <stdint.h>
#include <stdlib.h>
#include "tex_decode.h"
static int lay_of(TexLayout *L, int fmt, int w, int h, int mips, int layout, int *levels) {
    int b0 = layout & 255, b1 = layout >> 8 & 255, maxdim = w > h ? w : h, maxl = 1;
    if (w <= 0 || h <= 0 || mips <= 0 || tex_layout(L, TEX_TARGET_2D, fmt, w, h, 1, mips, 0, 0, b0 <= 5 ? b0 : -1, b1)) return -1;
    while ((maxdim >> maxl) > 0) maxl++;               /* nvn_front_tex_levels */
    *levels = mips > maxl ? maxl : mips;
    if (*levels > L->levels) *levels = L->levels;
    return L->layers == 1 ? 0 : -1;
}
/* Bytes of the texture in the file (what the runtime hashes), its level count and the size of its BC7 form; -1: not one we convert. */
long long tx_info(int fmt, int w, int h, int mips, int layout, int *levels, long long *bc7_size) {
    TexLayout L;
    if (lay_of(&L, fmt, w, h, mips, layout, levels)) return -1;
    *bc7_size = 0;
    for (int l = 0; l < *levels; l++) *bc7_size += (long long)((L.lvl_w[l] + 3) / 4) * ((L.lvl_h[l] + 3) / 4) * 16;
    return (long long)L.data_size;
}
/* src: tx_info's bytes. out: tx_info's bc7_size bytes, level after level, as nvn_front_tex_read takes them. 0 = done. */
int tx_bc7(int fmt, int w, int h, int mips, int layout, const uint8_t *src, uint8_t *out) {
    TexLayout L;
    int levels;
    if (lay_of(&L, fmt, w, h, mips, layout, &levels)) return -1;
    for (int l = 0; l < levels; l++) {
        size_t lin = L.lvl_linear_size[l], rgba = (size_t)L.lvl_w[l] * L.lvl_h[l] * 4;
        uint8_t *tmp = malloc(lin + rgba);
        if (!tmp) return -1;
        tex_deswizzle_level(&L, l, tex_level_ptr(&L, src, l, 0), tmp);
        tex_decode_rgba8(fmt, tmp, L.lvl_w[l], L.lvl_h[l], tmp + lin);
        tex_encode_bc7(tmp + lin, L.lvl_w[l], L.lvl_h[l], out);
        out += (size_t)((L.lvl_w[l] + 3) / 4) * ((L.lvl_h[l] + 3) / 4) * 16;
        free(tmp);
    }
    return 0;
}

/* The same for a game's own `textures` hook, for any target and format: the texture's layout, one level's size, one level of one
 * layer as RGBA8 (tmp: tx_level's lin bytes). */
static int any_lay(TexLayout *L, int target, int fmt, int w, int h, int d, int mips, int layout) {
    int b0 = layout & 255, b1 = layout >> 8 & 255;
    return tex_layout(L, target, fmt, w, h, d, mips, 0, 0, b0 <= 5 ? b0 : -1, b1);
}
long long tx_any_info(int target, int fmt, int w, int h, int d, int mips, int layout, int *levels, int *layers) {
    TexLayout L;
    if (any_lay(&L, target, fmt, w, h, d, mips, layout)) return -1;
    *levels = L.levels; *layers = L.layers;
    return (long long)L.data_size;
}
void tx_any_level(int target, int fmt, int w, int h, int d, int mips, int layout, int level, int *lw, int *lh, long long *lin) {
    TexLayout L;
    any_lay(&L, target, fmt, w, h, d, mips, layout);
    *lw = L.lvl_w[level]; *lh = L.lvl_h[level]; *lin = (long long)L.lvl_linear_size[level];
}
int tx_any_decode(int target, int fmt, int w, int h, int d, int mips, int layout, const uint8_t *src, int level, int layer, uint8_t *tmp, uint8_t *rgba) {
    TexLayout L;
    any_lay(&L, target, fmt, w, h, d, mips, layout);
    tex_deswizzle_level(&L, level, tex_level_ptr(&L, src, level, layer), tmp);
    return tex_decode_rgba8(fmt, tmp, L.lvl_w[level], L.lvl_h[level], rgba);
}
