//! Frame rates above 60 (Witch Time's docs/STATUS.md, "Frame rates above 60"): the game's per-frame accumulations, found by their
//! form in the machine code. A site is a load of a field, an add or subtract on the loaded value (an immediate, a
//! register, a float register) and a store of the result to the same field ([Xn + off]), in straight-line code (a
//! conditional branch between them is allowed, also one taken to the add) with Xn unchanged. The census (AGBUILD_FPS_CENSUS=1 at lift time, then a
//! run with AG_FPS_CENSUS=<file>, at 60 and at above 60) records what each visit adds: a site that adds as much per
//! visit at 120 as at 60 is frame-locked; one that adds half as much takes the frame's time already. Many sites are
//! not timers (loop counters in memory, reference counts): the frame-locked ones are read one by one.

use super::Image;
use crate::util::{bits, sext};

#[derive(Clone, Copy, Debug, PartialEq)]
pub enum Kind {
    /// integer field of 1 / 2 / 4 bytes, + or - an immediate (delta: the signed amount)
    Int { size: u32, delta: i32 },
    /// integer field + or - a register
    IntReg { size: u32 },
    /// float field, +1.0 or -1.0
    F1 { delta: i32 },
    /// float field + or - a float register
    FReg,
}

#[derive(Clone, Copy, Debug)]
pub struct Site {
    pub load: i64,
    pub op: i64,
    pub store: i64,
    /// the field is x[base] + off at the op and at the store
    pub base: u32,
    pub off: i64,
    pub kind: Kind,
    /// the register holding the loaded value at the op; F1: the register holding the +/-1.0
    pub val: u32,
    pub one: u32,
    /// the register stored (the op's result, or a CSEL's that takes it)
    pub src: u32,
}

/// a load or store of a general (fp = false) or SIMD&FP register with a base register and an immediate offset:
/// (is_load, fp, size in bytes, rt, rn, offset); pre/post-index forms are not taken (they write the base)
fn ldst(w: u32) -> Option<(bool, bool, u32, u32, u32, i64)> {
    let (rt, rn) = (w & 31, (w >> 5) & 31);
    let size = 1u32 << (w >> 30);
    let fp = bits(w, 26, 26) == 1;
    let opc = bits(w, 23, 22);
    if bits(w, 29, 27) != 0b111 {
        return None;
    }
    let load = match opc {
        0 => false,
        1 => true,
        _ => return None, // sign-extending loads, 128-bit q forms
    };
    if bits(w, 25, 24) == 0b01 {
        // unsigned offset, scaled
        return Some((load, fp, size, rt, rn, (bits(w, 21, 10) * size) as i64));
    }
    if bits(w, 25, 24) == 0b00 && bits(w, 21, 21) == 0 && bits(w, 11, 10) == 0 {
        // unscaled (LDUR / STUR)
        return Some((load, fp, size, rt, rn, sext(bits(w, 20, 12) as i64, 9)));
    }
    None
}

/// ADD / SUB / ADDS / SUBS (immediate, 32-bit, no shift) Wd, Wn, #imm: (rd, rn, +imm / -imm)
fn addsub_imm(w: u32) -> Option<(u32, u32, i32)> {
    let imm = bits(w, 21, 10) as i32;
    if w & 0x9f800000 != 0x11000000 || bits(w, 22, 22) != 0 || imm == 0 || w & 31 == 31 {
        return None;
    }
    Some((w & 31, (w >> 5) & 31, if bits(w, 30, 30) == 1 { -imm } else { imm }))
}

/// ADD / SUB / ADDS / SUBS (shifted register, 32-bit, no shift) Wd, Wn, Wm: (rd, rn, rm, sub)
fn addsub_reg(w: u32) -> Option<(u32, u32, u32, bool)> {
    if w & 0x9fe0fc00 != 0x0b000000 || w & 31 == 31 {
        return None;
    }
    Some((w & 31, (w >> 5) & 31, (w >> 16) & 31, bits(w, 30, 30) == 1))
}

/// FADD / FSUB Sd, Sn, Sm (single): (rd, rn, rm, sub)
fn faddsub(w: u32) -> Option<(u32, u32, u32, bool)> {
    match w & 0xffe0fc00 {
        0x1e202800 => Some((w & 31, (w >> 5) & 31, (w >> 16) & 31, false)),
        0x1e203800 => Some((w & 31, (w >> 5) & 31, (w >> 16) & 31, true)),
        _ => None,
    }
}

/// the sign of the +/-1.0 that w (the last write of a SIMD&FP register before pc) leaves: FMOV Sd, #1.0 / #-1.0, or
/// FMOV Sd, Wn with Wn last set by MOV Wn, #0x3f800000 / #0xbf800000 without any branch jumping past that MOV into (mov, pc]
fn one(im: &Image, lo: i64, pc: i64, w: u32, targets: &[i64]) -> Option<i32> {
    match w & 0xffffffe0 {
        0x1e2e1000 => return Some(1),
        0x1e3e1000 => return Some(-1),
        _ => {}
    }
    if w & 0xfffffc00 != 0x1e270000 {
        return None;
    }
    let n = (w >> 5) & 31;
    let stop = match targets.partition_point(|&t| t <= pc) {
        0 => lo,
        i => targets[i - 1].max(lo),
    };
    let mut q = pc - 4;
    while q >= stop {
        let v = im.word(q);
        if is_flow(v) {
            return None;
        }
        if writes_gpr(v, n) {
            return match v & 0xffffffe0 {
                0x52a7f000 => Some(1),
                0x52b7f000 => Some(-1),
                _ => None,
            };
        }
        q -= 4;
    }
    None
}

/// branches, calls, returns, exception generation, system: the end of straight-line code. A conditional branch
/// (B.cond with cond < AL, CBZ / CBNZ, TBZ / TBNZ) is not: `if (t > 0) t--` tests before the step (the path that skips it leaves)
fn is_flow(w: u32) -> bool {
    let cond = (w & 0xff000010 == 0x54000000 && (w & 15) < 14)
        || w & 0x7e000000 == 0x34000000
        || w & 0x7e000000 == 0x36000000;
    bits(w, 28, 26) == 0b101 && !cond
}

/// CSEL / CSINC / CSINV / CSNEG (32-bit): (rd, rn, rm, always_true)
fn csel(w: u32) -> Option<(u32, u32, u32, bool)> {
    (w & 0xffe00000 == 0x1a800000 || w & 0xffe00000 == 0x5a800000)
        .then_some((w & 31, (w >> 5) & 31, (w >> 16) & 31, bits(w, 15, 12) >= 14))
}

/// scalar FCMP / FCMPE (bits 4..0 are opc, never a GPR or FP register)
fn is_fcmp(w: u32) -> bool {
    w & 0xff20fc07 == 0x1e202000
}

/// scalar FCCMP / FCCMPE (bits 4..0 are op + nzcv, never a GPR or FP register)
fn is_fccmp(w: u32) -> bool {
    w & 0xff200c00 == 0x1e200400
}

