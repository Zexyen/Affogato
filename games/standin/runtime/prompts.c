/* Dynamic in-game button prompt icon hooks (runtime/prompts.h).
 * This is the stand-in: it recognizes no game textures and leaves every upload untouched.
 * A game overrides this file in games/<name>/runtime/prompts.c to identify its unmodified
 * prompt atlases and patch their linear RGBA8 buffers in-place before GPU upload. */
#include "prompts.h"

uint64_t prompts_state_key(int atlas_id) { (void)atlas_id; return 0; }

int prompts_identify(int nvn_format, int w, int h, int levels, int layers, size_t data_size, const uint8_t *swizzled) {
    (void)nvn_format; (void)w; (void)h; (void)levels; (void)layers; (void)data_size; (void)swizzled;
    return 0;
}

int prompts_needs_rgba_patch(int atlas_id) { (void)atlas_id; return 0; }

void prompts_patch(int atlas_id, uint8_t *linear_rgba, int w, int h, int nvn_format) {
    (void)atlas_id; (void)linear_rgba; (void)w; (void)h; (void)nvn_format;
}
