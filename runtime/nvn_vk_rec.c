/* [witchtime] issue 257 (AG_VK_REC=1; on by default with AMD's RADV driver, opt-in elsewhere until tested on other drivers):
 * a second thread records the per-draw Vulkan commands. A quarter of the render thread's time in a ride is the driver's,
 * most of it in the draw calls and the binds before them. With this on, those calls (the "hot" ones below) are written into
 * a queue and a recording thread makes them, in order, while the render thread prepares the next draw. Every other
 * command-buffer call first waits until the queue is empty (rc_flush) and is then made by the calling thread itself: Vulkan
 * asks only that one thread at a time records into the buffers of a pool. Code that hands the command buffer to someone else
 * (DLSS, FSR 4, frame generation) calls rc_flush too. Measured in docs/STATUS.md. Included by nvn_vk_draw.c after its function pointers. */
enum {
    RC_WRAP, RC_G1, RC_G2, RC_PIPE, RC_VIN, RC_VB, RC_PUSH, RC_SETS, RC_PC, RC_IB,
    RC_DRAW, RC_DRAWX, RC_IND, RC_INDX, RC_INDC, RC_INDXC, RC_VP, RC_SC,
    RC_POLY, RC_LW, RC_DBND, RC_DBIAS, RC_BC, RC_SOP, RC_CBE, RC_CBEQ, RC_CBADV, RC_CWM, RC_SMASK, RC_UPDT,
    RC_BQUERY, RC_EQUERY, RC_BEGINR, RC_ENDR, RC_BARRIER, RC_CLRA,
    RC_DISPATCH, RC_COPY_BUF, RC_UPD_BUF, RC_COPY_B2I, RC_COPY_I2B, RC_COPY_IMG, RC_BLIT_IMG,
    RC_CLR_COL, RC_CLR_DS, RC_RESOLVE_IMG, RC_WR_TS, RC_RST_QP,
    RC_SLOT_BEGIN, RC_SLOT_SETS, RC_FORGET, RC_IB_SH, RC_DRAW_PACK
};
/* Shared POD types for dynamic state & descriptor templates (used by both nvn_vk_draw.c and DrawPacket offload). */
typedef struct { VkViewport vp; VkRect2D sc; float lw, bias[3], blendc[4]; uint32_t scm[2], swm[2], sref[2], cull, ff, dte, dwe, dop, ste, sop[2][4], dbe, rd, dbt; float dbr[2]; } DynSh;
typedef struct { VkBool32 en[8]; VkColorBlendEquationEXT eq[8]; VkColorComponentFlags wm[8]; uint32_t poly, a2c, smask, samples, dclamp; uint8_t adv[8][2]; } DynSh3;
typedef struct { VkPipelineLayout layout; uint32_t pc[5]; int ok; } DshPc;
typedef struct { VkBuffer buf; VkDeviceSize off, size; int zero; } BufRef;
typedef struct { VkSampler smp; VkImageView view; VkImageLayout layout; } DTex;
_Static_assert(sizeof(DshPc) == 32, "DshPc ABI");
_Static_assert(sizeof(BufRef) == 32 && _Alignof(BufRef) <= 8, "BufRef ABI");
_Static_assert(sizeof(DTex) == 24 && _Alignof(DTex) <= 8, "DTex ABI");
_Static_assert(_Alignof(DynSh) <= 8 && _Alignof(DynSh3) <= 8, "DynSh ABI");
enum {
    RCDP_PIPE = 1u << 0,
    RCDP_DYN  = 1u << 1,
    RCDP_DYN3 = 1u << 2,
    RCDP_VI   = 1u << 3,
    RCDP_VB   = 1u << 4,
    RCDP_SET0 = 1u << 5,
    RCDP_SET1 = 1u << 6,
    RCDP_PC   = 1u << 7,
    RCDP_DRAW = 1u << 8,
    RCDP_DRAW_IDX = 1u << 9,
};
typedef struct {
    VkBuffer ib_buf;
    VkDeviceSize ib_off;
    uint32_t count, inst, first, base_vertex, first_inst, it;
} RcDrawTail;
_Static_assert(sizeof(RcDrawTail) == 40 && _Alignof(RcDrawTail) <= 8, "RcDrawTail ABI");
typedef struct {
    uint32_t flags, vtopo, rst, vi_ver, vi_pres;
    uint16_t vnb, vna, nbuf, ndtex;
    uint8_t nsv, pad[3];
    VkPipeline pipe;
    VkPipelineLayout layout;
    VkDescriptorUpdateTemplate ut0, ut1;
    VkDescriptorSetLayout dl1;
    uint64_t tbind_key;
    const void *sv[4];
    uint32_t pc[5], pad2;
} RcDrawPack;
_Static_assert(sizeof(RcDrawPack) % 8 == 0 && _Alignof(RcDrawPack) <= 8, "RcDrawPack ABI");
typedef struct {
    VkDescriptorSet *buf_sets, *tex_sets;
    uint32_t buf_cap, tex_cap, buf_used, tex_used;
    uint8_t dsh_en, has_db, has_dc, has_a2c, has_vids, max_col, pad[2];
} RcSlotCfg;
_Static_assert(sizeof(RcSlotCfg) % 8 == 0 && _Alignof(RcSlotCfg) <= 8, "RcSlotCfg ABI");
#define RC_BYTES (8u << 20)
_Static_assert(sizeof(VkCommandBuffer) == 8 && sizeof(VkDescriptorSet) == 8 &&
               sizeof(VkDescriptorUpdateTemplate) == 8 && sizeof(VkDevice) == 8 &&
               sizeof(VkQueryPool) == 8 && sizeof(VkQueryControlFlags) == 4 &&
               sizeof(VkBuffer) == 8 && sizeof(VkImage) == 8 && sizeof(VkDeviceSize) == 8, "rc Vulkan handle ABI");
typedef struct { uint32_t op, len; } RcHdr;
_Static_assert(sizeof(RcHdr) == 8, "rc header ABI");
#define RC_ARRAY_ABI(T) _Static_assert(sizeof(T) % 8 == 0 && _Alignof(T) <= 8, #T " rc ABI")
#define RC_ARRAY4_ABI(T) _Static_assert(_Alignof(T) <= 8, #T " rc align ABI")
RC_ARRAY_ABI(VkRenderingAttachmentInfo);
RC_ARRAY_ABI(VkMemoryBarrier);
RC_ARRAY_ABI(VkBufferMemoryBarrier);
RC_ARRAY_ABI(VkImageMemoryBarrier);
RC_ARRAY_ABI(VkClearAttachment);
RC_ARRAY_ABI(VkClearRect);
RC_ARRAY_ABI(VkBufferCopy);
RC_ARRAY_ABI(VkBufferImageCopy);
RC_ARRAY4_ABI(VkImageCopy);
RC_ARRAY4_ABI(VkImageBlit);
RC_ARRAY4_ABI(VkImageResolve);
RC_ARRAY4_ABI(VkImageSubresourceRange);
RC_ARRAY4_ABI(VkClearColorValue);
RC_ARRAY4_ABI(VkClearDepthStencilValue);
#undef RC_ARRAY_ABI
#undef RC_ARRAY4_ABI
typedef struct {
    VkRenderingFlags flags;
    VkRect2D renderArea;
    uint32_t layerCount, viewMask, colorCount, hasDS, pad;
} RcBeginR;
_Static_assert(sizeof(RcBeginR) == 40 && _Alignof(RcBeginR) <= 8, "RcBeginR ABI");
typedef void (VKAPI_PTR *RcG1)(VkCommandBuffer, uint32_t);
typedef void (VKAPI_PTR *RcG2)(VkCommandBuffer, uint32_t, uint32_t);
static uint8_t *g_rc_buf;
/* Byte counts that only grow. Each side's words are on a cache line of their own: the writer hands entries over in small
 * batches (rc_pub_draw / rc_pub), and the recording thread updates `tail` in batches or on drain, so lines seldom bounce. */
static struct {
    _Alignas(64) uint64_t head;                             /* written and handed over */
    _Alignas(64) uint64_t tail;                             /* made by the recording thread */
    _Alignas(64) int asleep;                                /* the recording thread waits for g_rc_wake */
    _Alignas(64) uint64_t wr, pub, tail_seen;               /* writer-private: written, published, last tail observed */
    uint32_t draws;                                         /* writer-private draws queued since last publish */
    LONG64 n, flushes, waits, wait_ticks;                   /* entries; flushes; flushes that found the queue not empty; wait QPC ticks */
} g_rq;
#define g_rc_n g_rq.n
#define g_rc_flushes g_rq.flushes
#define g_rc_waits g_rq.waits
#define g_rc_wait_ticks g_rq.wait_ticks
static int g_rc_on = -1, g_rc_default, g_rc_dp_on = -1; /* g_rc_default: RADV; g_rc_dp_on: AG_VK_DRAWPACK */
static HANDLE g_rc_wake, g_rc_thr;
static volatile int g_rc_stop;
/* Worker-owned graphics state shadow, descriptor-set consumption, and per-slot texture-set cache.
 * Touched ONLY by rc_thread while entries are in flight; render thread touches it ONLY after rc_flush(). */