/// single-precision FCSEL sd, sn, sm, cond: (rd, rn, rm, always_true)
fn fcsel(w: u32) -> Option<(u32, u32, u32, bool)> {
    (w & 0xffe00c00 == 0x1e200c00)
        .then_some((w & 31, (w >> 5) & 31, (w >> 16) & 31, bits(w, 15, 12) >= 14))
}

/// single-precision FMAX / FMIN / FMAXNM / FMINNM sd, sn, sm (a clamp: t = min(t + a, limit)): (rd, rn, rm)
fn fminmax(w: u32) -> Option<(u32, u32, u32)> {
    (w & 0xffe0cc00 == 0x1e204800).then_some((w & 31, (w >> 5) & 31, (w >> 16) & 31))
}

/// SIMD&FP data-processing: bits 4..0 are a SIMD&FP register (or a compare's flags) unless fp_to_gpr
fn is_fp_dp(w: u32) -> bool {
    bits(w, 28, 25) & 0b0111 == 0b0111
}

/// the SIMD&FP data-processing forms whose result is a general register: FCVT* / FMOV to Wd / Xd, FCVTZ* with fraction
/// bits, SMOV / UMOV
fn fp_to_gpr(w: u32) -> bool {
    (w & 0x5f20fc00 == 0x1e200000 && !matches!(bits(w, 18, 16), 2 | 3 | 7)) // 2, 3, 7: SCVTF, UCVTF, FMOV from a GPR
        || (w & 0x5f200000 == 0x1e000000 && bits(w, 18, 16) < 2)
        || matches!(w & 0xbfe0fc00, 0x0e002c00 | 0x0e003c00)
}

/// whether w may write general register r: anything with r in bits 0-4 but a store (conservative: a site is lost, never
/// taken wrongly)
fn writes_gpr(w: u32, r: u32) -> bool {
    if cond_target(w, 0).is_some() || (is_fp_dp(w) && !fp_to_gpr(w)) {
        return false; // x1 and s1 share a number, not a register
    }
    // Single-register pre/post-index load/store (integer and FP) writes base Rn
    if bits(w, 29, 27) == 0b111 && bits(w, 25, 24) == 0b00 && bits(w, 21, 21) == 0 && bits(w, 10, 10) == 1 {
        if ((w >> 5) & 31) == r {
            return true;
        }
    }
    // AdvSIMD structure load/store never writes GPR Rt; post-index (bit 23 = 1) writes base Rn
    if bits(w, 29, 25) == 0b00110 {
        return bits(w, 23, 23) == 1 && ((w >> 5) & 31) == r;
    }
    // Load/Store Register Pair (integer and FP LDP/LDNP/STP/STNP):
    // integer LDP/LDNP writes GPR Rt and Rt2; pre/post-index (bit 23 = 1) also writes GPR Rn
    if bits(w, 29, 27) == 0b101 && bits(w, 25, 25) == 0 {
        let wb = bits(w, 23, 23) == 1 && ((w >> 5) & 31) == r;
        if bits(w, 26, 26) == 0 && bits(w, 22, 22) == 1 {
            return (w & 31) == r || ((w >> 10) & 31) == r || wb;
        }
        return wb;
    }
    // Integer exclusive store (STXR/STLXR/STXP/STLXP) writes status register Rs
    if bits(w, 29, 22) == 0b00100000 {
        return ((w >> 16) & 31) == r;
    }
    // Integer LDXP / LDAXP writes both Rt and Rt2
    if bits(w, 29, 21) == 0b001000011 {
        return (w & 31) == r || ((w >> 10) & 31) == r;
    }
    // any other SIMD&FP load/store (register offset, literal, q): Rt is not a GPR
    if w & 0x0e000000 == 0x0c000000 || w & 31 != r {
        return false;
    }
    if let Some((load, ..)) = ldst(w) {
        return load;
    }
    true
}

/// whether w may write SIMD&FP register r (conservative: a site is lost, never taken wrongly)
fn writes_fp(w: u32, r: u32) -> bool {
    if is_fcmp(w) || is_fccmp(w) || fp_to_gpr(w) || cond_target(w, 0).is_some() {
        return false;
    }
    // FP LDP / LDNP writes both Rt and Rt2
    if bits(w, 29, 25) == 0b10110 && bits(w, 22, 22) == 1 {
        return (w & 31) == r || ((w >> 10) & 31) == r;
    }
    // AdvSIMD structure loads (multiple-structure 001100 LD1..LD4 and single-structure 001101 LD1/LD1R..LD4R)
    // write 1..=4 consecutive vector registers starting at Rt (wrapping mod 32)
    if bits(w, 29, 25) == 0b00110 && bits(w, 22, 22) == 1 {
        let nregs = if bits(w, 24, 24) == 1 {
            1 + bits(w, 21, 21) + 2 * bits(w, 13, 13)
        } else {
            match bits(w, 15, 12) {
                7 => 1,
                8 | 10 => 2,
                4 | 6 => 3,
                _ => 4,
            }
        };
        return (r.wrapping_sub(w & 31) & 31) < nregs;
    }
    // Literal FP load (LDR St/Dt/Qt, label)
    if bits(w, 29, 24) == 0b011100 {
        return (w & 31) == r;
    }
    if let Some((load, fp, ..)) = ldst(w) {
        return load && fp && (w & 31) == r;
    }
    // Any other single-register FP load (pre/post/unscaled/register-offset; bit 22 = 1 for all FP loads)
    if bits(w, 29, 26) == 0b1111 && bits(w, 22, 22) == 1 {
        return (w & 31) == r;
    }
    // SIMD&FP data-processing instructions
    is_fp_dp(w) && (w & 31) == r
}

/// all internal branch targets (B.cond including AL/NV, CBZ/CBNZ, TBZ/TBNZ, and unconditional B) in [entry, end), sorted
fn branch_targets(im: &Image, entry: i64, end: i64) -> Vec<i64> {
    let mut out = Vec::new();
    let mut p = entry;
    while p < end {
        let w = im.word(p);
        let t = cond_target(w, p)
            .or_else(|| (w & 0xff000010 == 0x54000000).then(|| p + 4 * sext(bits(w, 23, 5) as i64, 19)))
            .or_else(|| (w & 0xfc000000 == 0x14000000).then(|| p + 4 * sext(bits(w, 25, 0) as i64, 26)));
        if let Some(t) = t.filter(|t| (entry..end).contains(t)) {
            out.push(t);
        }
        p += 4;
    }
    out.sort_unstable();
    out.dedup();
    out
}

/// the last instruction in [lo, at) before at that writes SIMD&FP register r without any branch jumping past it into
/// (def, at]: Some((pc, word)) or None
fn fp_def(im: &Image, lo: i64, at: i64, r: u32, targets: &[i64]) -> Option<(i64, u32)> {
    // Any branch target t in (lo, at] marks a join point; a def at pc < t may be skipped by that branch.
    let stop = match targets.partition_point(|&t| t <= at) {
        0 => lo,
        i => targets[i - 1].max(lo),
    };
    let mut pc = at - 4;
    while pc >= stop {
        let w = im.word(pc);
        if is_flow(w) {
            return None;
        }
        if writes_fp(w, r) {
            return Some((pc, w));
        }
        pc -= 4;
    }
    None
}

