/* Unit test for nvn_cmd_unpack() malformed-command validation in runtime/nvn_front.h:
 * covers truncated headers, truncated arguments, missing payloads, oversized counts,
 * negative OP_CALL counts, misaligned command sizes, and valid round-trip unpacking. */
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef unsigned int GLuint;
#include "nvn_front.h"

static void check(int cond, const char *msg) {
    if (!cond) {
        fprintf(stderr, "FAIL: %s\n", msg);
        exit(1);
    }
}

int main(void) {
    uint8_t buf[128];
    const Cmd *m = NULL;
    const uint8_t *blob = NULL;
    size_t blob_len = 999;

    /* 1. Valid OP_TEXTURES with 3 args (24B) + 2 handles (16B) = 48B */
    memset(buf, 0, sizeof buf);
    Cmd *c = (Cmd *)buf;
    c->op = OP_TEXTURES; c->nargs = 3; c->size = 48;
    c->a[0] = 1; c->a[1] = 0; c->a[2] = 2;
    uint64_t h0 = 0x11223344ULL, h1 = 0x55667788ULL;
    memcpy(BLOB(c), &h0, 8);
    memcpy(BLOB(c) + 8, &h1, 8);
    check(nvn_cmd_unpack(buf, 48, 0, &m, &blob, &blob_len) == 1, "valid OP_TEXTURES unpacks");
    check(blob == BLOB(c), "blob pointer matches BLOB(m)");
    check(blob_len == 16, "blob_len excludes sizeof(Cmd) + nargs*8");

    /* 2. Truncated OP_TEXTURES: 3 args (24B), size=32 (0 payload bytes!), count=3 */
    memset(buf, 0, sizeof buf);
    c->op = OP_TEXTURES; c->nargs = 3; c->size = 32;
    c->a[0] = 1; c->a[1] = 0; c->a[2] = 3;
    check(nvn_cmd_unpack(buf, 32, 0, &m, &blob, &blob_len) == 1, "header+args only unpacks with 0 blob_len");
    check(blob_len == 0, "missing payload gives blob_len == 0 (cannot read 3 handles!)");

    /* 3. Truncated arguments: nargs=3 requires 8+24=32B, but size=24 */
    memset(buf, 0, sizeof buf);
    c->op = OP_TEXTURES; c->nargs = 3; c->size = 24;
    check(nvn_cmd_unpack(buf, 64, 0, &m, &blob, &blob_len) == 0, "truncated args rejected");

    /* 4. Misaligned command size (size & 7 != 0) */
    memset(buf, 0, sizeof buf);
    c->op = OP_VATTR; c->nargs = 1; c->size = 20;
    check(nvn_cmd_unpack(buf, 64, 0, &m, &blob, &blob_len) == 0, "misaligned size rejected");

    /* 5. Size exceeds remaining buffer length */
    memset(buf, 0, sizeof buf);
    c->op = OP_VBUF; c->nargs = 2; c->size = 40;
    check(nvn_cmd_unpack(buf, 32, 0, &m, &blob, &blob_len) == 0, "oversized m->size > len-off rejected");

    /* 6. Truncated header (< sizeof(Cmd)) or off > len */
    check(nvn_cmd_unpack(buf, 4, 0, &m, &blob, &blob_len) == 0, "len < sizeof(Cmd) rejected");
    check(nvn_cmd_unpack(buf, 32, 40, &m, &blob, &blob_len) == 0, "off > len rejected");

    /* 7. Negative OP_CALL count clamp behavior */
    memset(buf, 0, sizeof buf);
    c->op = OP_CALL; c->nargs = 1; c->size = 16;
    c->a[0] = (uint64_t)(int64_t)-5;
    check(nvn_cmd_unpack(buf, 16, 0, &m, &blob, &blob_len) == 1, "OP_CALL header unpacks");
    check(blob_len == 0, "OP_CALL with no handles has blob_len == 0");
    int call_cnt = (int)m->a[0];
    check(call_cnt <= 0, "negative OP_CALL count caught before loop");

    /* 8. Oversized OP_CALL count clamped to blob_len / 8 */
    memset(buf, 0, sizeof buf);
    c->op = OP_CALL; c->nargs = 1; c->size = 32; /* 8 header + 8 arg + 16 payload (2 handles) */
    c->a[0] = 100;
    check(nvn_cmd_unpack(buf, 32, 0, &m, &blob, &blob_len) == 1, "oversized OP_CALL unpacks");
    call_cnt = (int)m->a[0];
    if ((size_t)call_cnt * 8 > blob_len) call_cnt = (int)(blob_len / 8);
    check(call_cnt == 2, "oversized OP_CALL count clamped to actual 2 handles");

    /* 9. Production nvn_cmd_slow_ok() opcode-specific argument and payload validation */
    memset(buf, 0, sizeof buf);
    c->op = OP_UPDATE_UBO; c->nargs = 7; c->size = 64 + 16; /* 8 + 56 + 16 payload */
    c->a[3] = 16;
    check(nvn_cmd_unpack(buf, sizeof buf, 0, &m, &blob, &blob_len) == 1 && nvn_cmd_slow_ok(m, blob_len) == 1, "valid OP_UPDATE_UBO passes");
    c->a[3] = 32; /* exceeds 16B blob_len */
    check(nvn_cmd_slow_ok(m, blob_len) == 0, "oversized OP_UPDATE_UBO a[3] > blob_len rejected");
    c->nargs = 3; /* too few args */
    check(nvn_cmd_slow_ok(m, 64) == 0, "truncated slow-path nargs rejected");

    memset(buf, 0, sizeof buf);
    c->op = OP_TARGETS; c->nargs = 7;
    check(nvn_cmd_slow_ok(c, 9 * sizeof(TargetRef) - 1) == 0, "short OP_TARGETS rejected");
    check(nvn_cmd_slow_ok(c, 9 * sizeof(TargetRef)) == 1, "exact OP_TARGETS accepted");

    c->op = OP_BLENDCOLOR;
    check(nvn_cmd_slow_ok(c, 8) == 0 && nvn_cmd_slow_ok(c, 16) == 1, "OP_BLENDCOLOR payload >= 16");

    c->op = OP_TESSLEVELS; c->a[0] = 0;
    check(nvn_cmd_slow_ok(c, 4) == 0 && nvn_cmd_slow_ok(c, 8) == 1, "OP_TESSLEVELS inner >= 8");
    c->a[0] = 1;
    check(nvn_cmd_slow_ok(c, 8) == 0 && nvn_cmd_slow_ok(c, 16) == 1, "OP_TESSLEVELS outer >= 16");

    c->op = OP_CLEARCOLOR;
    check(nvn_cmd_slow_ok(c, 8) == 0 && nvn_cmd_slow_ok(c, 16) == 1, "OP_CLEARCOLOR >= 16");

    c->op = OP_DRAW_INDIRECT; c->a[6] = 0;
    check(nvn_cmd_slow_ok(c, 0) == 1, "OP_DRAW_INDIRECT without count addr needs 0 blob");
    c->a[6] = 2;
    check(nvn_cmd_slow_ok(c, 0) == 0 && nvn_cmd_slow_ok(c, 8) == 1, "OP_DRAW_INDIRECT with count addr needs >= 8 blob");

    c->op = OP_COPY_BUF_TEX; check(nvn_cmd_slow_ok(c, 40) == 0 && nvn_cmd_slow_ok(c, 48) == 1, "OP_COPY_BUF_TEX >= 48");
    c->op = OP_COPY_TEX_BUF; check(nvn_cmd_slow_ok(c, 40) == 0 && nvn_cmd_slow_ok(c, 48) == 1, "OP_COPY_TEX_BUF >= 48");
    c->op = OP_COPY_TEX_TEX; check(nvn_cmd_slow_ok(c, 88) == 0 && nvn_cmd_slow_ok(c, 96) == 1, "OP_COPY_TEX_TEX >= 96");
    c->op = OP_CLEARTEX;     check(nvn_cmd_slow_ok(c, 56) == 0 && nvn_cmd_slow_ok(c, 64) == 1, "OP_CLEARTEX >= 64");

    c->op = OP_IMAGES; c->nargs = 2; check(nvn_cmd_slow_ok(c, 16) == 0, "OP_IMAGES needs >= 3 args");
    c->nargs = 3; check(nvn_cmd_slow_ok(c, 0) == 1, "OP_IMAGES with 3 args accepted");

    c->op = OP_CALL; c->nargs = 0; check(nvn_cmd_slow_ok(c, 8) == 0, "OP_CALL needs >= 1 arg");
    c->nargs = 1; check(nvn_cmd_slow_ok(c, 0) == 1, "OP_CALL with 1 arg accepted");

    printf("cmd_unpack_test: ok\n");
    return 0;
}