static struct {
    DynSh dsh;
    DynSh3 dsh3;
    DshPc pc;
    int dsh_ok, dsh3_ok, topo, rst;
    int vi_ok, vb_ok, ib_ok;
    uint32_t vi_ver, vi_pres, vnb;
    VkBuffer vb[17], ib;
    VkDeviceSize vo[17], iboff;
    VkIndexType it;
    VkDescriptorSet bset;
    VkDescriptorUpdateTemplate bset_ut;
    VkPipelineLayout bset_lay;
    int bset_n;
    BufRef bset_bufs[40];
    VkDescriptorSet tset;
    VkPipelineLayout tset_lay;
    VkDescriptorSetLayout tset_dl;
    int tset_n, tset_nsv;
    const void *tset_sv[4];
    DTex tset_list[64];
    uint32_t tset_gen;
    int tset_used, tset_list_used;
    struct { uint64_t key; VkDescriptorSet set; VkDescriptorUpdateTemplate ut1; uint32_t gen; VkDescriptorSetLayout dl; int n, off; } tset_tab[4096];
    DTex tset_pool[32768];
    VkDescriptorSet *buf_sets, *tex_sets;
    uint32_t buf_used, buf_cap, tex_used, tex_cap;
    uint8_t dsh_en, has_db, has_dc, has_a2c, has_vids, max_col;
    LONG64 sent, kept, sets_reused, tset_collisions;
} g_rc_sh;
/* Producer-private trackers (reset on rc_flush / rc_Forget / rc_SlotBegin). */
static int g_rc_vi_ok, g_rc_need_dyn;
static uint32_t g_rc_vi_ver, g_rc_vi_pres;
static void rc_sh_forget(void) {
    g_rc_sh.dsh_ok = g_rc_sh.dsh3_ok = 0; g_rc_sh.topo = g_rc_sh.rst = -1;
    g_rc_sh.vi_ok = g_rc_sh.vb_ok = g_rc_sh.ib_ok = 0;
    g_rc_sh.pc.ok = 0; g_rc_sh.pc.layout = VK_NULL_HANDLE;
    g_rc_sh.tset = VK_NULL_HANDLE; g_rc_sh.tset_lay = VK_NULL_HANDLE; g_rc_sh.tset_dl = VK_NULL_HANDLE;
    g_rc_sh.tset_n = 0; g_rc_sh.tset_nsv = 0;
    g_rc_sh.bset = VK_NULL_HANDLE; g_rc_sh.bset_ut = VK_NULL_HANDLE; g_rc_sh.bset_lay = VK_NULL_HANDLE;
    g_rc_sh.bset_n = 0;
}
static inline void rc_set_reused(void) { __atomic_store_n(&g_rc_sh.sets_reused, g_rc_sh.sets_reused + 1, __ATOMIC_RELAXED); }      /* the render thread reads it (g_rc_tex_reused) */
static void rc_run_draw_pack(VkCommandBuffer c, const uint8_t *p) {
    const RcDrawPack *pk = (const RcDrawPack *)p;
    const uint8_t *q = p + sizeof(RcDrawPack);
    uint32_t fl = pk->flags;
    int dsh = g_rc_sh.dsh_en;
    if (fl & RCDP_PIPE) vkCmdBindPipeline(c, VK_PIPELINE_BIND_POINT_GRAPHICS, pk->pipe);
    if (fl & RCDP_DYN) {
        const DynSh *n = (const DynSh *)q;
        q += (sizeof(DynSh) + 7u) & ~7u;
        int all = !g_rc_sh.dsh_ok || !dsh, sent = 0;
        const DynSh *o = &g_rc_sh.dsh;
#define RDIFF(f) (all || memcmp(&n->f, &o->f, sizeof n->f))
        if (RDIFF(vp)) { vkCmdSetViewport(c, 0, 1, &n->vp); sent++; }
        if (RDIFF(sc)) { vkCmdSetScissor(c, 0, 1, &n->sc); sent++; }
        if (RDIFF(lw)) { vkCmdSetLineWidth(c, n->lw); sent++; }
        if (RDIFF(bias)) { vkCmdSetDepthBias(c, n->bias[0], n->bias[1], n->bias[2]); sent++; }
        if (RDIFF(blendc)) { vkCmdSetBlendConstants(c, n->blendc); sent++; }
        if (all || n->scm[0] != o->scm[0]) { vkCmdSetStencilCompareMask(c, VK_STENCIL_FACE_FRONT_BIT, n->scm[0]); sent++; }
        if (all || n->scm[1] != o->scm[1]) { vkCmdSetStencilCompareMask(c, VK_STENCIL_FACE_BACK_BIT, n->scm[1]); sent++; }
        if (all || n->swm[0] != o->swm[0]) { vkCmdSetStencilWriteMask(c, VK_STENCIL_FACE_FRONT_BIT, n->swm[0]); sent++; }
        if (all || n->swm[1] != o->swm[1]) { vkCmdSetStencilWriteMask(c, VK_STENCIL_FACE_BACK_BIT, n->swm[1]); sent++; }
        if (all || n->sref[0] != o->sref[0]) { vkCmdSetStencilReference(c, VK_STENCIL_FACE_FRONT_BIT, n->sref[0]); sent++; }
        if (all || n->sref[1] != o->sref[1]) { vkCmdSetStencilReference(c, VK_STENCIL_FACE_BACK_BIT, n->sref[1]); sent++; }
        if (RDIFF(cull)) { vkCmdSetCullMode(c, n->cull); sent++; }
        if (RDIFF(ff)) { vkCmdSetFrontFace(c, (VkFrontFace)n->ff); sent++; }
        if (RDIFF(dte)) { vkCmdSetDepthTestEnable(c, n->dte); sent++; }
        if (RDIFF(dwe)) { vkCmdSetDepthWriteEnable(c, n->dwe); sent++; }
        if (RDIFF(dop)) { vkCmdSetDepthCompareOp(c, (VkCompareOp)n->dop); sent++; }
        if (RDIFF(ste)) { vkCmdSetStencilTestEnable(c, n->ste); sent++; }
        if (all || memcmp(n->sop[0], o->sop[0], sizeof n->sop[0])) { vkCmdSetStencilOp(c, VK_STENCIL_FACE_FRONT_BIT, (VkStencilOp)n->sop[0][0], (VkStencilOp)n->sop[0][1], (VkStencilOp)n->sop[0][2], (VkCompareOp)n->sop[0][3]); sent++; }
        if (all || memcmp(n->sop[1], o->sop[1], sizeof n->sop[1])) { vkCmdSetStencilOp(c, VK_STENCIL_FACE_BACK_BIT, (VkStencilOp)n->sop[1][0], (VkStencilOp)n->sop[1][1], (VkStencilOp)n->sop[1][2], (VkCompareOp)n->sop[1][3]); sent++; }
        if (RDIFF(dbe)) { vkCmdSetDepthBiasEnable(c, n->dbe); sent++; }
        if (RDIFF(rd)) { vkCmdSetRasterizerDiscardEnable(c, n->rd); sent++; }
        if (g_rc_sh.has_db && RDIFF(dbt)) { vkCmdSetDepthBoundsTestEnable(c, n->dbt); sent++; }
        if (g_rc_sh.has_db && RDIFF(dbr)) { vkCmdSetDepthBounds(c, n->dbr[0], n->dbr[1]); sent++; }
#undef RDIFF
        g_rc_sh.dsh = *n; g_rc_sh.dsh_ok = 1;
        g_rc_sh.sent += sent; g_rc_sh.kept += 23 - sent;
    }
    if (fl & RCDP_DYN3) {
        const DynSh3 *n = (const DynSh3 *)q;
        q += (sizeof(DynSh3) + 7u) & ~7u;
        uint32_t cnt = g_rc_sh.max_col;
        int all = !g_rc_sh.dsh3_ok || !dsh, sent = 0;
        const DynSh3 *o = &g_rc_sh.dsh3;
        if (all || memcmp(n->en, o->en, sizeof n->en)) { vkCmdSetColorBlendEnableEXT(c, 0, cnt, n->en); sent++; }
        if (all || memcmp(n->eq, o->eq, sizeof n->eq) || memcmp(n->adv, o->adv, sizeof n->adv)) {
            vkCmdSetColorBlendEquationEXT(c, 0, cnt, n->eq); sent++;
            for (uint32_t i = 0; i < cnt; i++) if (n->adv[i][0]) {
                static const uint8_t op[46] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 35, 36, 37, 38, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 39, 40, 22, 41, 23, 24, 42, 25, 26, 27, 28, 29, 30, 43, 44, 45, 31, 32, 33, 34};
                unsigned m = n->adv[i][0], f = n->adv[i][1];
                VkColorBlendAdvancedEXT a = {(VkBlendOp)(VK_BLEND_OP_ZERO_EXT + op[m - 5]), (f >> 5) & 1, VK_TRUE, (VkBlendOverlapEXT)((f >> 3) & 3), (f >> 6) & 1};
                vkCmdSetColorBlendAdvancedEXT(c, i, 1, &a);
            }
        }
        if (all || memcmp(n->wm, o->wm, sizeof n->wm)) { vkCmdSetColorWriteMaskEXT(c, 0, cnt, n->wm); sent++; }
        if (all || n->poly != o->poly) { vkCmdSetPolygonModeEXT(c, (VkPolygonMode)n->poly); sent++; }
        if (g_rc_sh.has_a2c && (all || n->a2c != o->a2c)) { vkCmdSetAlphaToCoverageEnableEXT(c, n->a2c); sent++; }
        if (all || n->smask != o->smask || n->samples != o->samples) { VkSampleMask m[2] = {n->smask, 0}; vkCmdSetSampleMaskEXT(c, (VkSampleCountFlagBits)n->samples, m); sent++; }
        if (g_rc_sh.has_dc && (all || n->dclamp != o->dclamp)) { vkCmdSetDepthClampEnableEXT(c, n->dclamp); sent++; }
        g_rc_sh.dsh3 = *n; g_rc_sh.dsh3_ok = 1;
        g_rc_sh.sent += sent; g_rc_sh.kept += 7 - sent;
    }
    if ((int)pk->vtopo != g_rc_sh.topo || !dsh) { vkCmdSetPrimitiveTopology(c, (VkPrimitiveTopology)pk->vtopo); g_rc_sh.topo = (int)pk->vtopo; g_rc_sh.sent++; } else g_rc_sh.kept++;
    if ((int)pk->rst != g_rc_sh.rst || !dsh) { vkCmdSetPrimitiveRestartEnable(c, pk->rst); g_rc_sh.rst = (int)pk->rst; g_rc_sh.sent++; } else g_rc_sh.kept++;
    if (fl & RCDP_VI) {
        size_t bsz = (size_t)pk->vnb * sizeof(VkVertexInputBindingDescription2EXT);
        size_t asz = (size_t)pk->vna * sizeof(VkVertexInputAttributeDescription2EXT);
        const VkVertexInputBindingDescription2EXT *vbd = (const VkVertexInputBindingDescription2EXT *)q;
        const VkVertexInputAttributeDescription2EXT *vad = (const VkVertexInputAttributeDescription2EXT *)(q + bsz);
        q += (bsz + asz + 7u) & ~7u;
        if (g_rc_sh.has_vids) {
            if (!dsh || !g_rc_sh.vi_ok || g_rc_sh.vi_ver != pk->vi_ver || g_rc_sh.vi_pres != pk->vi_pres) {
                vkCmdSetVertexInputEXT(c, pk->vnb, vbd, pk->vna, vad);
                g_rc_sh.vi_ver = pk->vi_ver; g_rc_sh.vi_pres = pk->vi_pres; g_rc_sh.vi_ok = 1; g_rc_sh.sent++;
            } else g_rc_sh.kept++;
        }
    } else if (g_rc_sh.has_vids) {
        g_rc_sh.kept++;
    }
    if (fl & RCDP_VB) {
        const VkBuffer *vb = (const VkBuffer *)q;
        const VkDeviceSize *vo = (const VkDeviceSize *)(q + 8u * pk->vnb);
        q += 16u * pk->vnb;
        if (!dsh || !g_rc_sh.vb_ok || g_rc_sh.vnb != pk->vnb || memcmp(g_rc_sh.vb, vb, 8u * pk->vnb) || memcmp(g_rc_sh.vo, vo, 8u * pk->vnb)) {
            vkCmdBindVertexBuffers(c, 0, pk->vnb, vb, vo);
            g_rc_sh.vnb = pk->vnb; memcpy(g_rc_sh.vb, vb, 8u * pk->vnb); memcpy(g_rc_sh.vo, vo, 8u * pk->vnb); g_rc_sh.vb_ok = 1; g_rc_sh.sent++;
        } else g_rc_sh.kept++;
    }
    VkDescriptorSet sets[2] = {VK_NULL_HANDLE, VK_NULL_HANDLE};
    if (fl & RCDP_SET0) {
        const BufRef *bufs = (const BufRef *)q;
        size_t bbytes = (size_t)pk->nbuf * sizeof(BufRef);
        q += bbytes;
        if (dsh && g_rc_sh.bset != VK_NULL_HANDLE && g_rc_sh.bset_ut == pk->ut0 &&
            g_rc_sh.bset_lay == pk->layout && g_rc_sh.bset_n == (int)pk->nbuf &&
            !memcmp(g_rc_sh.bset_bufs, bufs, bbytes)) {
            g_rc_sh.kept++;
        } else {
            if (g_rc_sh.buf_used >= g_rc_sh.buf_cap) { fprintf(stderr, "nvn_vk_rec: fatal: buf descriptor arena exhausted (%u/%u)\n", g_rc_sh.buf_used, g_rc_sh.buf_cap); abort(); }
            sets[0] = g_rc_sh.buf_sets[g_rc_sh.buf_used++];
            vkUpdateDescriptorSetWithTemplate(V.device, sets[0], pk->ut0, bufs);
            if (pk->layout != g_rc_sh.tset_lay) g_rc_sh.tset = VK_NULL_HANDLE;
            g_rc_sh.bset = sets[0]; g_rc_sh.bset_ut = pk->ut0; g_rc_sh.bset_lay = pk->layout; g_rc_sh.bset_n = (int)pk->nbuf;
            memcpy(g_rc_sh.bset_bufs, bufs, bbytes);
        }
    }
    if (fl & RCDP_SET1) {
        const DTex *dtex = (const DTex *)q;
        size_t tbytes = (size_t)pk->ndtex * sizeof(DTex);
        q += tbytes;
        if (dsh && g_rc_sh.tset != VK_NULL_HANDLE && g_rc_sh.tset_lay == pk->layout &&
            g_rc_sh.tset_dl == pk->dl1 && g_rc_sh.tset_n == (int)pk->ndtex && g_rc_sh.tset_nsv == (int)pk->nsv &&
            !memcmp(g_rc_sh.tset_sv, pk->sv, (size_t)pk->nsv * sizeof pk->sv[0]) &&
            !memcmp(g_rc_sh.tset_list, dtex, tbytes)) {
            rc_set_reused(); g_rc_sh.kept++;
        } else {
#define RTSK(v) (key = (key ^ (uint64_t)(v)) * 0x9E3779B97F4A7C15ull, key ^= key >> 29)
            uint64_t key = pk->tbind_key;
            for (int i = 0; i < (int)pk->ndtex; i++) { RTSK((uintptr_t)dtex[i].view); RTSK((uintptr_t)dtex[i].smp); RTSK(dtex[i].layout); }
#undef RTSK
            if (!key) key = 1;
            unsigned slot;
            for (slot = (unsigned)key & 4095u; g_rc_sh.tset_tab[slot].gen == g_rc_sh.tset_gen && g_rc_sh.tset_tab[slot].key != key; slot = (slot + 1u) & 4095u) {}
            int hit = g_rc_sh.tset_tab[slot].gen == g_rc_sh.tset_gen && g_rc_sh.tset_tab[slot].key == key;
            if (hit && (g_rc_sh.tset_tab[slot].dl != pk->dl1 || g_rc_sh.tset_tab[slot].ut1 != pk->ut1 || g_rc_sh.tset_tab[slot].n != (int)pk->ndtex || memcmp(&g_rc_sh.tset_pool[g_rc_sh.tset_tab[slot].off], dtex, tbytes))) {
                hit = 0; g_rc_sh.tset_collisions++; slot = 4096u;
            }
            if (hit) {
                sets[1] = g_rc_sh.tset_tab[slot].set; rc_set_reused();
            } else {
                if (g_rc_sh.tex_used >= g_rc_sh.tex_cap) { fprintf(stderr, "nvn_vk_rec: fatal: tex descriptor arena exhausted (%u/%u)\n", g_rc_sh.tex_used, g_rc_sh.tex_cap); abort(); }
                sets[1] = g_rc_sh.tex_sets[g_rc_sh.tex_used++];
                vkUpdateDescriptorSetWithTemplate(V.device, sets[1], pk->ut1, dtex);
                if (slot < 4096u && g_rc_sh.tset_used < 3000 && g_rc_sh.tset_list_used + (int)pk->ndtex <= 32768) {
                    g_rc_sh.tset_tab[slot].key = key; g_rc_sh.tset_tab[slot].set = sets[1]; g_rc_sh.tset_tab[slot].ut1 = pk->ut1; g_rc_sh.tset_tab[slot].gen = g_rc_sh.tset_gen;
                    g_rc_sh.tset_tab[slot].dl = pk->dl1; g_rc_sh.tset_tab[slot].n = (int)pk->ndtex; g_rc_sh.tset_tab[slot].off = g_rc_sh.tset_list_used;
                    memcpy(&g_rc_sh.tset_pool[g_rc_sh.tset_list_used], dtex, tbytes);
                    g_rc_sh.tset_list_used += (int)pk->ndtex; g_rc_sh.tset_used++;
                }
            }
            if (!dsh || sets[1] != g_rc_sh.tset || pk->layout != g_rc_sh.tset_lay) {
                uint32_t first = sets[0] ? 0u : 1u;
                if (first == 1u && pk->layout != g_rc_sh.bset_lay) g_rc_sh.bset = VK_NULL_HANDLE;
                vkCmdBindDescriptorSets(c, VK_PIPELINE_BIND_POINT_GRAPHICS, pk->layout, first, 2u - first, sets + first, 0, NULL);
                sets[0] = VK_NULL_HANDLE;
                g_rc_sh.tset = sets[1]; g_rc_sh.tset_lay = pk->layout; g_rc_sh.tset_dl = pk->dl1; g_rc_sh.tset_n = (int)pk->ndtex; g_rc_sh.tset_nsv = (int)pk->nsv;
                memcpy(g_rc_sh.tset_sv, pk->sv, (size_t)pk->nsv * sizeof pk->sv[0]);
                memcpy(g_rc_sh.tset_list, dtex, tbytes);
                g_rc_sh.sent++;
            } else {
                g_rc_sh.tset_dl = pk->dl1; g_rc_sh.tset_n = (int)pk->ndtex; g_rc_sh.tset_nsv = (int)pk->nsv;
                memcpy(g_rc_sh.tset_sv, pk->sv, (size_t)pk->nsv * sizeof pk->sv[0]);
                memcpy(g_rc_sh.tset_list, dtex, tbytes);
                g_rc_sh.kept++;
            }
        }
    }
    if (sets[0]) vkCmdBindDescriptorSets(c, VK_PIPELINE_BIND_POINT_GRAPHICS, pk->layout, 0, 1, sets, 0, NULL);
    if (fl & RCDP_PC) {
        if (!dsh || !g_rc_sh.pc.ok || g_rc_sh.pc.layout != pk->layout ||
            g_rc_sh.pc.pc[0] != pk->pc[0] || g_rc_sh.pc.pc[1] != pk->pc[1] || g_rc_sh.pc.pc[2] != pk->pc[2] || g_rc_sh.pc.pc[3] != pk->pc[3] || g_rc_sh.pc.pc[4] != pk->pc[4]) {
            vkCmdPushConstants(c, pk->layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, 20, pk->pc);
            memcpy(g_rc_sh.pc.pc, pk->pc, sizeof g_rc_sh.pc.pc); g_rc_sh.pc.layout = pk->layout; g_rc_sh.pc.ok = 1; g_rc_sh.sent++;
        } else g_rc_sh.kept++;
    }
    if (fl & RCDP_DRAW_IDX) {
        const RcDrawTail *dt = (const RcDrawTail *)q;
        VkIndexType it = (VkIndexType)dt->it;
        if (!dsh || !g_rc_sh.ib_ok || g_rc_sh.ib != dt->ib_buf || g_rc_sh.iboff != dt->ib_off || g_rc_sh.it != it) {
            vkCmdBindIndexBuffer(c, dt->ib_buf, dt->ib_off, it);
            g_rc_sh.ib = dt->ib_buf; g_rc_sh.iboff = dt->ib_off; g_rc_sh.it = it; g_rc_sh.ib_ok = 1; g_rc_sh.sent++;
        } else g_rc_sh.kept++;
        vkCmdDrawIndexed(c, dt->count, dt->inst, dt->first, (int32_t)dt->base_vertex, dt->first_inst);
    } else if (fl & RCDP_DRAW) {
        const RcDrawTail *dt = (const RcDrawTail *)q;
        vkCmdDraw(c, dt->count, dt->inst, dt->first, dt->first_inst);
    }
}
static void rc_run(const RcHdr *h) {
    const uint8_t *p = (const uint8_t *)(h + 1);
    VkCommandBuffer c; memcpy(&c, p, sizeof c); p += 8;
    const uint32_t *u = (const uint32_t *)p;
    switch (h->op) {
    case RC_G1: { RcG1 f; memcpy(&f, p, 8); f(c, u[2]); g_rc_sh.dsh_ok = g_rc_sh.dsh3_ok = 0; g_rc_sh.topo = g_rc_sh.rst = -1; break; }
    case RC_G2: { RcG2 f; memcpy(&f, p, 8); f(c, u[2], u[3]); g_rc_sh.dsh_ok = 0; break; }
    case RC_PIPE: { VkPipeline pl; memcpy(&pl, p + 8, 8); vkCmdBindPipeline(c, (VkPipelineBindPoint)u[0], pl); break; }
    case RC_VIN: vkCmdSetVertexInputEXT(c, u[0], (const VkVertexInputBindingDescription2EXT *)(p + 8), u[1], (const VkVertexInputAttributeDescription2EXT *)(p + 8 + u[0] * sizeof(VkVertexInputBindingDescription2EXT))); g_rc_sh.vi_ok = 0; break;
    case RC_VB: vkCmdBindVertexBuffers(c, u[0], u[1], (const VkBuffer *)(p + 8), (const VkDeviceSize *)(p + 8 + 8 * u[1])); g_rc_sh.vb_ok = 0; break;
    case RC_PUSH: {                                         /* per write 16 bytes (binding, element, count, type and kind), then its infos */
        VkPipelineLayout lay; memcpy(&lay, p + 16, 8);
        VkWriteDescriptorSet w[64];
        const uint8_t *q = p + 24;
        for (uint32_t i = 0; i < u[2]; i++) {
            const uint32_t *e = (const uint32_t *)q; q += 16;
            memset(&w[i], 0, sizeof w[i]);
            w[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET; w[i].dstBinding = e[0]; w[i].dstArrayElement = e[1]; w[i].descriptorCount = e[2]; w[i].descriptorType = (VkDescriptorType)(e[3] & 0x7fffffff);
            if (e[3] >> 31) { w[i].pImageInfo = (const VkDescriptorImageInfo *)q; q += e[2] * sizeof(VkDescriptorImageInfo); }
            else { w[i].pBufferInfo = (const VkDescriptorBufferInfo *)q; q += e[2] * sizeof(VkDescriptorBufferInfo); }
        }
        vkCmdPushDescriptorSetKHR(c, (VkPipelineBindPoint)u[0], lay, u[1], u[2], w);
        if ((VkPipelineBindPoint)u[0] == VK_PIPELINE_BIND_POINT_GRAPHICS) { g_rc_sh.bset = VK_NULL_HANDLE; g_rc_sh.tset = VK_NULL_HANDLE; }
        break; }
    case RC_SETS: { VkPipelineLayout lay; memcpy(&lay, p + 16, 8); vkCmdBindDescriptorSets(c, (VkPipelineBindPoint)u[0], lay, u[1], u[2], (const VkDescriptorSet *)(p + 24), u[3], (const uint32_t *)(p + 24 + 8 * u[2])); if ((VkPipelineBindPoint)u[0] == VK_PIPELINE_BIND_POINT_GRAPHICS) { g_rc_sh.bset = VK_NULL_HANDLE; g_rc_sh.tset = VK_NULL_HANDLE; } break; }
    case RC_PC: { VkPipelineLayout lay; memcpy(&lay, p + 16, 8); vkCmdPushConstants(c, lay, u[0], u[1], u[2], p + 24); g_rc_sh.pc.ok = 0; break; }
    case RC_IB: { VkBuffer b; VkDeviceSize o; memcpy(&b, p + 8, 8); memcpy(&o, p + 16, 8); vkCmdBindIndexBuffer(c, b, o, (VkIndexType)u[0]); g_rc_sh.ib_ok = 0; break; }
    case RC_DRAW: vkCmdDraw(c, u[0], u[1], u[2], u[3]); break;
    case RC_DRAWX: vkCmdDrawIndexed(c, u[0], u[1], u[2], (int32_t)u[3], u[4]); break;
    case RC_IND: case RC_INDX: { VkBuffer b; VkDeviceSize o; memcpy(&b, p + 8, 8); memcpy(&o, p + 16, 8); if (h->op == RC_IND) vkCmdDrawIndirect(c, b, o, u[0], u[1]); else vkCmdDrawIndexedIndirect(c, b, o, u[0], u[1]); break; }
    case RC_INDC: case RC_INDXC: {
        VkBuffer b, cb; VkDeviceSize o, co; memcpy(&b, p + 8, 8); memcpy(&o, p + 16, 8); memcpy(&cb, p + 24, 8); memcpy(&co, p + 32, 8);
        if (h->op == RC_INDC) vkCmdDrawIndirectCount_(c, b, o, cb, co, u[0], u[1]); else vkCmdDrawIndexedIndirectCount_(c, b, o, cb, co, u[0], u[1]);
        break; }
    case RC_VP: vkCmdSetViewport(c, u[0], u[1], (const VkViewport *)(p + 8)); g_rc_sh.dsh_ok = 0; break;
    case RC_SC: vkCmdSetScissor(c, u[0], u[1], (const VkRect2D *)(p + 8)); g_rc_sh.dsh_ok = 0; break;
    case RC_POLY: vkCmdSetPolygonModeEXT(c, (VkPolygonMode)u[0]); g_rc_sh.dsh3_ok = 0; break;
    case RC_LW: { float w; memcpy(&w, p, 4); vkCmdSetLineWidth(c, w); g_rc_sh.dsh_ok = 0; break; }
    case RC_DBND: { float f[2]; memcpy(f, p, 8); vkCmdSetDepthBounds(c, f[0], f[1]); g_rc_sh.dsh_ok = 0; break; }
    case RC_DBIAS: { float f[3]; memcpy(f, p, 12); vkCmdSetDepthBias(c, f[0], f[1], f[2]); g_rc_sh.dsh_ok = 0; break; }
    case RC_BC: { float f[4]; memcpy(f, p, 16); vkCmdSetBlendConstants(c, f); g_rc_sh.dsh_ok = 0; break; }
    case RC_SOP: vkCmdSetStencilOp(c, (VkStencilFaceFlags)u[0], (VkStencilOp)u[1], (VkStencilOp)u[2], (VkStencilOp)u[3], (VkCompareOp)u[4]); g_rc_sh.dsh_ok = 0; break;
    case RC_CBE: vkCmdSetColorBlendEnableEXT(c, u[0], u[1], (const VkBool32 *)(p + 8)); g_rc_sh.dsh3_ok = 0; break;
    case RC_CBEQ: vkCmdSetColorBlendEquationEXT(c, u[0], u[1], (const VkColorBlendEquationEXT *)(p + 8)); g_rc_sh.dsh3_ok = 0; break;
    case RC_CBADV: vkCmdSetColorBlendAdvancedEXT(c, u[0], u[1], (const VkColorBlendAdvancedEXT *)(p + 8)); g_rc_sh.dsh3_ok = 0; break;
    case RC_CWM: vkCmdSetColorWriteMaskEXT(c, u[0], u[1], (const VkColorComponentFlags *)(p + 8)); g_rc_sh.dsh3_ok = 0; break;
    case RC_SMASK: vkCmdSetSampleMaskEXT(c, (VkSampleCountFlagBits)u[0], (const VkSampleMask *)(p + 4)); g_rc_sh.dsh3_ok = 0; break;
    case RC_UPDT: {
        VkDescriptorSet set; VkDescriptorUpdateTemplate ut;
        memcpy(&set, p, 8); memcpy(&ut, p + 8, 8);
        vkUpdateDescriptorSetWithTemplate(V.device, set, ut, p + 24);
        break; }
    case RC_BQUERY: { VkQueryPool qp; memcpy(&qp, p, 8); vkCmdBeginQuery(c, qp, u[2], (VkQueryControlFlags)u[3]); break; }
    case RC_EQUERY: { VkQueryPool qp; memcpy(&qp, p, 8); vkCmdEndQuery(c, qp, u[2]); break; }
    case RC_BEGINR: {
        const RcBeginR *br = (const RcBeginR *)p;
        const uint8_t *q = p + sizeof(RcBeginR);
        VkRenderingInfo ri = {VK_STRUCTURE_TYPE_RENDERING_INFO};
        ri.flags = br->flags; ri.renderArea = br->renderArea; ri.layerCount = br->layerCount; ri.viewMask = br->viewMask;
        ri.colorAttachmentCount = br->colorCount;
        if (br->colorCount) { ri.pColorAttachments = (const VkRenderingAttachmentInfo *)q; q += br->colorCount * sizeof(VkRenderingAttachmentInfo); }
        if (br->hasDS & 1) { ri.pDepthAttachment = (const VkRenderingAttachmentInfo *)q; q += sizeof(VkRenderingAttachmentInfo); }
        if (br->hasDS & 2) { ri.pStencilAttachment = (const VkRenderingAttachmentInfo *)q; }
        vkCmdBeginRendering(c, &ri);
        break; }
    case RC_ENDR: vkCmdEndRendering(c); break;
    case RC_BARRIER: {
        const uint8_t *q = p + 24;
        const VkMemoryBarrier *pm = u[3] ? (const VkMemoryBarrier *)q : NULL; q += u[3] * sizeof(VkMemoryBarrier);
        const VkBufferMemoryBarrier *pb = u[4] ? (const VkBufferMemoryBarrier *)q : NULL; q += u[4] * sizeof(VkBufferMemoryBarrier);
        const VkImageMemoryBarrier *pi = u[5] ? (const VkImageMemoryBarrier *)q : NULL;
        vkCmdPipelineBarrier(c, (VkPipelineStageFlags)u[0], (VkPipelineStageFlags)u[1], (VkDependencyFlags)u[2], u[3], pm, u[4], pb, u[5], pi);
        break; }
    case RC_CLRA: {
        const uint8_t *q = p + 8;
        const VkClearAttachment *pa = (const VkClearAttachment *)q; q += u[0] * sizeof(VkClearAttachment);
        const VkClearRect *pr = (const VkClearRect *)q;
        vkCmdClearAttachments(c, u[0], pa, u[1], pr);
        break; }
    case RC_DISPATCH:
        vkCmdDispatch(c, u[0], u[1], u[2]);
        break;
    case RC_COPY_BUF: {
        VkBuffer src, dst; memcpy(&src, p, 8); memcpy(&dst, p + 8, 8);
        vkCmdCopyBuffer(c, src, dst, u[4], (const VkBufferCopy *)(p + 24));
        break; }
    case RC_UPD_BUF: {
        VkBuffer dst; VkDeviceSize off; memcpy(&dst, p, 8); memcpy(&off, p + 8, 8);
        vkCmdUpdateBuffer(c, dst, off, (VkDeviceSize)u[4], p + 24);
        break; }
    case RC_COPY_B2I: {
        VkBuffer src; VkImage dst; memcpy(&src, p, 8); memcpy(&dst, p + 8, 8);
        vkCmdCopyBufferToImage(c, src, dst, (VkImageLayout)u[4], u[5], (const VkBufferImageCopy *)(p + 24));
        break; }
    case RC_COPY_I2B: {
        VkImage src; VkBuffer dst; memcpy(&src, p, 8); memcpy(&dst, p + 8, 8);
        vkCmdCopyImageToBuffer(c, src, (VkImageLayout)u[4], dst, u[5], (const VkBufferImageCopy *)(p + 24));
        break; }
    case RC_COPY_IMG: {
        VkImage src, dst; memcpy(&src, p, 8); memcpy(&dst, p + 8, 8);
        vkCmdCopyImage(c, src, (VkImageLayout)u[4], dst, (VkImageLayout)u[5], u[6], (const VkImageCopy *)(p + 32));
        break; }
    case RC_BLIT_IMG: {
        VkImage src, dst; memcpy(&src, p, 8); memcpy(&dst, p + 8, 8);
        vkCmdBlitImage(c, src, (VkImageLayout)u[4], dst, (VkImageLayout)u[5], u[7], (const VkImageBlit *)(p + 32), (VkFilter)u[6]);
        break; }
    case RC_CLR_COL: {
        VkImage img; VkClearColorValue cv; memcpy(&img, p, 8); memcpy(&cv, p + 16, sizeof cv);
        vkCmdClearColorImage(c, img, (VkImageLayout)u[2], &cv, u[3], (const VkImageSubresourceRange *)(p + 32));
        break; }
    case RC_CLR_DS: {
        VkImage img; VkClearDepthStencilValue cv; memcpy(&img, p, 8); memcpy(&cv, p + 16, sizeof cv);
        vkCmdClearDepthStencilImage(c, img, (VkImageLayout)u[2], &cv, u[3], (const VkImageSubresourceRange *)(p + 24));
        break; }
    case RC_RESOLVE_IMG: {
        VkImage src, dst; memcpy(&src, p, 8); memcpy(&dst, p + 8, 8);
        vkCmdResolveImage(c, src, (VkImageLayout)u[4], dst, (VkImageLayout)u[5], u[6], (const VkImageResolve *)(p + 32));
        break; }
    case RC_WR_TS: {
        VkQueryPool qp; memcpy(&qp, p, 8);
        vkCmdWriteTimestamp(c, (VkPipelineStageFlagBits)u[2], qp, u[3]);
        break; }
    case RC_RST_QP: {
        VkQueryPool qp; memcpy(&qp, p, 8);
        vkCmdResetQueryPool(c, qp, u[2], u[3]);
        break; }
    case RC_SLOT_BEGIN: {
        const RcSlotCfg *sc = (const RcSlotCfg *)p;
        g_rc_sh.buf_sets = sc->buf_sets; g_rc_sh.buf_cap = sc->buf_cap; g_rc_sh.buf_used = 0;
        g_rc_sh.tex_sets = sc->tex_sets; g_rc_sh.tex_cap = sc->tex_cap; g_rc_sh.tex_used = 0;
        g_rc_sh.dsh_en = sc->dsh_en; g_rc_sh.has_db = sc->has_db; g_rc_sh.has_dc = sc->has_dc;
        g_rc_sh.has_a2c = sc->has_a2c; g_rc_sh.has_vids = sc->has_vids; g_rc_sh.max_col = sc->max_col;
        if (++g_rc_sh.tset_gen == 0) { memset(g_rc_sh.tset_tab, 0, sizeof g_rc_sh.tset_tab); g_rc_sh.tset_gen = 1; }
        g_rc_sh.tset_used = 0; g_rc_sh.tset_list_used = 0;
        rc_sh_forget();
        break; }
    case RC_SLOT_SETS: {
        const RcSlotCfg *sc = (const RcSlotCfg *)p;
        g_rc_sh.buf_sets = sc->buf_sets; g_rc_sh.buf_cap = sc->buf_cap; g_rc_sh.buf_used = sc->buf_used;
        g_rc_sh.tex_sets = sc->tex_sets; g_rc_sh.tex_cap = sc->tex_cap; g_rc_sh.tex_used = sc->tex_used;
        break; }
    case RC_FORGET:
        rc_sh_forget();
        break;
    case RC_IB_SH: {
        VkBuffer b; VkDeviceSize o; memcpy(&b, p + 8, 8); memcpy(&o, p + 16, 8);
        VkIndexType it = (VkIndexType)u[0];
        if (!g_rc_sh.dsh_en || !g_rc_sh.ib_ok || g_rc_sh.ib != b || g_rc_sh.iboff != o || g_rc_sh.it != it) {
            vkCmdBindIndexBuffer(c, b, o, it);
            g_rc_sh.ib = b; g_rc_sh.iboff = o; g_rc_sh.it = it; g_rc_sh.ib_ok = 1; g_rc_sh.sent++;
        } else g_rc_sh.kept++;
        break; }
    case RC_DRAW_PACK:
        rc_run_draw_pack(c, p);
        break;
    }
}
static int g_rc_spin = -1;
static DWORD WINAPI rc_thread(LPVOID arg) {
    (void)arg;
    int spin_max = g_rc_spin >= 0 ? g_rc_spin : 4000;
    uint64_t t = 0, head = 0;
    int batch = 0;
    for (int idle = 0;;) {
        if (t == head) {
            head = __atomic_load_n(&g_rq.head, __ATOMIC_SEQ_CST);
            if (t != head) { idle = 0; continue; }
            if (__atomic_load_n(&g_rc_stop, __ATOMIC_ACQUIRE)) break;
            if (++idle < spin_max) { YieldProcessor(); continue; }
            __atomic_store_n(&g_rq.asleep, 1, __ATOMIC_SEQ_CST);      /* the writer looks at this after it has published (rc_pub): one of the two sees the other */
            head = __atomic_load_n(&g_rq.head, __ATOMIC_SEQ_CST);
            if (t == head && !__atomic_load_n(&g_rc_stop, __ATOMIC_SEQ_CST)) WaitForSingleObject(g_rc_wake, 100);
            __atomic_store_n(&g_rq.asleep, 0, __ATOMIC_SEQ_CST);
            idle = 0;
            continue;
        }
        const RcHdr *h = (const RcHdr *)(g_rc_buf + (t & (RC_BYTES - 1)));
        uint32_t len = h->len;
        if (h->op != RC_WRAP) rc_run(h);
        t += len;
        if (++batch >= 16 || t == head) {
            /* SEQ_CST, a locked store on x86: it drains this core's write-combining buffers. The driver's command buffers and
             * descriptors are write-combined memory; after a plain store the render thread submitted them half written, and the GPU hung (Hotel Luigi #258) */
            __atomic_store_n(&g_rq.tail, t, __ATOMIC_SEQ_CST);
            batch = 0;
        }
    }
    return 0;
}
static int rc_on(void) {
    if (g_rc_on < 0) {
        const char *e = getenv("AG_VK_REC");
        int on = e ? atoi(e) != 0 : g_rc_default;
        if (on) {
            const char *sp = getenv("AG_VK_REC_SPIN");
            g_rc_spin = sp && sp[0] ? atoi(sp) : 4000;
            g_rc_stop = 0;
            g_rc_buf = malloc(RC_BYTES);
            g_rc_wake = g_rc_buf ? CreateEventA(NULL, FALSE, FALSE, NULL) : NULL;
            g_rc_thr = g_rc_wake ? CreateThread(NULL, 0, rc_thread, NULL, 0, NULL) : NULL;
            if (g_rc_thr) {
                printf("nvn_vk_rec: AG_VK_REC=1 (test): the per-draw Vulkan commands are recorded by a second thread\n");
            } else {
                printf("nvn_vk_rec: failed to start recording thread, falling back to synchronous recording\n");
                if (g_rc_wake) { CloseHandle(g_rc_wake); g_rc_wake = NULL; }
                free(g_rc_buf); g_rc_buf = NULL;
                on = 0;
            }
        }
        g_rc_on = on;
    }
    return g_rc_on;
}
static void rc_pub(void) {                              /* forced publish: hands everything written so far to the recording thread */
    if (g_rq.pub == g_rq.wr) return;
    g_rq.pub = g_rq.wr; g_rq.draws = 0;
    __atomic_store_n(&g_rq.head, g_rq.wr, __ATOMIC_SEQ_CST);
    if (__atomic_load_n(&g_rq.asleep, __ATOMIC_SEQ_CST)) SetEvent(g_rc_wake);
}
static void rc_pub_draw(void) {                         /* batched publish after a completed draw entry */
    if (++g_rq.draws >= 4 || g_rq.wr - g_rq.pub >= 8192) rc_pub();
}
static void rc_pub_bytes(void) {                        /* byte-threshold publish for non-draw transfer/dispatch bursts */
    if (g_rq.wr - g_rq.pub >= 8192) rc_pub();
}
/* The queue is empty and its last command made: the caller may record, end or hand over a command buffer. */
static void rc_flush(void) {
    if (g_rc_on <= 0) return;
    rc_pub();
    g_rc_flushes++;
    if (__atomic_load_n(&g_rq.tail, __ATOMIC_ACQUIRE) != g_rq.wr) {
        LARGE_INTEGER t0, t1;
        QueryPerformanceCounter(&t0);
        g_rc_waits++;
        while (__atomic_load_n(&g_rq.tail, __ATOMIC_ACQUIRE) != g_rq.wr) YieldProcessor();
        QueryPerformanceCounter(&t1);
        g_rq.wait_ticks += t1.QuadPart - t0.QuadPart;
    }
    /* Worker is idle: invalidate graphics state shadows so direct Vulkan calls after rc_flush cannot leave stale state. */
    rc_sh_forget();
    g_rc_vi_ok = 0;
    g_rc_need_dyn = 1;
}
static int rc_dp_on(void) {
    if (!rc_on()) return 0;
    if (g_rc_dp_on < 0) { const char *e = getenv("AG_VK_DRAWPACK"); g_rc_dp_on = !e || atoi(e) != 0; }
    return g_rc_dp_on;
}
static void rc_shutdown(void) {
    if (g_rc_on > 0) {
        rc_flush();
        __atomic_store_n(&g_rc_stop, 1, __ATOMIC_SEQ_CST);
        SetEvent(g_rc_wake);
        WaitForSingleObject(g_rc_thr, INFINITE);
        CloseHandle(g_rc_thr); g_rc_thr = NULL;
        CloseHandle(g_rc_wake); g_rc_wake = NULL;
        free(g_rc_buf); g_rc_buf = NULL;
        g_rc_stop = 0;
        memset(&g_rq, 0, sizeof g_rq);
        memset(&g_rc_sh, 0, sizeof g_rc_sh);
        g_rc_vi_ok = 0;
        g_rc_need_dyn = 1;
    }
    g_rc_on = -1;
    g_rc_dp_on = -1;
}
static void rc_room(uint64_t end) {
    while (end - g_rq.tail_seen > RC_BYTES) { rc_pub(); g_rq.tail_seen = __atomic_load_n(&g_rq.tail, __ATOMIC_ACQUIRE); if (end - g_rq.tail_seen > RC_BYTES) YieldProcessor(); }
}
/* Room for an entry of n payload bytes after the command buffer's handle. One writer: the render thread. A draw hands the
 * entries written so far to the recording thread (rc_pub_draw), and so does rc_flush. */
static uint8_t *rc_put(uint32_t op, VkCommandBuffer c, uint32_t n) {
    uint32_t len = (uint32_t)(sizeof(RcHdr) + 8 + n + 7) & ~7u, at = (uint32_t)(g_rq.wr & (RC_BYTES - 1));
    if (at + len > RC_BYTES) {                         /* an entry is never split: the rest of the buffer is skipped */
        rc_room(g_rq.wr + (RC_BYTES - at));
        RcHdr *w = (RcHdr *)(g_rc_buf + at); w->op = RC_WRAP; w->len = RC_BYTES - at;
        g_rq.wr += RC_BYTES - at; at = 0;
    }
    rc_room(g_rq.wr + len);
    RcHdr *h = (RcHdr *)(g_rc_buf + at); h->op = op; h->len = len;
    memcpy(h + 1, &c, sizeof c);
    g_rq.wr += len; g_rc_n++;
    return (uint8_t *)(h + 1) + 8;
}
static void rc_g1(RcG1 f, VkCommandBuffer c, uint32_t v) { if (!rc_on()) { f(c, v); return; } uint8_t *p = rc_put(RC_G1, c, 12); memcpy(p, &f, 8); memcpy(p + 8, &v, 4); }
static void rc_g2(RcG2 f, VkCommandBuffer c, uint32_t a, uint32_t b) { if (!rc_on()) { f(c, a, b); return; } uint8_t *p = rc_put(RC_G2, c, 16); memcpy(p, &f, 8); memcpy(p + 8, &a, 4); memcpy(p + 12, &b, 4); }
static void rc_BindPipeline(VkCommandBuffer c, VkPipelineBindPoint bp, VkPipeline pl) {
    if (!rc_on()) { vkCmdBindPipeline(c, bp, pl); return; }
    uint8_t *p = rc_put(RC_PIPE, c, 16); uint32_t b = (uint32_t)bp; memcpy(p, &b, 4); memcpy(p + 8, &pl, 8);
}
static void rc_SetVertexInput(VkCommandBuffer c, uint32_t nb, const VkVertexInputBindingDescription2EXT *b, uint32_t na, const VkVertexInputAttributeDescription2EXT *a) {
    if (!rc_on()) { vkCmdSetVertexInputEXT(c, nb, b, na, a); return; }
    uint8_t *p = rc_put(RC_VIN, c, 8 + nb * (uint32_t)sizeof *b + na * (uint32_t)sizeof *a);
    memcpy(p, &nb, 4); memcpy(p + 4, &na, 4); if (nb) memcpy(p + 8, b, nb * sizeof *b); if (na) memcpy(p + 8 + nb * sizeof *b, a, na * sizeof *a);
}
static void rc_BindVertexBuffers(VkCommandBuffer c, uint32_t first, uint32_t n, const VkBuffer *b, const VkDeviceSize *o) {
    if (!rc_on()) { vkCmdBindVertexBuffers(c, first, n, b, o); return; }
    uint8_t *p = rc_put(RC_VB, c, 8 + 16 * n);
    memcpy(p, &first, 4); memcpy(p + 4, &n, 4); memcpy(p + 8, b, 8 * n); memcpy(p + 8 + 8 * n, o, 8 * n);
}
static void rc_PushDescriptorSet(VkCommandBuffer c, VkPipelineBindPoint bp, VkPipelineLayout lay, uint32_t set, uint32_t n, const VkWriteDescriptorSet *w) {
    uint32_t bytes = 0, plain = n <= 64;
    for (uint32_t i = 0; i < n; i++) {                    /* buffers and images only, no extension structures: anything else is made by the caller */
        if (w[i].pNext || w[i].pTexelBufferView || (!w[i].pBufferInfo && !w[i].pImageInfo) || (uint32_t)w[i].descriptorType >> 31) plain = 0;
        bytes += 16 + w[i].descriptorCount * (uint32_t)(w[i].pBufferInfo ? sizeof(VkDescriptorBufferInfo) : sizeof(VkDescriptorImageInfo));
    }
    if (!rc_on() || !plain) { rc_flush(); vkCmdPushDescriptorSetKHR(c, bp, lay, set, n, w); return; }
    uint8_t *p = rc_put(RC_PUSH, c, 24 + bytes), *q = p + 24;
    uint32_t b = (uint32_t)bp;
    memcpy(p, &b, 4); memcpy(p + 4, &set, 4); memcpy(p + 8, &n, 4); memcpy(p + 16, &lay, 8);
    for (uint32_t i = 0; i < n; i++) {
        uint32_t e[4] = {w[i].dstBinding, w[i].dstArrayElement, w[i].descriptorCount, (uint32_t)w[i].descriptorType | (w[i].pBufferInfo ? 0 : 1u << 31)};
        size_t k = w[i].descriptorCount * (w[i].pBufferInfo ? sizeof(VkDescriptorBufferInfo) : sizeof(VkDescriptorImageInfo));
        memcpy(q, e, 16); memcpy(q + 16, w[i].pBufferInfo ? (const void *)w[i].pBufferInfo : (const void *)w[i].pImageInfo, k); q += 16 + k;
    }
}
static void rc_BindDescriptorSets(VkCommandBuffer c, VkPipelineBindPoint bp, VkPipelineLayout lay, uint32_t first, uint32_t n, const VkDescriptorSet *s, uint32_t nd, const uint32_t *d) {
    if (!rc_on()) { vkCmdBindDescriptorSets(c, bp, lay, first, n, s, nd, d); return; }
    uint8_t *p = rc_put(RC_SETS, c, 24 + 8 * n + 4 * nd); uint32_t b = (uint32_t)bp;
    memcpy(p, &b, 4); memcpy(p + 4, &first, 4); memcpy(p + 8, &n, 4); memcpy(p + 12, &nd, 4); memcpy(p + 16, &lay, 8); memcpy(p + 24, s, 8 * n); if (nd) memcpy(p + 24 + 8 * n, d, 4 * nd);
}
static void rc_PushConstants(VkCommandBuffer c, VkPipelineLayout lay, VkShaderStageFlags st, uint32_t off, uint32_t size, const void *data) {
    if (!rc_on()) { vkCmdPushConstants(c, lay, st, off, size, data); return; }
    uint8_t *p = rc_put(RC_PC, c, 24 + size); uint32_t s = (uint32_t)st;
    memcpy(p, &s, 4); memcpy(p + 4, &off, 4); memcpy(p + 8, &size, 4); memcpy(p + 16, &lay, 8); memcpy(p + 24, data, size);
}
static void rc_BindIndexBuffer(VkCommandBuffer c, VkBuffer buf, VkDeviceSize off, VkIndexType t) {
    if (!rc_on()) { vkCmdBindIndexBuffer(c, buf, off, t); return; }
    uint8_t *p = rc_put(RC_IB, c, 24); uint32_t v = (uint32_t)t; memcpy(p, &v, 4); memcpy(p + 8, &buf, 8); memcpy(p + 16, &off, 8);
}
static void rc_Draw(VkCommandBuffer c, uint32_t a, uint32_t b, uint32_t d, uint32_t e) {
    if (!rc_on()) { vkCmdDraw(c, a, b, d, e); return; }
    uint32_t v[4] = {a, b, d, e}; memcpy(rc_put(RC_DRAW, c, 16), v, 16); rc_pub_draw();
}
static void rc_DrawIndexed(VkCommandBuffer c, uint32_t a, uint32_t b, uint32_t d, int32_t e, uint32_t f) {
    if (!rc_on()) { vkCmdDrawIndexed(c, a, b, d, e, f); return; }
    uint32_t v[5] = {a, b, d, (uint32_t)e, f}; memcpy(rc_put(RC_DRAWX, c, 20), v, 20); rc_pub_draw();
}
static void rc_ind(uint32_t op, VkCommandBuffer c, VkBuffer buf, VkDeviceSize off, uint32_t n, uint32_t stride) {
    uint8_t *p = rc_put(op, c, 24); memcpy(p, &n, 4); memcpy(p + 4, &stride, 4); memcpy(p + 8, &buf, 8); memcpy(p + 16, &off, 8); rc_pub_draw();
}
static void rc_DrawIndirect(VkCommandBuffer c, VkBuffer buf, VkDeviceSize off, uint32_t n, uint32_t stride) { if (!rc_on()) vkCmdDrawIndirect(c, buf, off, n, stride); else rc_ind(RC_IND, c, buf, off, n, stride); }
static void rc_DrawIndexedIndirect(VkCommandBuffer c, VkBuffer buf, VkDeviceSize off, uint32_t n, uint32_t stride) { if (!rc_on()) vkCmdDrawIndexedIndirect(c, buf, off, n, stride); else rc_ind(RC_INDX, c, buf, off, n, stride); }
static void rc_indc(uint32_t op, VkCommandBuffer c, VkBuffer buf, VkDeviceSize off, VkBuffer cb, VkDeviceSize co, uint32_t n, uint32_t stride) {
    uint8_t *p = rc_put(op, c, 40); memcpy(p, &n, 4); memcpy(p + 4, &stride, 4); memcpy(p + 8, &buf, 8); memcpy(p + 16, &off, 8); memcpy(p + 24, &cb, 8); memcpy(p + 32, &co, 8); rc_pub_draw();
}
static void rc_DrawIndirectCount(VkCommandBuffer c, VkBuffer buf, VkDeviceSize off, VkBuffer cb, VkDeviceSize co, uint32_t n, uint32_t stride) { if (!rc_on()) vkCmdDrawIndirectCount_(c, buf, off, cb, co, n, stride); else rc_indc(RC_INDC, c, buf, off, cb, co, n, stride); }
static void rc_DrawIndexedIndirectCount(VkCommandBuffer c, VkBuffer buf, VkDeviceSize off, VkBuffer cb, VkDeviceSize co, uint32_t n, uint32_t stride) { if (!rc_on()) vkCmdDrawIndexedIndirectCount_(c, buf, off, cb, co, n, stride); else rc_indc(RC_INDXC, c, buf, off, cb, co, n, stride); }
static void rc_SetViewport(VkCommandBuffer c, uint32_t first, uint32_t n, const VkViewport *v) {
    if (!rc_on()) { vkCmdSetViewport(c, first, n, v); return; }
    uint8_t *p = rc_put(RC_VP, c, 8 + n * (uint32_t)sizeof *v); memcpy(p, &first, 4); memcpy(p + 4, &n, 4); memcpy(p + 8, v, n * sizeof *v);
}
static void rc_SetScissor(VkCommandBuffer c, uint32_t first, uint32_t n, const VkRect2D *v) {
    if (!rc_on()) { vkCmdSetScissor(c, first, n, v); return; }
    uint8_t *p = rc_put(RC_SC, c, 8 + n * (uint32_t)sizeof *v); memcpy(p, &first, 4); memcpy(p + 4, &n, 4); memcpy(p + 8, v, n * sizeof *v);
}
static void rc_SetPolygonMode(VkCommandBuffer c, VkPolygonMode m) {
    if (!rc_on()) { vkCmdSetPolygonModeEXT(c, m); return; }
    uint32_t v = (uint32_t)m; memcpy(rc_put(RC_POLY, c, 4), &v, 4);
}
static void rc_SetLineWidth(VkCommandBuffer c, float w) {
    if (!rc_on()) { vkCmdSetLineWidth(c, w); return; }
    memcpy(rc_put(RC_LW, c, 4), &w, 4);
}
static void rc_SetDepthBounds(VkCommandBuffer c, float a, float b) {
    if (!rc_on()) { vkCmdSetDepthBounds(c, a, b); return; }
    float f[2] = {a, b}; memcpy(rc_put(RC_DBND, c, 8), f, 8);
}
static void rc_SetDepthBias(VkCommandBuffer c, float a, float b, float d) {
    if (!rc_on()) { vkCmdSetDepthBias(c, a, b, d); return; }
    float f[3] = {a, b, d}; memcpy(rc_put(RC_DBIAS, c, 12), f, 12);
}
static void rc_SetBlendConstants(VkCommandBuffer c, const float bc[4]) {
    if (!rc_on()) { vkCmdSetBlendConstants(c, bc); return; }
    memcpy(rc_put(RC_BC, c, 16), bc, 16);
}
static void rc_SetStencilOp(VkCommandBuffer c, VkStencilFaceFlags face, VkStencilOp fail, VkStencilOp pass, VkStencilOp dfail, VkCompareOp cmp) {
    if (!rc_on()) { vkCmdSetStencilOp(c, face, fail, pass, dfail, cmp); return; }
    uint32_t v[5] = {(uint32_t)face, (uint32_t)fail, (uint32_t)pass, (uint32_t)dfail, (uint32_t)cmp};
    memcpy(rc_put(RC_SOP, c, 20), v, 20);
}
static void rc_SetColorBlendEnable(VkCommandBuffer c, uint32_t first, uint32_t n, const VkBool32 *en) {
    if (!rc_on()) { vkCmdSetColorBlendEnableEXT(c, first, n, en); return; }
    uint8_t *p = rc_put(RC_CBE, c, 8 + n * (uint32_t)sizeof *en);
    memcpy(p, &first, 4); memcpy(p + 4, &n, 4); if (n) memcpy(p + 8, en, n * sizeof *en);
}
static void rc_SetColorBlendEquation(VkCommandBuffer c, uint32_t first, uint32_t n, const VkColorBlendEquationEXT *eq) {
    if (!rc_on()) { vkCmdSetColorBlendEquationEXT(c, first, n, eq); return; }
    uint8_t *p = rc_put(RC_CBEQ, c, 8 + n * (uint32_t)sizeof *eq);
    memcpy(p, &first, 4); memcpy(p + 4, &n, 4); if (n) memcpy(p + 8, eq, n * sizeof *eq);
}
static void rc_SetColorBlendAdvanced(VkCommandBuffer c, uint32_t first, uint32_t n, const VkColorBlendAdvancedEXT *a) {
    if (!rc_on()) { vkCmdSetColorBlendAdvancedEXT(c, first, n, a); return; }
    uint8_t *p = rc_put(RC_CBADV, c, 8 + n * (uint32_t)sizeof *a);
    memcpy(p, &first, 4); memcpy(p + 4, &n, 4); if (n) memcpy(p + 8, a, n * sizeof *a);
}
static void rc_SetColorWriteMask(VkCommandBuffer c, uint32_t first, uint32_t n, const VkColorComponentFlags *wm) {
    if (!rc_on()) { vkCmdSetColorWriteMaskEXT(c, first, n, wm); return; }
    uint8_t *p = rc_put(RC_CWM, c, 8 + n * (uint32_t)sizeof *wm);
    memcpy(p, &first, 4); memcpy(p + 4, &n, 4); if (n) memcpy(p + 8, wm, n * sizeof *wm);
}
static void rc_SetSampleMask(VkCommandBuffer c, VkSampleCountFlagBits samples, const VkSampleMask *mask) {
    if (!rc_on()) { vkCmdSetSampleMaskEXT(c, samples, mask); return; }
    uint32_t words = ((uint32_t)samples + 31u) / 32u; if (!words) words = 1;
    uint8_t *p = rc_put(RC_SMASK, c, 4 + words * (uint32_t)sizeof *mask);
    uint32_t s = (uint32_t)samples; memcpy(p, &s, 4); memcpy(p + 4, mask, words * sizeof *mask);
}
static void rc_UpdateDescriptorSetWithTemplate(VkDevice dev, VkDescriptorSet set, VkDescriptorUpdateTemplate ut, const void *data, uint32_t nbytes) {
    if (!rc_on() || !nbytes || nbytes > RC_BYTES / 4 - 24u) { vkUpdateDescriptorSetWithTemplate(dev, set, ut, data); return; }
    uint8_t *p = rc_put(RC_UPDT, VK_NULL_HANDLE, 24u + nbytes);
    memcpy(p, &set, 8); memcpy(p + 8, &ut, 8); memcpy(p + 16, &nbytes, 4); memset(p + 20, 0, 4);
    memcpy(p + 24, data, nbytes);
}
static void rc_BeginQuery(VkCommandBuffer c, VkQueryPool qp, uint32_t q, VkQueryControlFlags flags) {
    if (!rc_on()) { vkCmdBeginQuery(c, qp, q, flags); return; }
    uint8_t *p = rc_put(RC_BQUERY, c, 16);
    uint32_t fl = (uint32_t)flags;
    memcpy(p, &qp, 8); memcpy(p + 8, &q, 4); memcpy(p + 12, &fl, 4);
}
static void rc_EndQuery(VkCommandBuffer c, VkQueryPool qp, uint32_t q) {
    if (!rc_on()) { vkCmdEndQuery(c, qp, q); return; }
    uint8_t *p = rc_put(RC_EQUERY, c, 12);
    memcpy(p, &qp, 8); memcpy(p + 8, &q, 4);
}
static void rc_BeginRendering(VkCommandBuffer c, const VkRenderingInfo *ri) {
    if (!ri || (ri->colorAttachmentCount && !ri->pColorAttachments)) return;
    if (!rc_on() || ri->pNext || ri->colorAttachmentCount > 8) goto sync;
    for (uint32_t i = 0; i < ri->colorAttachmentCount; i++) if (ri->pColorAttachments[i].pNext) goto sync;
    if ((ri->pDepthAttachment && ri->pDepthAttachment->pNext) || (ri->pStencilAttachment && ri->pStencilAttachment->pNext)) goto sync;
    uint32_t hasDS = (ri->pDepthAttachment ? 1u : 0u) | (ri->pStencilAttachment ? 2u : 0u);
    uint32_t natt = ri->colorAttachmentCount + (ri->pDepthAttachment ? 1u : 0u) + (ri->pStencilAttachment ? 1u : 0u);
    RcBeginR br = {ri->flags, ri->renderArea, ri->layerCount, ri->viewMask, ri->colorAttachmentCount, hasDS, 0};
    uint8_t *p = rc_put(RC_BEGINR, c, (uint32_t)sizeof(RcBeginR) + natt * (uint32_t)sizeof(VkRenderingAttachmentInfo));
    memcpy(p, &br, sizeof br);
    uint8_t *q = p + sizeof br;
    if (ri->colorAttachmentCount) { size_t k = ri->colorAttachmentCount * sizeof(VkRenderingAttachmentInfo); memcpy(q, ri->pColorAttachments, k); q += k; }
    if (ri->pDepthAttachment) { memcpy(q, ri->pDepthAttachment, sizeof(VkRenderingAttachmentInfo)); q += sizeof(VkRenderingAttachmentInfo); }
    if (ri->pStencilAttachment) { memcpy(q, ri->pStencilAttachment, sizeof(VkRenderingAttachmentInfo)); }
    return;
sync:
    rc_flush(); vkCmdBeginRendering(c, ri);
}
static void rc_EndRendering(VkCommandBuffer c) {
    if (!rc_on()) { vkCmdEndRendering(c); return; }
    rc_put(RC_ENDR, c, 0);
    rc_pub();
}
static void rc_PipelineBarrier(VkCommandBuffer c, VkPipelineStageFlags src, VkPipelineStageFlags dst, VkDependencyFlags dep,
                               uint32_t nm, const VkMemoryBarrier *pm, uint32_t nb, const VkBufferMemoryBarrier *pb, uint32_t ni, const VkImageMemoryBarrier *pi) {
    if ((nm && !pm) || (nb && !pb) || (ni && !pi)) return;
    if (!rc_on() || nm > 8 || nb > 8 || ni > 8) goto sync;
    for (uint32_t i = 0; i < nm; i++) if (pm[i].pNext) goto sync;
    for (uint32_t i = 0; i < nb; i++) if (pb[i].pNext) goto sync;
    for (uint32_t i = 0; i < ni; i++) if (pi[i].pNext) goto sync;
    uint32_t nbytes = 24u + nm * (uint32_t)sizeof(VkMemoryBarrier) + nb * (uint32_t)sizeof(VkBufferMemoryBarrier) + ni * (uint32_t)sizeof(VkImageMemoryBarrier);
    uint8_t *p = rc_put(RC_BARRIER, c, nbytes);
    uint32_t hdr[6] = {(uint32_t)src, (uint32_t)dst, (uint32_t)dep, nm, nb, ni};
    memcpy(p, hdr, 24);
    uint8_t *q = p + 24;
    if (nm) { size_t k = nm * sizeof(VkMemoryBarrier); memcpy(q, pm, k); q += k; }
    if (nb) { size_t k = nb * sizeof(VkBufferMemoryBarrier); memcpy(q, pb, k); q += k; }
    if (ni) { size_t k = ni * sizeof(VkImageMemoryBarrier); memcpy(q, pi, k); }
    rc_pub_bytes();
    return;
sync:
    rc_flush(); vkCmdPipelineBarrier(c, src, dst, dep, nm, pm, nb, pb, ni, pi);
}
static void rc_ClearAttachments(VkCommandBuffer c, uint32_t na, const VkClearAttachment *pa, uint32_t nr, const VkClearRect *pr) {
    if (!na || !pa || !nr || !pr) return;
    if (!rc_on() || na > 16 || nr > 16) {
        rc_flush(); vkCmdClearAttachments(c, na, pa, nr, pr); return;
    }
    uint8_t *p = rc_put(RC_CLRA, c, 8u + na * (uint32_t)sizeof(VkClearAttachment) + nr * (uint32_t)sizeof(VkClearRect));
    uint32_t hdr[2] = {na, nr};
    memcpy(p, hdr, 8);
    uint8_t *q = p + 8;
    size_t ka = na * sizeof(VkClearAttachment); memcpy(q, pa, ka); q += ka;
    memcpy(q, pr, nr * sizeof(VkClearRect));
    rc_pub_bytes();
}
static void rc_Dispatch(VkCommandBuffer c, uint32_t gx, uint32_t gy, uint32_t gz) {
    if (!rc_on()) { vkCmdDispatch(c, gx, gy, gz); return; }
    uint32_t v[3] = {gx, gy, gz};
    memcpy(rc_put(RC_DISPATCH, c, 12), v, 12);
    rc_pub();
}
static void rc_CopyBuffer(VkCommandBuffer c, VkBuffer src, VkBuffer dst, uint32_t n, const VkBufferCopy *r) {
    if (!n || !r) return;
    if (!rc_on() || n > 64) { rc_flush(); vkCmdCopyBuffer(c, src, dst, n, r); return; }
    uint8_t *p = rc_put(RC_COPY_BUF, c, 24u + n * (uint32_t)sizeof(VkBufferCopy));
    memcpy(p, &src, 8); memcpy(p + 8, &dst, 8); memcpy(p + 16, &n, 4); memset(p + 20, 0, 4);
    memcpy(p + 24, r, n * sizeof(VkBufferCopy));
    rc_pub_bytes();
}
static void rc_UpdateBuffer(VkCommandBuffer c, VkBuffer dst, VkDeviceSize off, VkDeviceSize size, const void *data) {
    if (!size || !data) return;
    if (!rc_on() || size > 256u) { rc_flush(); vkCmdUpdateBuffer(c, dst, off, size, data); return; }
    uint32_t sz = (uint32_t)size;
    uint8_t *p = rc_put(RC_UPD_BUF, c, 24u + sz);
    memcpy(p, &dst, 8); memcpy(p + 8, &off, 8); memcpy(p + 16, &sz, 4); memset(p + 20, 0, 4);
    memcpy(p + 24, data, sz);
    rc_pub_bytes();
}
static void rc_CopyBufferToImage(VkCommandBuffer c, VkBuffer src, VkImage dst, VkImageLayout lay, uint32_t n, const VkBufferImageCopy *r) {
    if (!n || !r) return;
    if (!rc_on() || n > 64) { rc_flush(); vkCmdCopyBufferToImage(c, src, dst, lay, n, r); return; }
    uint32_t l = (uint32_t)lay;
    uint8_t *p = rc_put(RC_COPY_B2I, c, 24u + n * (uint32_t)sizeof(VkBufferImageCopy));
    memcpy(p, &src, 8); memcpy(p + 8, &dst, 8); memcpy(p + 16, &l, 4); memcpy(p + 20, &n, 4);
    memcpy(p + 24, r, n * sizeof(VkBufferImageCopy));
    rc_pub_bytes();
}
static void rc_CopyImageToBuffer(VkCommandBuffer c, VkImage src, VkImageLayout lay, VkBuffer dst, uint32_t n, const VkBufferImageCopy *r) {
    if (!n || !r) return;
    if (!rc_on() || n > 64) { rc_flush(); vkCmdCopyImageToBuffer(c, src, lay, dst, n, r); return; }
    uint32_t l = (uint32_t)lay;
    uint8_t *p = rc_put(RC_COPY_I2B, c, 24u + n * (uint32_t)sizeof(VkBufferImageCopy));
    memcpy(p, &src, 8); memcpy(p + 8, &dst, 8); memcpy(p + 16, &l, 4); memcpy(p + 20, &n, 4);
    memcpy(p + 24, r, n * sizeof(VkBufferImageCopy));
    rc_pub_bytes();
}
static void rc_CopyImage(VkCommandBuffer c, VkImage src, VkImageLayout sl, VkImage dst, VkImageLayout dl, uint32_t n, const VkImageCopy *r) {
    if (!n || !r) return;
    if (!rc_on() || n > 64) { rc_flush(); vkCmdCopyImage(c, src, sl, dst, dl, n, r); return; }
    uint32_t u[4] = {(uint32_t)sl, (uint32_t)dl, n, 0};
    uint8_t *p = rc_put(RC_COPY_IMG, c, 32u + n * (uint32_t)sizeof(VkImageCopy));
    memcpy(p, &src, 8); memcpy(p + 8, &dst, 8); memcpy(p + 16, u, 16);
    memcpy(p + 32, r, n * sizeof(VkImageCopy));
    rc_pub_bytes();
}
static void rc_BlitImage(VkCommandBuffer c, VkImage src, VkImageLayout sl, VkImage dst, VkImageLayout dl, uint32_t n, const VkImageBlit *r, VkFilter filt) {
    if (!n || !r) return;
    if (!rc_on() || n > 64) { rc_flush(); vkCmdBlitImage(c, src, sl, dst, dl, n, r, filt); return; }
    uint32_t u[4] = {(uint32_t)sl, (uint32_t)dl, (uint32_t)filt, n};
    uint8_t *p = rc_put(RC_BLIT_IMG, c, 32u + n * (uint32_t)sizeof(VkImageBlit));
    memcpy(p, &src, 8); memcpy(p + 8, &dst, 8); memcpy(p + 16, u, 16);
    memcpy(p + 32, r, n * sizeof(VkImageBlit));
    rc_pub_bytes();
}
static void rc_ClearColorImage(VkCommandBuffer c, VkImage img, VkImageLayout lay, const VkClearColorValue *cv, uint32_t n, const VkImageSubresourceRange *r) {
    if (!cv || !n || !r) return;
    if (!rc_on() || n > 64) { rc_flush(); vkCmdClearColorImage(c, img, lay, cv, n, r); return; }
    uint32_t u[2] = {(uint32_t)lay, n};
    uint8_t *p = rc_put(RC_CLR_COL, c, 32u + n * (uint32_t)sizeof(VkImageSubresourceRange));
    memcpy(p, &img, 8); memcpy(p + 8, u, 8); memcpy(p + 16, cv, sizeof *cv);
    memcpy(p + 32, r, n * sizeof(VkImageSubresourceRange));
    rc_pub_bytes();
}
static void rc_ClearDepthStencilImage(VkCommandBuffer c, VkImage img, VkImageLayout lay, const VkClearDepthStencilValue *cv, uint32_t n, const VkImageSubresourceRange *r) {
    if (!cv || !n || !r) return;
    if (!rc_on() || n > 64) { rc_flush(); vkCmdClearDepthStencilImage(c, img, lay, cv, n, r); return; }
    uint32_t u[2] = {(uint32_t)lay, n};
    uint8_t *p = rc_put(RC_CLR_DS, c, 24u + n * (uint32_t)sizeof(VkImageSubresourceRange));
    memcpy(p, &img, 8); memcpy(p + 8, u, 8); memcpy(p + 16, cv, sizeof *cv);
    memcpy(p + 24, r, n * sizeof(VkImageSubresourceRange));
    rc_pub_bytes();
}
static void rc_ResolveImage(VkCommandBuffer c, VkImage src, VkImageLayout sl, VkImage dst, VkImageLayout dl, uint32_t n, const VkImageResolve *r) {
    if (!n || !r) return;
    if (!rc_on() || n > 64) { rc_flush(); vkCmdResolveImage(c, src, sl, dst, dl, n, r); return; }
    uint32_t u[4] = {(uint32_t)sl, (uint32_t)dl, n, 0};
    uint8_t *p = rc_put(RC_RESOLVE_IMG, c, 32u + n * (uint32_t)sizeof(VkImageResolve));
    memcpy(p, &src, 8); memcpy(p + 8, &dst, 8); memcpy(p + 16, u, 16);
    memcpy(p + 32, r, n * sizeof(VkImageResolve));
    rc_pub_bytes();
}
static void rc_WriteTimestamp(VkCommandBuffer c, VkPipelineStageFlagBits st, VkQueryPool qp, uint32_t q) {
    if (!rc_on()) { vkCmdWriteTimestamp(c, st, qp, q); return; }
    uint32_t u[2] = {(uint32_t)st, q};
    uint8_t *p = rc_put(RC_WR_TS, c, 16);
    memcpy(p, &qp, 8); memcpy(p + 8, u, 8);
    rc_pub_bytes();
}
static void rc_ResetQueryPool(VkCommandBuffer c, VkQueryPool qp, uint32_t first, uint32_t count) {
    if (!rc_on()) { vkCmdResetQueryPool(c, qp, first, count); return; }
    uint32_t u[2] = {first, count};
    uint8_t *p = rc_put(RC_RST_QP, c, 16);
    memcpy(p, &qp, 8); memcpy(p + 8, u, 8);
    rc_pub_bytes();
}
static void rc_SlotBegin(VkDescriptorSet *buf_sets, uint32_t buf_cap, VkDescriptorSet *tex_sets, uint32_t tex_cap,
                         uint8_t dsh_en, uint8_t has_db, uint8_t has_dc, uint8_t has_a2c, uint8_t has_vids, uint8_t max_col) {
    if (!rc_on()) return;
    RcSlotCfg sc = {buf_sets, tex_sets, buf_cap, tex_cap, 0, 0, dsh_en, has_db, has_dc, has_a2c, has_vids, max_col, {0, 0}};
    memcpy(rc_put(RC_SLOT_BEGIN, VK_NULL_HANDLE, (uint32_t)sizeof sc), &sc, sizeof sc);
    g_rc_vi_ok = 0;
    g_rc_need_dyn = 1;
}
static void rc_SlotSets(VkDescriptorSet *buf_sets, uint32_t buf_cap, uint32_t buf_used,
                        VkDescriptorSet *tex_sets, uint32_t tex_cap, uint32_t tex_used) {
    if (!rc_on()) return;
    RcSlotCfg sc = {buf_sets, tex_sets, buf_cap, tex_cap, buf_used, tex_used, 0, 0, 0, 0, 0, 0, {0, 0}};
    memcpy(rc_put(RC_SLOT_SETS, VK_NULL_HANDLE, (uint32_t)sizeof sc), &sc, sizeof sc);
}
static void rc_Forget(void) {
    if (g_rc_on <= 0) return;
    rc_put(RC_FORGET, VK_NULL_HANDLE, 0);
    g_rc_vi_ok = 0;
    g_rc_need_dyn = 1;
}
static void rc_BindIndexBufferSh(VkCommandBuffer c, VkBuffer buf, VkDeviceSize off, VkIndexType t) {
    if (!rc_on()) { vkCmdBindIndexBuffer(c, buf, off, t); return; }
    uint8_t *p = rc_put(RC_IB_SH, c, 24);
    uint32_t v = (uint32_t)t;
    memcpy(p, &v, 4); memset(p + 4, 0, 4); memcpy(p + 8, &buf, 8); memcpy(p + 16, &off, 8);
}
static void rc_DrawPack(VkCommandBuffer c, const RcDrawPack *pk,
                        const DynSh *dyn, const DynSh3 *dyn3,
                        const VkVertexInputBindingDescription2EXT *vbd, const VkVertexInputAttributeDescription2EXT *vad,
                        const VkBuffer *vb, const VkDeviceSize *vo,
                        const BufRef *bufs, const DTex *dtex,
                        const RcDrawTail *dt) {
    uint32_t fl = pk->flags;
    uint32_t dyn_sz = (fl & RCDP_DYN) ? (uint32_t)((sizeof(DynSh) + 7u) & ~7u) : 0u;
    uint32_t dyn3_sz = (fl & RCDP_DYN3) ? (uint32_t)((sizeof(DynSh3) + 7u) & ~7u) : 0u;
    uint32_t bsz = (fl & RCDP_VI) ? (uint32_t)pk->vnb * (uint32_t)sizeof(*vbd) : 0u;
    uint32_t asz = (fl & RCDP_VI) ? (uint32_t)pk->vna * (uint32_t)sizeof(*vad) : 0u;
    uint32_t vi_sz = (fl & RCDP_VI) ? ((bsz + asz + 7u) & ~7u) : 0u;
    uint32_t vb_sz = (fl & RCDP_VB) ? 16u * pk->vnb : 0u;
    uint32_t b0_sz = (fl & RCDP_SET0) ? (uint32_t)pk->nbuf * (uint32_t)sizeof(BufRef) : 0u;
    uint32_t t1_sz = (fl & RCDP_SET1) ? (uint32_t)pk->ndtex * (uint32_t)sizeof(DTex) : 0u;
    uint32_t dt_sz = (fl & (RCDP_DRAW | RCDP_DRAW_IDX)) ? (uint32_t)sizeof(RcDrawTail) : 0u;
    uint32_t total = (uint32_t)sizeof(RcDrawPack) + dyn_sz + dyn3_sz + vi_sz + vb_sz + b0_sz + t1_sz + dt_sz;
    uint8_t *p = rc_put(RC_DRAW_PACK, c, total);
    memcpy(p, pk, sizeof *pk);
    uint8_t *q = p + sizeof *pk;
    if (dyn_sz) { memcpy(q, dyn, sizeof *dyn); q += dyn_sz; }
    if (dyn3_sz) { memcpy(q, dyn3, sizeof *dyn3); q += dyn3_sz; }
    if (vi_sz) {
        if (bsz) memcpy(q, vbd, bsz);
        if (asz) memcpy(q + bsz, vad, asz);
        q += vi_sz;
    }
    if (vb_sz) {
        memcpy(q, vb, 8u * pk->vnb);
        memcpy(q + 8u * pk->vnb, vo, 8u * pk->vnb);
        q += vb_sz;
    }
    if (b0_sz) { memcpy(q, bufs, b0_sz); q += b0_sz; }
    if (t1_sz) { memcpy(q, dtex, t1_sz); q += t1_sz; }
    if (dt_sz) { memcpy(q, dt, sizeof *dt); rc_pub_draw(); }
}
/* the hot calls go to the queue */
#define vkCmdBindPipeline(...) rc_BindPipeline(__VA_ARGS__)
#define vkCmdSetVertexInputEXT(...) rc_SetVertexInput(__VA_ARGS__)
#define vkCmdBindVertexBuffers(...) rc_BindVertexBuffers(__VA_ARGS__)
#define vkCmdPushDescriptorSetKHR(...) rc_PushDescriptorSet(__VA_ARGS__)
#define vkCmdBindDescriptorSets(...) rc_BindDescriptorSets(__VA_ARGS__)
#define vkCmdPushConstants(...) rc_PushConstants(__VA_ARGS__)
#define vkCmdBindIndexBuffer(...) rc_BindIndexBuffer(__VA_ARGS__)
#define vkCmdDraw(...) rc_Draw(__VA_ARGS__)
#define vkCmdDrawIndexed(...) rc_DrawIndexed(__VA_ARGS__)
#define vkCmdDrawIndirect(...) rc_DrawIndirect(__VA_ARGS__)
#define vkCmdDrawIndexedIndirect(...) rc_DrawIndexedIndirect(__VA_ARGS__)
#define vkCmdDrawIndirectCount_(...) rc_DrawIndirectCount(__VA_ARGS__)
#define vkCmdDrawIndexedIndirectCount_(...) rc_DrawIndexedIndirectCount(__VA_ARGS__)
#define vkCmdSetViewport(...) rc_SetViewport(__VA_ARGS__)
#define vkCmdSetScissor(...) rc_SetScissor(__VA_ARGS__)
#define vkCmdSetPolygonModeEXT(...) rc_SetPolygonMode(__VA_ARGS__)
#define vkCmdSetLineWidth(...) rc_SetLineWidth(__VA_ARGS__)
#define vkCmdSetDepthBounds(...) rc_SetDepthBounds(__VA_ARGS__)
#define vkCmdSetDepthBias(...) rc_SetDepthBias(__VA_ARGS__)
#define vkCmdSetBlendConstants(...) rc_SetBlendConstants(__VA_ARGS__)
#define vkCmdSetStencilOp(...) rc_SetStencilOp(__VA_ARGS__)
#define vkCmdSetColorBlendEnableEXT(...) rc_SetColorBlendEnable(__VA_ARGS__)
#define vkCmdSetColorBlendEquationEXT(...) rc_SetColorBlendEquation(__VA_ARGS__)
#define vkCmdSetColorBlendAdvancedEXT(...) rc_SetColorBlendAdvanced(__VA_ARGS__)
#define vkCmdSetColorWriteMaskEXT(...) rc_SetColorWriteMask(__VA_ARGS__)
#define vkCmdSetSampleMaskEXT(...) rc_SetSampleMask(__VA_ARGS__)
#define vkCmdBeginQuery(...) rc_BeginQuery(__VA_ARGS__)
#define vkCmdEndQuery(...) rc_EndQuery(__VA_ARGS__)
#define vkCmdBeginRendering(...) rc_BeginRendering(__VA_ARGS__)
#define vkCmdEndRendering(...) rc_EndRendering(__VA_ARGS__)
#define vkCmdPipelineBarrier(...) rc_PipelineBarrier(__VA_ARGS__)
#define vkCmdClearAttachments(...) rc_ClearAttachments(__VA_ARGS__)
#define vkCmdDispatch(...) rc_Dispatch(__VA_ARGS__)
#define vkCmdCopyBuffer(...) rc_CopyBuffer(__VA_ARGS__)
#define vkCmdUpdateBuffer(...) rc_UpdateBuffer(__VA_ARGS__)
#define vkCmdCopyBufferToImage(...) rc_CopyBufferToImage(__VA_ARGS__)
#define vkCmdCopyImageToBuffer(...) rc_CopyImageToBuffer(__VA_ARGS__)
#define vkCmdCopyImage(...) rc_CopyImage(__VA_ARGS__)
#define vkCmdBlitImage(...) rc_BlitImage(__VA_ARGS__)
#define vkCmdClearColorImage(...) rc_ClearColorImage(__VA_ARGS__)
#define vkCmdClearDepthStencilImage(...) rc_ClearDepthStencilImage(__VA_ARGS__)
#define vkCmdResolveImage(...) rc_ResolveImage(__VA_ARGS__)
#define vkCmdWriteTimestamp(...) rc_WriteTimestamp(__VA_ARGS__)
#define vkCmdResetQueryPool(...) rc_ResetQueryPool(__VA_ARGS__)
#define vkCmdSetPrimitiveTopology(c, v) rc_g1((RcG1)vkCmdSetPrimitiveTopology, c, (uint32_t)(v))
#define vkCmdSetPrimitiveRestartEnable(c, v) rc_g1((RcG1)vkCmdSetPrimitiveRestartEnable, c, (uint32_t)(v))
#define vkCmdSetCullMode(c, v) rc_g1((RcG1)vkCmdSetCullMode, c, (uint32_t)(v))
#define vkCmdSetFrontFace(c, v) rc_g1((RcG1)vkCmdSetFrontFace, c, (uint32_t)(v))
#define vkCmdSetDepthTestEnable(c, v) rc_g1((RcG1)vkCmdSetDepthTestEnable, c, (uint32_t)(v))
#define vkCmdSetDepthWriteEnable(c, v) rc_g1((RcG1)vkCmdSetDepthWriteEnable, c, (uint32_t)(v))
#define vkCmdSetDepthCompareOp(c, v) rc_g1((RcG1)vkCmdSetDepthCompareOp, c, (uint32_t)(v))
#define vkCmdSetDepthBiasEnable(c, v) rc_g1((RcG1)vkCmdSetDepthBiasEnable, c, (uint32_t)(v))
#define vkCmdSetStencilTestEnable(c, v) rc_g1((RcG1)vkCmdSetStencilTestEnable, c, (uint32_t)(v))
#define vkCmdSetRasterizerDiscardEnable(c, v) rc_g1((RcG1)vkCmdSetRasterizerDiscardEnable, c, (uint32_t)(v))
#define vkCmdSetDepthBoundsTestEnable(c, v) rc_g1((RcG1)vkCmdSetDepthBoundsTestEnable, c, (uint32_t)(v))
#define vkCmdSetAlphaToCoverageEnableEXT(c, v) rc_g1((RcG1)vkCmdSetAlphaToCoverageEnableEXT, c, (uint32_t)(v))
#define vkCmdSetDepthClampEnableEXT(c, v) rc_g1((RcG1)vkCmdSetDepthClampEnableEXT, c, (uint32_t)(v))
#define vkCmdSetStencilCompareMask(c, a, b) rc_g2((RcG2)vkCmdSetStencilCompareMask, c, (uint32_t)(a), (uint32_t)(b))
#define vkCmdSetStencilWriteMask(c, a, b) rc_g2((RcG2)vkCmdSetStencilWriteMask, c, (uint32_t)(a), (uint32_t)(b))
#define vkCmdSetStencilReference(c, a, b) rc_g2((RcG2)vkCmdSetStencilReference, c, (uint32_t)(a), (uint32_t)(b))
/* every other call that records into, begins, ends or resets a command buffer waits for the queue first */
#define vkCmdBeginRenderPass(...) (rc_flush(), vkCmdBeginRenderPass(__VA_ARGS__))
#define vkCmdEndRenderPass(...) (rc_flush(), vkCmdEndRenderPass(__VA_ARGS__))
#define vkCmdSetCheckpointNV_(...) (rc_flush(), vkCmdSetCheckpointNV_(__VA_ARGS__))
#define vkCmdWriteBufferMarkerAMD_(...) (rc_flush(), vkCmdWriteBufferMarkerAMD_(__VA_ARGS__))
#define vkBeginCommandBuffer(...) (rc_flush(), vkBeginCommandBuffer(__VA_ARGS__))
#define vkEndCommandBuffer(...) (rc_flush(), vkEndCommandBuffer(__VA_ARGS__))
#define vkResetCommandBuffer(...) (rc_flush(), vkResetCommandBuffer(__VA_ARGS__))