/// the target of a conditional branch at pc (B.cond with cond < AL, CBZ / CBNZ, TBZ / TBNZ)
fn cond_target(w: u32, pc: i64) -> Option<i64> {
    if (w & 0xff000010 == 0x54000000 && (w & 15) < 14) || w & 0x7e000000 == 0x34000000 {
        return Some(pc + 4 * sext(bits(w, 23, 5) as i64, 19));
    }
    (w & 0x7e000000 == 0x36000000).then(|| pc + 4 * sext(bits(w, 18, 5) as i64, 14))
}

/// the register known to hold the base n after w: a `mov xd, xn` (ORR xd, xzr, xn) makes it d, a write ends it
fn step_alias(a: Option<u32>, w: u32, n: u32) -> Option<u32> {
    if w & 0xffe0ffe0 == 0xaa0003e0 && (w >> 16) & 31 == n && w & 31 != 31 {
        return Some(w & 31);
    }
    a.filter(|&r| !writes_gpr(w, r))
}

const WIN: i64 = 12 * 4; // at most 12 instructions from the load to the op (covers progress checks + movz/movk/fmov -1/60), and from the op to the store

/// every counter site of the function [entry, end)
pub fn sites(im: &Image, entry: i64, end: i64) -> Vec<Site> {
    let mut out = Vec::new();
    let mut targets_cache: Option<Vec<i64>> = None;
    let mut pc = entry;
    while pc < end {
        let w = im.word(pc);
        pc += 4;
        let Some((true, fp, size, rt, rn, off)) = ldst(w) else { continue };
        if rn == 31 || (fp && size != 4) || (!fp && (size > 4 || rt == rn || rt == 31)) {
            continue; // stack slots; 64-bit fields; integer load overwriting its own base or wzr
        }
        let load = pc - 4;
        // every op that reads rt, before rt or the base change (a hoisted load can feed both sides of a branch, e.g.
        // `v = *p; if (c) *p = v + 0.1; else *p = v - 0.1`, or `if (hold) .. else t--`), carrying any base-register alias
        // established along the path to the branch
        let mut ops: Vec<(i64, u32, Kind, u32, Option<u32>)> = Vec::new();
        let mut from: Vec<(i64, Option<u32>)> = vec![(pc, None)];
        let mut k = 0;
        while k < from.len() {
            let (mut q, mut cur_alias) = from[k];
            let last = q - 4 + WIN;
            k += 1;
            while q < end && q <= last {
                let v = im.word(q);
                if is_flow(v) {
                    break;
                }
                if k == 1 {
                    if let Some(t) = cond_target(v, q).filter(|t| (entry..end).contains(t)) {
                        if !from.iter().any(|&(p, a)| p == t && a == cur_alias) {
                            from.push((t, cur_alias));
                        }
                    }
                }
                if !fp {
                    if let Some((rd, n, d)) = addsub_imm(v) {
                        if n == rt {
                            if rd != rn {
                                ops.push((q, rd, Kind::Int { size, delta: d }, 0, step_alias(cur_alias, v, rn)));
                            }
                            break;
                        }
                    }
                    if let Some((rd, n, m, sub)) = addsub_reg(v) {
                        if n == rt || (m == rt && !sub) {
                            if rd != rn {
                                ops.push((
                                    q,
                                    rd,
                                    Kind::IntReg { size },
                                    if n == rt { m } else { n },
                                    step_alias(cur_alias, v, rn),
                                ));
                            }
                            break;
                        }
                    }
                    if writes_gpr(v, rt) || writes_gpr(v, rn) {
                        break;
                    }
                } else {
                    if let Some((rd, n, m, sub)) = faddsub(v) {
                        let other = if n == rt { Some(m) } else if m == rt && !sub { Some(n) } else { None };
                        if let Some(k_reg) = other {
                            let targets = targets_cache.get_or_insert_with(|| branch_targets(im, entry, end));
                            let kind = match fp_def(im, entry, q, k_reg, targets).and_then(|(p, d)| one(im, entry, p, d, targets)) {
                                Some(s) => Kind::F1 { delta: if sub { -s } else { s } },
                                None => Kind::FReg,
                            };
                            ops.push((q, rd, kind, k_reg, cur_alias));
                            break;
                        }
                    }
                    if writes_gpr(v, rn) || writes_fp(v, rt) {
                        break;
                    }
                }
                cur_alias = step_alias(cur_alias, v, rn);
                q += 4;
            }
        }
        for (opc, rd, kind, one, alias) in ops {
            if out.iter().any(|o: &Site| o.op == opc) {
                continue; // an op two loads reach is one site (patch_op rewrites it once)
            }
            // the store of rd (or of a CSEL/FCSEL/FMIN/FMAX that takes it: t = max(t - 1, 0)) to the same field, also the target of a
            // conditional branch (two paths that count the field down into one store, or a branch skipping a clamp to 0)
            let mut s_work = vec![(opc + 4, 1u32 << rd, alias)];
            let mut si = 0;
            let mut found = None;
            while found.is_none() && si < s_work.len() {
                let (mut s, mut live, mut alias) = s_work[si];
                si += 1;
                while s < end && s <= opc + WIN {
                    let v = im.word(s);
                    if is_flow(v) {
                        break;
                    }
                    let stores = |w: u32, live: u32, alias: Option<u32>| match ldst(w) {
                        Some((false, sfp, ssize, srt, srn, soff))
                            if sfp == fp
                                && ssize == size
                                && (live & (1u32 << srt)) != 0
                                && (srn == rn || Some(srn) == alias)
                                && soff == off =>
                        {
                            Some(srt)
                        }
                        _ => None,
                    };
                    if let Some(srt) = stores(v, live, alias) {
                        found = Some((s, srt));
                        break;
                    }
                    if let Some(t) = cond_target(v, s).filter(|t| (entry..end).contains(t)) {
                        if let Some(srt) = stores(im.word(t), live, alias) {
                            found = Some((t, srt));
                            break;
                        }
                        if t > s && t <= opc + WIN && !s_work.iter().any(|&(p, l, a)| p == t && l == live && a == alias) {
                            s_work.push((t, live, alias));
                        }
                    }
                    alias = step_alias(alias, v, rn);
                    if let Some((d, a, b, always)) = csel(v).filter(|_| !fp) {
                        let takes = (live & (1u32 << a)) != 0 || (!always && (live & (1u32 << b)) != 0);
                        if takes && d != rn && d != 31 {
                            live |= 1u32 << d;
                            s += 4;
                            continue;
                        }
                    }
                    if let Some((d, a, b, always)) = fcsel(v).or_else(|| fminmax(v).map(|(d, a, b)| (d, a, b, false))).filter(|_| fp) {
                        let takes = (live & (1u32 << a)) != 0 || (!always && (live & (1u32 << b)) != 0);
                        if takes {
                            live |= 1u32 << d;
                            s += 4;
                            continue;
                        }
                    }
                    if writes_gpr(v, rn) {
                        break;
                    }
                    let mut rem = live;
                    while rem != 0 {
                        let r = rem.trailing_zeros();
                        rem &= rem - 1;
                        if (!fp && writes_gpr(v, r)) || (fp && writes_fp(v, r)) {
                            live &= !(1u32 << r);
                        }
                    }
                    if live == 0 {
                        break;
                    }
                    s += 4;
                }
            }
            if let Some((st, src)) = found {
                out.push(Site { load, op: opc, store: st, base: rn, off, kind, val: rt, one, src });
            }
        }
    }
    out
}

/// AGBUILD_FPS_CENSUS=1 at lift time: every site's store reports its site, field and the value stored first
/// (runtime/fps_counters.h fps_census; a test build: the normal lift writes the files back)
pub fn census_on() -> bool {
    static ON: std::sync::OnceLock<bool> = std::sync::OnceLock::new();
    *ON.get_or_init(|| std::env::var("AGBUILD_FPS_CENSUS").map(|v| v == "1").unwrap_or(false))
}

/// the op statement of a listed site with its +/-1 made the frames due: Err when the lifted text is not one of the forms
pub fn patch_op(s: &Site, stmt: &str) -> Result<String, String> {
    let key = format!("0x{}ULL", crate::util::hx(s.store));
    let field = format!("c->x[{}] + (uint64_t){}LL", s.base, s.off);
    let (from, to) = match s.kind {
        Kind::Int { delta, .. } => {
            let a = delta.abs();
            let k = format!("(uint32_t)fps_ci(c, {}, {}, (uint32_t)c->x[{}], {}, {})", key, field, s.val, a, delta.signum());
            if stmt.contains(&format!("+ {}ULL)", a)) {
                (format!("+ {}ULL)", a), format!("+ (uint64_t){})", k))
            } else if stmt.contains(&format!("- {}ULL)", a)) {
                (format!("- {}ULL)", a), format!("- (uint64_t){})", k))
            } else if stmt.contains(&format!("~(uint32_t){}ULL, 1)", a)) {
                (format!("~(uint32_t){}ULL, 1)", a), format!("~{}, 1)", k))
            } else {
                (format!("(uint32_t){}ULL, 0)", a), format!("{}, 0)", k))
            }
        }
        Kind::F1 { delta } => {
            let one = format!("c->v[{}].f[0]", s.one);
            let to = format!("({} * (float)fps_cf(c, {}, {}, c->v[{}].f[0], {}))", one, key, field, s.val, delta);
            return float_operand(s, stmt, &one, &to);
        }
        // x +/- a, a any float: a x this update's step (frames of game time; fractional, so motion stays smooth)
        Kind::FReg if s.one != s.val => {
            let a = format!("c->v[{}].f[0]", s.one);
            let to = format!("({} * fps_fs(c, {}, {}))", a, key, field);
            return float_operand(s, stmt, &a, &to);
        }
        Kind::IntReg { .. } | Kind::FReg => return Err(format!("fps_counters.txt: {}: an add of a register or of x to itself is not patched", crate::util::hx(s.store))),
    };
    if stmt.matches(&from).count() != 1 {
        return Err(format!("fps_counters.txt: {}: the op at {} is not a form the patch knows: {}", crate::util::hx(s.store), crate::util::hx(s.op), stmt));
    }
    Ok(stmt.replacen(&from, &to, 1))
}

/// the operand `from` of the float add's expression (`fnan32(..);`, not the store of the result after it) made `to`
fn float_operand(s: &Site, stmt: &str, from: &str, to: &str) -> Result<String, String> {
    let bad = || format!("fps_counters.txt: {}: the op at {} is not a form the patch knows: {}", crate::util::hx(s.store), crate::util::hx(s.op), stmt);
    let a = stmt.find("fnan32(").ok_or_else(bad)?;
    let b = a + stmt[a..].find(");").ok_or_else(bad)?;
    let e = &stmt[a..b];
    if e.matches(from).count() != 1 {
        return Err(bad());
    }
    Ok(format!("{}{}{}", &stmt[..a], e.replacen(from, to, 1), &stmt[b..]))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn forms() {
        // ldr w8, [x19, #0x10]; ldur s0, [x0, #-4]; str w8, [x19, #0x10]; ldp: not a single load
        assert_eq!(ldst(0xb9401268), Some((true, false, 4, 8, 19, 0x10)));
        assert_eq!(ldst(0xbc5fc000), Some((true, true, 4, 0, 0, -4)));
        assert_eq!(ldst(0xb9001268), Some((false, false, 4, 8, 19, 0x10)));
        assert_eq!(ldst(0x29400000), None);
        // add w8, w8, #1; subs w9, w8, #1; add w8, w8, #2 is not one
        assert_eq!(addsub_imm(0x11000508), Some((8, 8, 1)));
        assert_eq!(addsub_imm(0x71000509), Some((9, 8, -1)));
        assert_eq!(addsub_imm(0x11000908), Some((8, 8, 2)));
        // add w8, w8, w9; sub w8, w9, w8
        assert_eq!(addsub_reg(0x0b090108), Some((8, 8, 9, false)));
        assert_eq!(addsub_reg(0x4b080128), Some((8, 9, 8, true)));
        // fadd s0, s0, s1; fsub s2, s3, s4; fmov s1, #1.0; fmov s1, #-1.0
        assert_eq!(faddsub(0x1e212800), Some((0, 0, 1, false)));
        assert_eq!(faddsub(0x1e243862), Some((2, 3, 4, true)));
        // b.lt, cbz w8, tbnz w8, #3 are not the end of straight-line code; b, bl, ret are
        assert!(!is_flow(0x5400004b) && !is_flow(0x34000048) && !is_flow(0x37180048));
        assert!(is_flow(0x14000002) && is_flow(0x94000002) && is_flow(0xd65f03c0));
        // csel w8, w9, wzr, gt (conditional) and csel w8, w9, w8, al (always selects rn)
        assert_eq!(csel(0x1a9fc128), Some((8, 9, 31, false)));
        assert_eq!(csel(0x1a88e128), Some((8, 9, 8, true)));
        // cmp w8, #1 writes no register
        assert_eq!(addsub_imm(0x7100051f), None);
        // mov x19, x2 and adds w8, w8, w9 write their register; stp x29, x30, [sp, #16] does not
        assert!(writes_gpr(0xaa0203f3, 19) && writes_gpr(0x2b090108, 8) && !writes_gpr(0xa9017bfd, 29));
        // b.lt (condition 11) and cbz w8 write no register; fcmp #0.0, fccmp, fccmpe write no GPR or FP register
        assert!(!writes_gpr(0x5400006b, 11) && !writes_gpr(0x34000048, 8) && !writes_gpr(0x1e202008, 8));
        assert!(!writes_gpr(0x1e210408, 8) && !writes_gpr(0x1e210418, 24));
        assert!(!writes_fp(0x1e210408, 8) && !writes_fp(0x1e210418, 24));
    }

    /// Synthetic tests for FCMP #0.0 with base x8, 12-instruction FP window, FCSEL clamp, and FP overwrite rejection
    #[test]
    fn fcmp_x8_wide_window_and_fp_liveness() {
        let make_img = |words: &[u32]| -> (Image, i64) {
            let mut img = vec![0u8; 0x1000];
            img.extend(words.iter().flat_map(|w| w.to_le_bytes()));
            let b = 0x7100000000i64;
            let im = Image {
                img,
                base: b,
                file_off: 0x1000,
                text_size: 4 * words.len() as i64,
                orig_text_size: 4 * words.len() as i64,
                rela: 0,
                relasz: 0,
                jmprel: 0,
                pltrelsz: 0,
                symtab: 0,
                strtab: 0,
                patches: Default::default(),
                fps_counters: Default::default(),
                switches: Default::default(),
                game: false,
            };
            (im, b)
        };

        // Positive cases:
        // 1) 0x00: ldr s3, [x8, #0x10]; fadd s3, s3, s4; fcmp s3, #0.0; str s3, [x8, #0x10]; ret
        // 2) 0x14: ldr s2, [x20, #0x40]; 11x add x9, x9, #1 (distance 12 insns); fadd s2, s2, s5; fcmp s2, #0.0; str s2, [x20, #0x40]; ret
        // 3) 0x54: ldr s1, [x21, #0x20]; fadd s1, s1, s6; fcmp s1, s7; fcsel s1, s7, s1, mi; str s1, [x21, #0x20]; ret
        // 4) 0x6c: ldr s0, [x22, #0x08]; fadd s0, s0, s4; fcmp s0, #0.0; b.pl +8; fmov s0, wzr; add x9, x9, #1; str s0, [x22, #0x08]
        let pos: [u32; 34] = [
            0xbd401103, 0x1e242863, 0x1e202068, 0xbd001103, 0xd65f03c0,
            0xbd404282, 0x91000529, 0x91000529, 0x91000529, 0x91000529, 0x91000529, 0x91000529,
            0x91000529, 0x91000529, 0x91000529, 0x91000529, 0x91000529,
            0x1e252842, 0x1e202048, 0xbd004282, 0xd65f03c0,
            0xbd4022a1, 0x1e262821, 0x1e272020, 0x1e214ce1, 0xbd0022a1, 0xd65f03c0,
            0xbd400ac0, 0x1e242800, 0x1e202008, 0x54000045, 0x1e2703e0, 0x91000529, 0xbd000ac0,
        ];
        let (im, b) = make_img(&pos);
        let got: Vec<(i64, i64, i64, u32, i64)> =
            sites(&im, b, b + 4 * pos.len() as i64).iter().map(|s| (s.load - b, s.op - b, s.store - b, s.base, s.off)).collect();
        assert_eq!(
            got,
            vec![
                (0x00, 0x04, 0x0c, 8, 0x10),
                (0x14, 0x44, 0x4c, 20, 0x40),
                (0x54, 0x58, 0x64, 21, 0x20),
                (0x6c, 0x70, 0x84, 22, 0x08),
            ]
        );

        // Negative cases: intervening FP register overwrites MUST be rejected
        // A) overwrite between load and fadd via fmov s0, #1.0 (plus 7 adds)
        let neg_pre: [u32; 12] = [
            0xbd400260, // ldr s0, [x19]
            0x1e2e1000, // fmov s0, #1.0  (clobbers loaded s0)
            0x91000529, 0x91000529, 0x91000529, 0x91000529, 0x91000529, 0x91000529, 0x91000529,
            0x1e212800, // fadd s0, s0, s1
            0xbd000260, // str s0, [x19]
            0xd65f03c0, // ret
        ];
        let (im_a, ba) = make_img(&neg_pre);
        assert!(sites(&im_a, ba, ba + 4 * neg_pre.len() as i64).is_empty());

        // B) overwrite between fadd and store via fmov s0, #2.0
        let neg_post: [u32; 5] = [
            0xbd400260, // ldr s0, [x19]
            0x1e212800, // fadd s0, s0, s1
            0x1e201000, // fmov s0, #2.0  (clobbers fadd result s0)
            0xbd000260, // str s0, [x19]
            0xd65f03c0, // ret
        ];
        let (im_b, bb) = make_img(&neg_post);
        assert!(sites(&im_b, bb, bb + 4 * neg_post.len() as i64).is_empty());

        // C) overwrite between load and fadd via FP ldp s2, s0, [x20] (clobbers rt2 = s0)
        let neg_ldp: [u32; 5] = [
            0xbd400260, // ldr s0, [x19]
            0x2d400282, // ldp s2, s0, [x20]
            0x1e212800, // fadd s0, s0, s1
            0xbd000260, // str s0, [x19]
            0xd65f03c0, // ret
        ];
        let (im_c, bc) = make_img(&neg_ldp);
        assert!(sites(&im_c, bc, bc + 4 * neg_ldp.len() as i64).is_empty());

        // D) overwrite between load and fadd via single-structure LD1 {v0.s}[0], [x20]
        let neg_ld1_pre: [u32; 5] = [
            0xbd400260, // ldr s0, [x19]
            0x0d408280, // ld1 {v0.s}[0], [x20]
            0x1e212800, // fadd s0, s0, s1
            0xbd000260, // str s0, [x19]
            0xd65f03c0, // ret
        ];
        let (im_d, bd) = make_img(&neg_ld1_pre);
        assert!(sites(&im_d, bd, bd + 4 * neg_ld1_pre.len() as i64).is_empty());

        // E) overwrite between fadd and store via single-structure LD1 {v0.s}[0], [x20]
        let neg_ld1_post: [u32; 5] = [
            0xbd400260, // ldr s0, [x19]
            0x1e212800, // fadd s0, s0, s1
            0x0d408280, // ld1 {v0.s}[0], [x20]
            0xbd000260, // str s0, [x19]
            0xd65f03c0, // ret
        ];
        let (im_e, be) = make_img(&neg_ld1_post);
        assert!(sites(&im_e, be, be + 4 * neg_ld1_post.len() as i64).is_empty());

        // F) overwrite via LD2R {v31.4s, v0.4s}, [x20] (writes secondary register v0)
        let neg_ld2r: [u32; 5] = [
            0xbd400260, // ldr s0, [x19]
            0x4d60ca9f, // ld2r {v31.4s, v0.4s}, [x20]
            0x1e212800, // fadd s0, s0, s1
            0xbd000260, // str s0, [x19]
            0xd65f03c0, // ret
        ];
        let (im_f, bf) = make_img(&neg_ld2r);
        assert!(sites(&im_f, bf, bf + 4 * neg_ld2r.len() as i64).is_empty());

        // G) FP LDP overwriting previously established +1.0 operand via Rt2 must NOT classify as F1
        let ldp_clobber_one: [u32; 6] = [
            0x1e2e1001, // fmov s1, #1.0
            0x2d400682, // ldp s2, s1, [x20]  (clobbers s1 via Rt2)
            0xbd400260, // ldr s0, [x19]
            0x1e212800, // fadd s0, s0, s1
            0xbd000260, // str s0, [x19]
            0xd65f03c0, // ret
        ];
        let (im_g, bg) = make_img(&ldp_clobber_one);
        let got_g = sites(&im_g, bg, bg + 4 * ldp_clobber_one.len() as i64);
        assert_eq!(got_g.len(), 1);
        assert!(matches!(got_g[0].kind, Kind::FReg));

        // H) Hoisted load + base alias carried across BOTH branches of a conditional
        let diamond: [u32; 9] = [
            0xbd4002e0, // 0x00: ldr s0, [x23]
            0xaa1703f3, // 0x04: mov x19, x23 (base alias established before branch)
            0x54000084, // 0x08: b.mi +16 (to 0x18)
            0x1e212800, // 0x0c: fadd s0, s0, s1
            0xbd000260, // 0x10: str s0, [x19]
            0xd65f03c0, // 0x14: ret
            0x1e222800, // 0x18: fadd s0, s0, s2
            0xbd000260, // 0x1c: str s0, [x19]
            0xd65f03c0, // 0x20: ret
        ];
        let (im_h, bh) = make_img(&diamond);
        let got_h: Vec<(i64, i64, i64, u32, i64)> = sites(&im_h, bh, bh + 4 * diamond.len() as i64)
            .iter()
            .map(|s| (s.load - bh, s.op - bh, s.store - bh, s.base, s.off))
            .collect();
        assert_eq!(got_h, vec![(0x00, 0x0c, 0x10, 23, 0), (0x00, 0x18, 0x1c, 23, 0)]);

        // I) Integer op overwriting base alias x19 must invalidate alias before store
        let clobber_alias: [u32; 5] = [
            0xb9401008, // ldr w8, [x0, #16]
            0xaa0003f3, // mov x19, x0
            0x11000513, // add w19, w8, #1 (overwrites base alias x19!)
            0xb9001273, // str w19, [x19, #16]
            0xd65f03c0, // ret
        ];
        let (im_i, bi) = make_img(&clobber_alias);
        assert!(sites(&im_i, bi, bi + 4 * clobber_alias.len() as i64).is_empty());

        // J) Conditional branch skipping fmov s1, #1.0 must NOT classify fadd as F1
        let skipped_one: [u32; 6] = [
            0x54000040, // b.eq +8 (skips fmov s1, #1.0)
            0x1e2e1001, // fmov s1, #1.0
            0xbd400260, // ldr s0, [x19]
            0x1e212800, // fadd s0, s0, s1
            0xbd000260, // str s0, [x19]
            0xd65f03c0, // ret
        ];
        let (im_j, bj) = make_img(&skipped_one);
        let got_j = sites(&im_j, bj, bj + 4 * skipped_one.len() as i64);
        assert_eq!(got_j.len(), 1);
        assert!(matches!(got_j[0].kind, Kind::FReg));

        // K) Conditional branch skipping mov w8, #0x3f800000 before fmov s1, w8 must NOT classify as F1
        let skipped_mov_one: [u32; 7] = [
            0x54000040, // b.eq +8 (skips mov w8, #0x3f800000, lands on fmov s1, w8)
            0x52a7f008, // mov w8, #0x3f800000
            0x1e270101, // fmov s1, w8
            0xbd400260, // ldr s0, [x19]
            0x1e212800, // fadd s0, s0, s1
            0xbd000260, // str s0, [x19]
            0xd65f03c0, // ret
        ];
        let (im_k, bk) = make_img(&skipped_mov_one);
        let got_k = sites(&im_k, bk, bk + 4 * skipped_mov_one.len() as i64);
        assert_eq!(got_k.len(), 1);
        assert!(matches!(got_k[0].kind, Kind::FReg));

        // L) Integer LDP overwriting base alias x19 via Rt2 must invalidate alias
        let ldp_clobber_alias: [u32; 6] = [
            0xb9401008, // ldr w8, [x0, #16]
            0xaa0003f3, // mov x19, x0
            0xa9404e89, // ldp x9, x19, [x20] (clobbers x19 via Rt2)
            0x11000508, // add w8, w8, #1
            0xb9001268, // str w8, [x19, #16]
            0xd65f03c0, // ret
        ];
        let (im_l, bl) = make_img(&ldp_clobber_alias);
        assert!(sites(&im_l, bl, bl + 4 * ldp_clobber_alias.len() as i64).is_empty());

        // M) Single-register post-index writeback modifying base x19 (or alias x19) must invalidate site
        let wb_base: [u32; 5] = [
            0xbd400260, // ldr s0, [x19]
            0xf8408669, // ldr x9, [x19], #8 (writes x19 via post-index writeback)
            0x1e212800, // fadd s0, s0, s1
            0xbd000260, // str s0, [x19]
            0xd65f03c0, // ret
        ];
        let (im_m1, bm1) = make_img(&wb_base);
        assert!(sites(&im_m1, bm1, bm1 + 4 * wb_base.len() as i64).is_empty());

        let wb_alias: [u32; 6] = [
            0xb9401008, // ldr w8, [x0, #16]
            0xaa0003f3, // mov x19, x0
            0xf8408e69, // ldr x9, [x19, #8]! (writes alias x19 via pre-index writeback)
            0x11000508, // add w8, w8, #1
            0xb9001268, // str w8, [x19, #16]
            0xd65f03c0, // ret
        ];
        let (im_m2, bm2) = make_img(&wb_alias);
        assert!(sites(&im_m2, bm2, bm2 + 4 * wb_alias.len() as i64).is_empty());

        // N) Integer arithmetic (immediate and register) overwriting original base x0 must be rejected
        let op_clobber_base_imm: [u32; 4] = [
            0xb9401008, // ldr w8, [x0, #16]
            0x11000500, // add w0, w8, #1 (overwrites base x0!)
            0xb9001000, // str w0, [x0, #16]
            0xd65f03c0, // ret
        ];
        let (im_n1, bn1) = make_img(&op_clobber_base_imm);
        assert!(sites(&im_n1, bn1, bn1 + 4 * op_clobber_base_imm.len() as i64).is_empty());

        let op_clobber_base_reg: [u32; 4] = [
            0xb9401008, // ldr w8, [x0, #16]
            0x0b090100, // add w0, w8, w9 (overwrites base x0!)
            0xb9001000, // str w0, [x0, #16]
            0xd65f03c0, // ret
        ];
        let (im_n2, bn2) = make_img(&op_clobber_base_reg);
        assert!(sites(&im_n2, bn2, bn2 + 4 * op_clobber_base_reg.len() as i64).is_empty());

        // O) Exclusive store writing status register w8 between mov w8, #0x3f800000 and fmov s1, w8 must NOT classify as F1
        let stxr_clobber_one: [u32; 7] = [
            0x52a7f008, // mov w8, #0x3f800000
            0xc8087e89, // stxr w8, x9, [x20] (writes status register w8)
            0x1e270101, // fmov s1, w8
            0xbd400260, // ldr s0, [x19]
            0x1e212800, // fadd s0, s0, s1
            0xbd000260, // str s0, [x19]
            0xd65f03c0, // ret
        ];
        let (im_o, bo) = make_img(&stxr_clobber_one);
        let got_o = sites(&im_o, bo, bo + 4 * stxr_clobber_one.len() as i64);
        assert_eq!(got_o.len(), 1);
        assert!(matches!(got_o[0].kind, Kind::FReg));

        // P) Integer load overwriting its own base (rt == rn) or discarding into wzr (rt == 31) must be rejected
        let load_clobber_base: [u32; 4] = [
            0xb9400273, // ldr w19, [x19] (overwrites base x19!)
            0x11000668, // add w8, w19, #1
            0xb9000268, // str w8, [x19]
            0xd65f03c0, // ret
        ];
        let (im_p1, bp1) = make_img(&load_clobber_base);
        assert!(sites(&im_p1, bp1, bp1 + 4 * load_clobber_base.len() as i64).is_empty());

        let load_wzr: [u32; 4] = [
            0xb940027f, // ldr wzr, [x19] (discards loaded value)
            0x0b0903e8, // add w8, wzr, w9
            0xb9000268, // str w8, [x19]
            0xd65f03c0, // ret
        ];
        let (im_p2, bp2) = make_img(&load_wzr);
        assert!(sites(&im_p2, bp2, bp2 + 4 * load_wzr.len() as i64).is_empty());

        // Q) FP arithmetic (fadd s19, ...) must NOT invalidate GPR base alias x19
        let fadd_preserves_alias: [u32; 5] = [
            0xbd400000, // ldr s0, [x0]
            0xaa0003f3, // mov x19, x0
            0x1e212813, // fadd s19, s0, s1 (writes FP s19, NOT GPR x19)
            0xbd000273, // str s19, [x19]
            0xd65f03c0, // ret
        ];
        let (im_q, bq) = make_img(&fadd_preserves_alias);
        let got_q: Vec<(i64, i64, i64, u32, i64)> = sites(&im_q, bq, bq + 4 * fadd_preserves_alias.len() as i64)
            .iter()
            .map(|s| (s.load - bq, s.op - bq, s.store - bq, s.base, s.off))
            .collect();
        assert_eq!(got_q, vec![(0x00, 0x08, 0x0c, 0, 0)]);

        // R) FCSEL into another register keeps BOTH the original op result and the selected result live until overwritten
        let fcsel_keeps_original: [u32; 5] = [
            0xbd400260, // ldr s0, [x19]
            0x1e212800, // fadd s0, s0, s1
            0x1e234c02, // fcsel s2, s0, s3, mi
            0xbd000260, // str s0, [x19] (stores original s0)
            0xd65f03c0, // ret
        ];
        let (im_r1, br1) = make_img(&fcsel_keeps_original);
        let got_r1: Vec<(i64, i64, i64, u32, i64, u32)> = sites(&im_r1, br1, br1 + 4 * fcsel_keeps_original.len() as i64)
            .iter()
            .map(|s| (s.load - br1, s.op - br1, s.store - br1, s.base, s.off, s.src))
            .collect();
        assert_eq!(got_r1, vec![(0x00, 0x04, 0x0c, 19, 0, 0)]);

        let fcsel_stores_selected: [u32; 5] = [
            0xbd400260, // ldr s0, [x19]
            0x1e212800, // fadd s0, s0, s1
            0x1e234c02, // fcsel s2, s0, s3, mi
            0xbd000262, // str s2, [x19] (stores selected s2)
            0xd65f03c0, // ret
        ];
        let (im_r2, br2) = make_img(&fcsel_stores_selected);
        let got_r2: Vec<(i64, i64, i64, u32, i64, u32)> = sites(&im_r2, br2, br2 + 4 * fcsel_stores_selected.len() as i64)
            .iter()
            .map(|s| (s.load - br2, s.op - br2, s.store - br2, s.base, s.off, s.src))
            .collect();
        assert_eq!(got_r2, vec![(0x00, 0x04, 0x0c, 19, 0, 2)]);

        let fcsel_clobbered_original: [u32; 6] = [
            0xbd400260, // ldr s0, [x19]
            0x1e212800, // fadd s0, s0, s1
            0x1e234c02, // fcsel s2, s0, s3, mi
            0x1e201000, // fmov s0, #2.0 (clobbers s0 while s2 remains live)
            0xbd000260, // str s0, [x19] (must be rejected)
            0xd65f03c0, // ret
        ];
        let (im_r3, br3) = make_img(&fcsel_clobbered_original);
        assert!(sites(&im_r3, br3, br3 + 4 * fcsel_clobbered_original.len() as i64).is_empty());

        // S) Always-true FCSEL/CSEL (AL/NV) unconditionally selects Rn, so overwriting with an unrelated Rn must be rejected
        let fcsel_al_clobbers: [u32; 5] = [
            0xbd400260, // ldr s0, [x19]
            0x1e212800, // fadd s0, s0, s1
            0x1e20ec60, // fcsel s0, s3, s0, al (always selects unrelated s3)
            0xbd000260, // str s0, [x19]
            0xd65f03c0, // ret
        ];
        let (im_s1, bs1) = make_img(&fcsel_al_clobbers);
        assert!(sites(&im_s1, bs1, bs1 + 4 * fcsel_al_clobbers.len() as i64).is_empty());

        let csel_al_clobbers: [u32; 5] = [
            0xb9400268, // ldr w8, [x19]
            0x11000508, // add w8, w8, #1
            0x1a88e128, // csel w8, w9, w8, al (always selects unrelated w9)
            0xb9000268, // str w8, [x19]
            0xd65f03c0, // ret
        ];
        let (im_s2, bs2) = make_img(&csel_al_clobbers);
        assert!(sites(&im_s2, bs2, bs2 + 4 * csel_al_clobbers.len() as i64).is_empty());

        // T) AdvSIMD structure load writing v0 must NOT invalidate unrelated live FP register s2
        let ld1_preserves_other: [u32; 6] = [
            0xbd400260, // ldr s0, [x19]
            0x1e212800, // fadd s0, s0, s1
            0x1e234c02, // fcsel s2, s0, s3, mi
            0x0d408280, // ld1 {v0.s}[0], [x20] (clobbers v0 only, leaves s2 intact)
            0xbd000262, // str s2, [x19]
            0xd65f03c0, // ret
        ];
        let (im_t, bt) = make_img(&ld1_preserves_other);
        let got_t: Vec<(i64, i64, i64, u32, i64, u32)> = sites(&im_t, bt, bt + 4 * ld1_preserves_other.len() as i64)
            .iter()
            .map(|s| (s.load - bt, s.op - bt, s.store - bt, s.base, s.off, s.src))
            .collect();
        assert_eq!(got_t, vec![(0x00, 0x04, 0x10, 19, 0, 2)]);

        // U) AdvSIMD structure load writing v19 (no writeback) must NOT invalidate GPR base x19
        let ld1_preserves_gpr: [u32; 5] = [
            0xbd400260, // ldr s0, [x19]
            0x1e212800, // fadd s0, s0, s1
            0x4c407a93, // ld1 {v19.4s}, [x20] (writes v19, NOT x19)
            0xbd000260, // str s0, [x19]
            0xd65f03c0, // ret
        ];
        let (im_u, bu) = make_img(&ld1_preserves_gpr);
        let got_u: Vec<(i64, i64, i64, u32, i64)> = sites(&im_u, bu, bu + 4 * ld1_preserves_gpr.len() as i64)
            .iter()
            .map(|s| (s.load - bu, s.op - bu, s.store - bu, s.base, s.off))
            .collect();
        assert_eq!(got_u, vec![(0x00, 0x04, 0x0c, 19, 0)]);

        // V) Always-taken branch (B.AL) ends straight-line code so unreachable fallthrough stores are rejected
        let b_al_unreachable: [u32; 7] = [
            0xbd400260, // ldr s0, [x19]
            0x1e212800, // fadd s0, s0, s1
            0x5400006e, // b.al +12 (jumps to fmov s0, #2.0; fallthrough unreachable)
            0x91000529, // add x9, x9, #1
            0xbd000260, // str s0, [x19] (unreachable)
            0x1e201000, // fmov s0, #2.0
            0xbd000260, // str s0, [x19]
        ];
        let (im_v, bv) = make_img(&b_al_unreachable);
        assert!(sites(&im_v, bv, bv + 4 * b_al_unreachable.len() as i64).is_empty());

        // W) FMAX / FMIN / FMAXNM / FMINNM of the op's result is a clamp: the site stays; of other registers, an overwrite
        for clamp in [0x1e224800, 0x1e225800, 0x1e226800, 0x1e227800u32] {
            // ldr s0, [x19]; fadd s0, s0, s1; <clamp> s0, s0, s2; str s0, [x19]; ret
            let (im, b) = make_img(&[0xbd400260, 0x1e212800, clamp, 0xbd000260, 0xd65f03c0]);
            assert_eq!(sites(&im, b, b + 20).iter().map(|s| (s.op - b, s.store - b)).collect::<Vec<_>>(), vec![(4, 12)], "{clamp:x}");
            let (im, b) = make_img(&[0xbd400260, 0x1e212800, clamp | 3 << 5, 0xbd000260, 0xd65f03c0]); // <clamp> s0, s3, s2
            assert!(sites(&im, b, b + 20).is_empty(), "{clamp:x}");
        }

        // X) xN and sN are different registers: ldr s0, [x1]; <v>; fadd s0, s0, s1; <v>; str s0, [x1]; ret
        // fmov s1, #1.0; ldr s1, [x9, x8]; ldr q1, [x9]; fmul s1, s2, s3 (not x1); fcvtzs w0, s0; fmov w0, s0; umov w0, v2.s[0] (not s0)
        for v in [0x1e2e1001, 0xbc686921, 0x3dc00121, 0x1e230841, 0x1e380000, 0x1e260000, 0x0e043c40u32] {
            let (im, b) = make_img(&[0xbd400020, v, 0x1e212800, v, 0xbd000020, 0xd65f03c0]);
            assert_eq!(sites(&im, b, b + 24).iter().map(|s| (s.op - b, s.store - b)).collect::<Vec<_>>(), vec![(8, 16)], "{v:x}");
        }
        // and the real writes still end the site: fcvtzs w1, s2; fcvtzs w1, s2, #8; fmov w1, s2; umov w1, v2.s[0]; scvtf s0, w9; fmov s0, w9
        for v in [0x1e380041, 0x1e18e041, 0x1e260041, 0x0e043c41, 0x1e220120, 0x1e270120u32] {
            let (im, b) = make_img(&[0xbd400020, 0x1e212800, v, 0xbd000020, 0xd65f03c0]);
            assert!(sites(&im, b, b + 20).is_empty(), "{v:x}");
        }
    }

    /// the store through a copy of the base and the store reached by a conditional branch (the stick tracker's forms,
    /// 0x710055a7ec: its first octant through x0 / x19, the double-push window counted down on two paths)
    #[test]
    fn site_paths() {
        let words: [u32; 31] = [
            // ldr w8, [x0, #0x178]; mov x20, x1; mov x19, x0; subs w9, w8, #1; b.lt +12; mov w8, w9; str w9, [x19, #0x178]; ret
            0xb9417808, 0xaa0103f4, 0xaa0003f3, 0x71000509, 0x5400006b, 0x2a0903e8, 0xb9017a69, 0xd65f03c0,
            // 0x20: ldr w8, [x19, #0x1ec]; subs w8, w8, #1; b.lt +8; str w8, [x19, #0x1ec]; ret
            0xb941ee68, 0x71000508, 0x5400004b, 0xb901ee68, 0xd65f03c0,
            // 0x34: ldr w8, [x19, #0x1ec]; subs w8, w8, #1; b.ge 0x2c; b 0x30
            0xb941ee68, 0x71000508, 0x54ffff8a, 0x17fffffc,
            // 0x44: ldr w8, [x0, #16]; mov x19, x0; mov x19, x2; sub w8, w8, #1; str w8, [x19, #16]; ret: another object
            0xb9401008, 0xaa0003f3, 0xaa0203f3, 0x51000508, 0xb9001268, 0xd65f03c0,
            // 0x5c: ldr s0, [x19, #20]; ldr w8, [x19, #756]; cbz w8, 0x6c; ret; 0x6c: fmov s1, #-1.0; fadd s0, s0, s1;
            // str s0, [x19, #20]; ret: a combo row's timer
            0xbd401660, 0xb942f668, 0x34000048, 0xd65f03c0, 0x1e3e1001, 0x1e212800, 0xbd001660, 0xd65f03c0,
        ];
        let mut img = vec![0u8; 0x1000];
        img.extend(words.iter().flat_map(|w| w.to_le_bytes()));
        let b = 0x7100000000i64;
        let im = Image {
            img,
            base: b,
            file_off: 0x1000,
            text_size: 4 * words.len() as i64,
            orig_text_size: 4 * words.len() as i64,
            rela: 0,
            relasz: 0,
            jmprel: 0,
            pltrelsz: 0,
            symtab: 0,
            strtab: 0,
            patches: Default::default(),
            fps_counters: Default::default(),
            switches: Default::default(),
            game: false,
        };
        let got: Vec<(i64, i64, i64, u32, i64)> =
            sites(&im, b, b + 4 * words.len() as i64).iter().map(|s| (s.load - b, s.op - b, s.store - b, s.base, s.off)).collect();
        assert_eq!(got, vec![(0x00, 0x0c, 0x18, 0, 0x178), (0x20, 0x24, 0x2c, 19, 0x1ec), (0x34, 0x38, 0x2c, 19, 0x1ec), (0x5c, 0x70, 0x74, 19, 20)]);
        assert_eq!(cond_target(0x54ffff8a, b + 0x3c), Some(b + 0x2c));
        assert_eq!(cond_target(0x17fffffc, b + 0x40), None);
    }
}
