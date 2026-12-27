//! CP4B/4C: Constant `.rodata` TBL folding + LLVM-assisted function-local register shadowing.
//!
//! Runs at function granularity in `lifter/eh.rs` (keeping `Fn::lift` / `lift_words` byte-for-byte intact).
//! - `RoData` indexes immutable file-backed read-only PT_LOAD segments, excluding all RELA/JMPREL relocations,
//!   instruction patches, and runtime mod switches.
//! - `fold_const_tbl` tracks straight-line GPR addresses and vector byte constants per basic block and folds
//!   1- and 2-register `v_tbl` (with `tbx == 0`) into single/dual constant-mask `v_tbl1_c` / `v_tbl2_c` calls.
//! - `shadow_function` promotes touched `c->x[N]` and `c->v[N]` into non-address-taken C locals (`rxN`, `rvN`),
//!   loaded before the EH landing-pad dispatch switch, flushed before calls/svc/traps/returns/tail-calls, and
//!   reloaded after non-tail calls.

use super::Image;
use crate::util::{bits, sext, u32_at, u64_at};
use std::collections::{HashMap, HashSet};

/// Mode for `AGBUILD_REGSHADOW`:
/// - 0: disabled (default unless enabled)
/// - 1: leaf functions only (0 non-tail calls)
/// - 2: leaf + low-call-density functions
/// - 3: all eligible functions (excluding tiny call-dominated thunks)
pub fn regshadow_mode() -> u8 {
    match std::env::var("AGBUILD_REGSHADOW").ok().as_deref() {
        Some("0") | None => 0,
        Some("1") => 1,
        Some("2") => 2,
        Some("3") => 3,
        Some(other) => other.trim().parse::<u8>().unwrap_or(0),
    }
}

/// Optional comma-separated hex allowlist (`AGBUILD_REGSHADOW_ONLY=7100bd2f40,7100cca690`).
pub fn regshadow_allowlist() -> Option<HashSet<i64>> {
    let v = std::env::var("AGBUILD_REGSHADOW_ONLY").ok()?;
    let trimmed = v.trim();
    if trimmed.is_empty() {
        return None;
    }
    let mut set = HashSet::new();
    for part in trimmed.split(',') {
        let p = part.trim().trim_start_matches("0x").trim_start_matches("0X");
        if let Ok(addr) = i64::from_str_radix(p, 16) {
            set.insert(addr);
        }
    }
    Some(set)
}

/// Constant `.rodata` TBL folding (`AGBUILD_CONST_TBL=0|1`, default 1).
pub fn const_tbl_on() -> bool {
    std::env::var("AGBUILD_CONST_TBL").map_or(true, |v| v.trim() != "0")
}

/// Immutable file-backed read-only segments of an ELF `Image`, excluding relocations, patches, and mod switches.
pub struct RoData {
    /// (vaddr_lo, vaddr_hi, file_off) for each non-writable PT_LOAD segment
    segs: Vec<(i64, i64, usize)>,
    /// sorted list of relocated/patched/switched guest byte-range starts (each conservatively reserves [a, a+8))
    excluded: Vec<i64>,
}

impl RoData {
    pub fn from_image(im: &Image) -> RoData {
        let mut segs = Vec::new();
        if im.img.len() >= 0x40 {
            let phoff = u64_at(&im.img, 0x20) as usize;
            let phnum = u16_at_img(&im.img, 0x38) as usize;
            for i in 0..phnum {
                let p = phoff + i * 0x38;
                if p + 0x38 > im.img.len() {
                    break;
                }
                let p_type = u32_at(&im.img, p);
                let p_flags = u32_at(&im.img, p + 4);
                let p_offset = u64_at(&im.img, p + 8) as usize;
                let p_vaddr = u64_at(&im.img, p + 16) as i64;
                let p_filesz = u64_at(&im.img, p + 32) as i64;
                // PT_LOAD (1) without PF_W (2)
                if p_type == 1 && (p_flags & 2) == 0 && p_filesz > 0 {
                    let lo = im.base + p_vaddr;
                    let hi = lo + p_filesz;
                    if p_offset.checked_add(p_filesz as usize).is_some_and(|e| e <= im.img.len()) {
                        segs.push((lo, hi, p_offset));
                    }
                }
            }
        }
        let mut excluded = Vec::new();
        // Exclude every RELA and JMPREL target address
        for (tbl, sz) in [(im.rela, im.relasz), (im.jmprel, im.pltrelsz)] {
            if tbl > 0 && sz > 0 {
                for i in 0..(sz / 24) {
                    let o = im.file_off + (tbl + i * 24) as usize;
                    if o + 24 > im.img.len() {
                        break;
                    }
                    let off = u64_at(&im.img, o) as i64;
                    let addr = if off < im.base { im.base + off } else { off };
                    excluded.push(addr);
                }
            }
        }
        for &pc in im.patches.keys() {
            excluded.push(pc);
        }
        for &off in im.switches.words.keys() {
            excluded.push(im.base + off);
        }
        excluded.sort_unstable();
        excluded.dedup();
        RoData { segs, excluded }
    }

    /// Reads `n` (<= 16) immutable bytes from `[addr, addr + n)`, zero-extended to 16 bytes.
    pub fn read_bytes(&self, im: &Image, addr: i64, n: usize) -> Option<[u8; 16]> {
        if n == 0 || n > 16 {
            return None;
        }
        let end = addr.checked_add(n as i64)?;
        let (seg_lo, _, foff) = self.segs.iter().copied().find(|&(lo, hi, _)| addr >= lo && end <= hi)?;
        // Check that no excluded 8-byte slot [e, e+8) overlaps [addr, end)
        let lo_chk = addr - 7;
        let idx = self.excluded.partition_point(|&e| e < lo_chk);
        if idx < self.excluded.len() && self.excluded[idx] < end {
            return None;
        }
        let o = foff + (addr - seg_lo) as usize;
        if o + n > im.img.len() {
            return None;
        }
        let mut out = [0u8; 16];
        out[..n].copy_from_slice(&im.img[o..o + n]);
        Some(out)
    }
}

fn u16_at_img(b: &[u8], o: usize) -> u16 {
    u16::from_le_bytes(b[o..o + 2].try_into().unwrap())
}

/// Build constant pshufb masks for `TBL` with `len` in 1..=2 and `tbx == 0`.
/// Returns `(use0, m0_lo, m0_hi, use1, m1_lo, m1_hi)`.
pub fn build_tbl_masks(idx: &[u8; 16], len: u32, q: u32) -> (bool, u64, u64, bool, u64, u64) {
    let n = if q != 0 { 16 } else { 8 };
    let mut m0 = [0x80u8; 16];
    let mut m1 = [0x80u8; 16];
    let (mut use0, mut use1) = (false, false);
    for i in 0..n {
        let v = idx[i];
        if v < 16 {
            m0[i] = v;
            use0 = true;
        } else if len >= 2 && v < 32 {
            m1[i] = v - 16;
            use1 = true;
        }
    }
    let lo0 = u64::from_le_bytes(m0[0..8].try_into().unwrap());
    let hi0 = u64::from_le_bytes(m0[8..16].try_into().unwrap());
    let lo1 = u64::from_le_bytes(m1[0..8].try_into().unwrap());
    let hi1 = u64::from_le_bytes(m1[8..16].try_into().unwrap());
    (use0, lo0, hi0, use1, lo1, hi1)
}

/// Extract all `goto L_<hex>;` target PCs referenced in `lines`.
fn branch_targets(lines: &[(i64, String)], pads: &[i64], jt_targets: Option<&std::collections::BTreeSet<i64>>) -> HashSet<i64> {
    let mut t = HashSet::new();
    for &p in pads {
        t.insert(p);
    }
    if let Some(jts) = jt_targets {
        for &p in jts {
            t.insert(p);
        }
    }
    for (_, s) in lines {
        let mut rest = s.as_str();
        while let Some(pos) = rest.find("goto L_") {
            let after = &rest[pos + 7..];
            let hex_len = after.bytes().take_while(|b| b.is_ascii_hexdigit()).count();
            if hex_len > 0 {
                if let Ok(pc) = i64::from_str_radix(&after[..hex_len], 16) {
                    t.insert(pc);
                }
            }
            rest = &after[hex_len..];
        }
    }
    t
}

/// Parse `v_tbl(c, rd, rn, len, rm, q, tbx);`
fn parse_v_tbl(s: &str) -> Option<(u32, u32, u32, u32, u32, u32)> {
    let inner = s.strip_prefix("v_tbl(c, ")?.strip_suffix(");")?;
    let mut it = inner.split(", ").map(|p| p.parse::<u32>().ok());
    Some((it.next()??, it.next()??, it.next()??, it.next()??, it.next()??, it.next()??))
}

/// Find every register index written in `c->x[N]` / `c->v[N]` in a single statement (conservative).
fn stmt_written_regs(s: &str) -> (u32, u32) {
    let (mut wx, mut wv) = (0u32, 0u32);
    let bytes = s.as_bytes();
    let mut i = 0;
    while i + 5 < bytes.len() {
        if &bytes[i..i + 5] == b"c->x[" {
            let mut j = i + 5;
            let mut n = 0u32;
            while j < bytes.len() && bytes[j].is_ascii_digit() {
                n = n * 10 + (bytes[j] - b'0') as u32;
                j += 1;
            }
            if j < bytes.len() && bytes[j] == b']' && n < 32 {
                let after = s[j + 1..].trim_start();
                if (after.starts_with('=') && !after.starts_with("=="))
                    || after.starts_with("+=")
                    || after.starts_with("-=")
                    || after.starts_with("&=")
                    || after.starts_with("|=")
                    || after.starts_with("^=")
                    || after.starts_with("<<=")
                    || after.starts_with(">>=")
                {
                    wx |= 1u32 << n;
                }
            }
            i = j;
            continue;
        }
        if &bytes[i..i + 5] == b"c->v[" {
            let mut j = i + 5;
            let mut n = 0u32;
            while j < bytes.len() && bytes[j].is_ascii_digit() {
                n = n * 10 + (bytes[j] - b'0') as u32;
                j += 1;
            }
            if j < bytes.len() && bytes[j] == b']' && n < 32 {
                // Conservative: any direct assignment, field assignment, or address-taken (except wrv/vget/read-args)
                let after = s[j + 1..].trim_start();
                let before = &s[..i];
                let is_addr = before.ends_with('&');
                if (after.starts_with('=') && !after.starts_with("=="))
                    || after.starts_with('.') && after.contains('=')
                {
                    wv |= 1u32 << n;
                } else if is_addr {
                    let btrim = before[..before.len() - 1].trim_end();
                    // Check if it's the 2nd/3rd argument (preceded by ',') or inside vget( or wrv(
                    let is_vget_or_wrv = btrim.ends_with("vget(") || btrim.ends_with("wrv(a,") || btrim.contains("wrv(") && btrim.ends_with(',');
                    let is_second_arg = btrim.ends_with(',');
                    if !is_vget_or_wrv && !is_second_arg {
                        wv |= 1u32 << n;
                    } else if s.contains("v_ldn_v(") {
                        wv |= 1u32 << n;
                    }
                }
            }
            i = j;
            continue;
        }
        i += 1;
    }
    if let Some((rd, _, _, _, _, _)) = parse_v_tbl(s) {
        wv |= 1u32 << (rd & 31);
    }
    if let Some(pos) = s.find("v_ldn(c, a, ") {
        let rest = &s[pos + 12..];
        if let Some(end) = rest.find(");") {
            let parts: Vec<u32> = rest[..end].split(", ").filter_map(|p| p.parse().ok()).collect();
            if parts.len() == 4 {
                for k in 0..parts[1].min(4) {
                    wv |= 1u32 << ((parts[0] + k) & 31);
                }
            }
        }
    }
    (wx, wv)
}

fn stmt_is_barrier(s: &str) -> bool {
    s.contains("call_indirect(")
        || s.contains("host_import(")
        || s.contains("guest_svc(")
        || s.contains("guest_trap(")
        || s.contains("guest_unimpl(")
        || s.contains("game_mod_on")
        || s.contains("return;")
        || s.contains("goto ")
        || s.contains("(c);")
}

/// Straight-line constant `.rodata` folding for `v_tbl` (len 1 or 2, tbx == 0).
/// Returns number of `v_tbl` sites folded.
pub fn fold_const_tbl(
    im: &Image,
    ro: &RoData,
    entry: i64,
    lines: &mut [(i64, String)],
    pads: &[i64],
    jt_targets: Option<&std::collections::BTreeSet<i64>>,
    has_unbounded_br: bool,
    edited_pcs: &HashSet<i64>,
) -> usize {
    if has_unbounded_br || !lines.iter().any(|(_, s)| s.starts_with("v_tbl(c, ")) {
        return 0;
    }
    let mut targets = branch_targets(lines, pads, jt_targets);
    // Synthetic cave-entry jumps (`goto L_entry;` emitted when min_pc < entry) enter at `entry`.
    targets.insert(entry);
    let mut known_x: [Option<u64>; 31] = [None; 31];
    let mut known_v: [Option<[u8; 16]>; 32] = [None; 32];
    let mut folded = 0usize;

    for (pc, stmt) in lines.iter_mut() {
        let pc = *pc;
        if targets.contains(&pc) {
            known_x = [None; 31];
            known_v = [None; 32];
        }
        if edited_pcs.contains(&pc) || stmt.contains("game_mod_on") {
            known_x = [None; 31];
            known_v = [None; 32];
            continue;
        }
        // Check if this statement is a foldable v_tbl
        if let Some((rd, rn, len, rm, q, tbx)) = parse_v_tbl(stmt) {
            if tbx == 0 && (len == 1 || len == 2) {
                if let Some(idx) = known_v[(rm & 31) as usize] {
                    let (use0, lo0, hi0, use1, lo1, hi1) = build_tbl_masks(&idx, len, q);
                    *stmt = if !use0 && !use1 {
                        format!("vzero(&c->v[{}]);", rd)
                    } else if use0 && !use1 {
                        format!("v_tbl1_c(&c->v[{}], &c->v[{}], 0x{:016x}ULL, 0x{:016x}ULL);", rd, rn, lo0, hi0)
                    } else if !use0 && use1 {
                        format!("v_tbl1_c(&c->v[{}], &c->v[{}], 0x{:016x}ULL, 0x{:016x}ULL);", rd, (rn + 1) & 31, lo1, hi1)
                    } else {
                        format!(
                            "v_tbl2_c(&c->v[{}], &c->v[{}], &c->v[{}], 0x{:016x}ULL, 0x{:016x}ULL, 0x{:016x}ULL, 0x{:016x}ULL);",
                            rd,
                            rn,
                            (rn + 1) & 31,
                            lo0,
                            hi0,
                            lo1,
                            hi1
                        )
                    };
                    known_v[(rd & 31) as usize] = None;
                    folded += 1;
                    continue;
                }
            }
            known_v[(rd & 31) as usize] = None;
            continue;
        }

        if stmt_is_barrier(stmt) {
            known_x = [None; 31];
            known_v = [None; 32];
            continue;
        }

        let w = im.word(pc);
        let (wx, wv) = stmt_written_regs(stmt);

        // Compute new constant facts BEFORE invalidating destinations (handles rd == rn cleanly).
        let mut new_x: Option<(usize, u64)> = None;
        let mut new_v: Option<(usize, [u8; 16])> = None;

        let op0 = bits(w, 28, 25);
        if matches!(op0, 8 | 9) {
            let g = bits(w, 25, 23);
            let rd = bits(w, 4, 0) as usize;
            let sf = bits(w, 31, 31) != 0;
            if matches!(g, 0 | 1) && rd < 31 {
                // ADR / ADRP
                let imm = sext(((bits(w, 23, 5) << 2) | bits(w, 30, 29)) as i64, 21);
                let val = if sf { (pc & !0xfff) + (imm << 12) } else { pc + imm };
                new_x = Some((rd, val as u64));
            } else if g == 2 && sf && bits(w, 30, 29) == 0 && rd < 31 {
                // ADD Xd, Xn, #imm12 (S=0)
                let rn = bits(w, 9, 5) as usize;
                let imm = (bits(w, 21, 10) as u64) << if bits(w, 22, 22) != 0 { 12 } else { 0 };
                if rn < 31 {
                    if let Some(base) = known_x[rn] {
                        new_x = Some((rd, base.wrapping_add(imm)));
                    }
                }
            }
        } else if w & 0xffe0ffe0 == 0xaa0003e0 {
            // MOV Xd, Xm (ORR Xd, XZR, Xm)
            let rd = bits(w, 4, 0) as usize;
            let rm = bits(w, 20, 16) as usize;
            if rd < 31 && rm < 31 {
                if let Some(v) = known_x[rm] {
                    new_x = Some((rd, v));
                }
            }
        } else if matches!(op0, 4 | 6 | 12 | 14) {
            let v = bits(w, 26, 26) != 0;
            let g = bits(w, 29, 27);
            let rt = bits(w, 4, 0) as usize;
            if v && g == 7 && bits(w, 24, 24) != 0 {
                // LDR Bt/Ht/St/Dt/Qt, [Xn, #uimm] (unsigned offset, no writeback)
                let (size, opc) = (bits(w, 31, 30), bits(w, 23, 22));
                if (opc & 1) != 0 && !(opc & 2 != 0 && size != 0) {
                    let nbytes = if opc & 2 != 0 { 16usize } else { 1usize << size };
                    let scale = if opc & 2 != 0 { 4 } else { size };
                    let rn = bits(w, 9, 5) as usize;
                    if rn < 31 && matches!(nbytes, 8 | 16) {
                        if let Some(base) = known_x[rn] {
                            let addr = base.wrapping_add((bits(w, 21, 10) as u64) << scale);
                            if let Some(bytes) = ro.read_bytes(im, addr as i64, nbytes) {
                                new_v = Some((rt, bytes));
                            }
                        }
                    }
                }
            } else if v && g == 3 && bits(w, 24, 24) == 0 {
                // LDR St/Dt/Qt, [PC, #lit]
                let opc = bits(w, 31, 30);
                let nbytes = (4usize << opc).min(16);
                if matches!(nbytes, 8 | 16) {
                    let addr = pc + sext(bits(w, 23, 5) as i64, 19) * 4;
                    if let Some(bytes) = ro.read_bytes(im, addr, nbytes) {
                        new_v = Some((rt, bytes));
                    }
                }
            }
        } else if w & 0xbfe0fc00 == 0x0ea01c00 {
            let rn = bits(w, 9, 5) as usize;
            let rm = bits(w, 20, 16) as usize;
            let rd = bits(w, 4, 0) as usize;
            if rn == rm {
                if let Some(mut bytes) = known_v[rn] {
                    if bits(w, 30, 30) == 0 {
                        bytes[8..16].fill(0);
                    }
                    new_v = Some((rd, bytes));
                }
            }
        }

        // Invalidate every register written by this statement
        for k in 0..31 {
            if (wx >> k) & 1 != 0 {
                known_x[k] = None;
            }
        }
        for k in 0..32 {
            if (wv >> k) & 1 != 0 {
                known_v[k] = None;
            }
        }
        if let Some((rd, val)) = new_x {
            known_x[rd] = Some(val);
        }
        if let Some((rd, bytes)) = new_v {
            known_v[rd] = Some(bytes);
        }
    }

    folded
}

/// Output of `shadow_function`: prologue declarations and flush snippets for function-end/dispatch.
pub struct ShadowInfo {
    pub decls: String,
    /// Full flush of all written registers (used by `L_dispatch` fallback when CFG sync is unavailable).
    pub flush_written: String,
    /// Exact CFG-computed flush for the synthetic end-of-function fallthrough / implicit return epilogue.
    pub exit_flush: String,
}

fn is_ident_byte(b: u8) -> bool {
    b == b'_' || b.is_ascii_alphanumeric()
}

/// Verify that every bare identifier `c` in `stmt` is one of the known safe patterns.
fn check_c_uses_safe(stmt: &str) -> bool {
    let b = stmt.as_bytes();
    let mut i = 0;
    while i < b.len() {
        if b[i] == b'c'
            && (i == 0 || !is_ident_byte(b[i - 1]))
            && (i + 1 == b.len() || !is_ident_byte(b[i + 1]))
        {
            // Ignore 'c' inside string literals (e.g. guest_trap("...", ...))
            if b[..i].iter().filter(|&&ch| ch == b'"').count() % 2 == 1 {
                i += 1;
                continue;
            }
            let after = &stmt[i + 1..];
            let before = &stmt[..i];
            let ok = if after.starts_with("->") {
                let fld = &after[2..];
                fld.starts_with("x[")
                    || fld.starts_with("v[")
                    || fld.starts_with("tpidr")
                    || fld.starts_with("ex_addr")
                    || fld.starts_with("ex_val")
                    || fld.starts_with("ex_fail")
                    || fld.starts_with("fn")
                    || fld.starts_with("N")
                    || fld.starts_with("Z")
                    || fld.starts_with("C")
                    || fld.starts_with("V")
            } else if before.ends_with("fl_out(") || before.ends_with("fl_in(") {
                true
            } else if before.ends_with("stx8(")
                || before.ends_with("stx16(")
                || before.ends_with("stx32(")
                || before.ends_with("stx64(")
                || before.ends_with("stx128(")
            {
                true
            } else if before.ends_with("adds64(")
                || before.ends_with("adds32(")
                || before.ends_with("logic64(")
                || before.ends_with("logic32(")
                || before.ends_with("set_nzcv(")
                || before.ends_with("cond(")
                || before.ends_with("fcmp(")
            {
                true
            } else if before.ends_with("call_indirect(")
                || before.ends_with("host_import(")
                || before.ends_with("guest_svc(")
            {
                true
            } else if after.starts_with(')') && before.ends_with('(') {
                // Direct call: f_<hex>(c) or h_<name>(c)
                let fn_end = before.len() - 1;
                let fn_start = before[..fn_end]
                    .rfind(|ch: char| !(ch == '_' || ch.is_ascii_alphanumeric()))
                    .map_or(0, |p| p + 1);
                let fname = &before[fn_start..fn_end];
                fname.starts_with("f_") || fname.starts_with("h_")
            } else {
                false
            };
            if !ok {
                return false;
            }
        }
        i += 1;
    }
    true
}

/// Find the call substring inside a statement, if any.
/// Returns `Some((start, end, is_tail, is_indirect))` where `stmt[start..end]` is the call statement (ending in `;`).
fn find_call_span(stmt: &str) -> Option<(usize, usize, bool, bool)> {
    // Check for call_indirect(c, ...);
    if let Some(pos) = stmt.find("call_indirect(c, ") {
        let rest = &stmt[pos..];
        let end = pos + rest.find(");")? + 2;
        let tail = stmt[end..].trim_start().starts_with("return;");
        return Some((pos, end, tail, true));
    }
    if let Some(pos) = stmt.find("host_import(c, ") {
        let rest = &stmt[pos..];
        let end = pos + rest.find(");")? + 2;
        let tail = stmt[end..].trim_start().starts_with("return;");
        return Some((pos, end, tail, false));
    }
    if let Some(pos) = stmt.find("guest_svc(c, ") {
        let rest = &stmt[pos..];
        let end = pos + rest.find(");")? + 2;
        return Some((pos, end, false, false));
    }
    // Direct call: f_<hex>(c); or h_<name>(c);
    let mut scan = 0;
    while let Some(rel) = stmt[scan..].find("(c);") {
        let paren = scan + rel;
        let fn_start = stmt[..paren]
            .rfind(|ch: char| !(ch == '_' || ch.is_ascii_alphanumeric()))
            .map_or(0, |p| p + 1);
        let fname = &stmt[fn_start..paren];
        if fname.starts_with("f_") || fname.starts_with("h_") {
            let end = paren + 4;
            let tail = stmt[end..].trim_start().starts_with("return;");
            return Some((fn_start, end, tail, false));
        }
        scan = paren + 4;
    }
    None
}

fn build_sync_list(x_mask: u32, v_mask: u32, to_ctx: bool) -> String {
    let mut s = String::new();
    for k in 0..32u32 {
        if (x_mask >> k) & 1 != 0 {
            if to_ctx {
                s += &format!("c->x[{}] = rx{}; ", k, k);
            } else {
                s += &format!("rx{} = c->x[{}]; ", k, k);
            }
        }
    }
    for k in 0..32u32 {
        if (v_mask >> k) & 1 != 0 {
            if to_ctx {
                s += &format!("c->v[{}] = rv{}; ", k, k);
            } else {
                s += &format!("rv{} = c->v[{}]; ", k, k);
            }
        }
    }
    s
}

/// Extract every `goto L_<hex>;` label PC referenced by `stmt`.
fn extract_goto_targets(stmt: &str, out: &mut Vec<i64>) -> bool {
    let mut scan = 0;
    while let Some(rel) = stmt[scan..].find("goto L_") {
        let pos = scan + rel + 7;
        let rest = &stmt[pos..];
        let end = rest.find(';').unwrap_or(rest.len());
        let lbl = &rest[..end];
        if let Ok(pc) = i64::from_str_radix(lbl, 16) {
            out.push(pc);
        } else {
            return false;
        }
        scan = pos + end;
    }
    true
}

/// Conservative check for whether control can fall through `stmt` to the next statement.
fn stmt_can_fallthrough(stmt: &str) -> bool {
    let t = stmt.trim();
    if t.starts_with("goto L_") {
        return false;
    }
    if t == "return;" || t == "{ fl_out(c, &fl); return; }" {
        return false;
    }
    if !t.starts_with("if (") && !t.starts_with("if(") && !t.starts_with("switch") {
        if t.ends_with("return; }") || t.ends_with("return;") {
            return false;
        }
        if t.contains("guest_trap(") || t.contains("guest_unimpl(") {
            return false;
        }
    }
    if t.starts_with("switch")
        && !t.contains("break;")
        && (t.contains("default: goto L_") || t.contains("default: guest_trap("))
    {
        return false;
    }
    true
}

/// Pure full-register overwrite kill mask (conservative: only unconditional top-level GPR assignments
/// that do not read the destination register on the RHS).
/// Note: vector lane insertions (`vset`/`vset_l`) are read-modify-write and MUST NEVER be treated as kills.
fn stmt_kill_regs(stmt: &str) -> (u32, u32) {
    let t = stmt.trim();
    if t.starts_with("if ") || t.starts_with("if(") || t.starts_with("switch") || t.contains("goto ") {
        return (0, 0);
    }
    // Single top-level statement only (one ';' at end)
    if t.bytes().filter(|&b| b == b';').count() != 1 || !t.ends_with(';') {
        return (0, 0);
    }
    // Pattern 1: c->x[N] = <rhs>;
    if let Some(rest) = t.strip_prefix("c->x[") {
        if let Some(rb) = rest.find("] = ") {
            if let Ok(n) = rest[..rb].parse::<u32>() {
                if n < 32 {
                    let rhs = &rest[rb + 4..];
                    let pat = format!("c->x[{}]", n);
                    if !rhs.contains(&pat) {
                        return (1u32 << n, 0);
                    }
                }
            }
        }
    }
    (0, 0)
}

struct CallSyncPlan {
    /// Per-statement flush masks right before call/return/tail-call/trap
    flush_x: Vec<u32>,
    flush_v: Vec<u32>,
    /// Per-statement reload masks right after non-tail calls
    reload_x: Vec<u32>,
    reload_v: Vec<u32>,
    /// Exact flush masks for the synthetic end-of-function fallthrough / implicit return epilogue
    exit_flush_x: u32,
    exit_flush_v: u32,
}

/// Compute exact conservative CFG forward may-be-dirty and backward need-for-read-or-flush masks.
/// Models conditional tail calls (bypass edge preserves dirty state & successor liveness) and a
/// synthetic fallthrough `EXIT` node (index `n`) for the epilogue emitted by `lifter/eh.rs`.
/// Returns `None` if CFG contains dynamic dispatch (`L_dispatch`), unresolvable jump targets,
/// multiple calls in one statement, or conditional non-tail calls.
fn compute_cfg_sync(
    pcs: &[i64],
    work: &[String],
    call_spans: &[Option<(usize, usize, bool, bool)>],
) -> Option<CallSyncPlan> {
    let n = work.len();
    let exit_node = n;
    let mut pc_to_idx: HashMap<i64, usize> = HashMap::with_capacity(n);
    for (i, &pc) in pcs.iter().enumerate() {
        pc_to_idx.insert(pc, i);
    }

    let mut succs: Vec<Vec<usize>> = vec![Vec::new(); n + 1];
    let mut call_is_cond = vec![false; n];
    let mut targets = Vec::new();
    for (i, s) in work.iter().enumerate() {
        if s.contains("L_dispatch") {
            return None;
        }
        targets.clear();
        if !extract_goto_targets(s, &mut targets) {
            return None;
        }
        for &tpc in &targets {
            let &ti = pc_to_idx.get(&tpc)?;
            if !succs[i].contains(&ti) {
                succs[i].push(ti);
            }
        }
        if let Some((cs, ce, is_tail, _)) = call_spans[i] {
            // Defensive: bail out if a single statement contains more than one call
            if find_call_span(&s[ce..]).is_some() {
                return None;
            }
            let t = s.trim();
            let cond = t.starts_with("if ") || t.starts_with("if(") || t.starts_with("switch");
            if cond {
                // Only braced conditional tail calls (`if (cond) { ... call; return; }`) are supported
                if !is_tail || !s[..cs].contains('{') {
                    return None;
                }
                call_is_cond[i] = true;
            } else if is_tail && stmt_can_fallthrough(s) {
                return None;
            }
        }
        if stmt_can_fallthrough(s) {
            let next_node = if i + 1 < n { i + 1 } else { exit_node };
            if !succs[i].contains(&next_node) {
                succs[i].push(next_node);
            }
        }
    }

    // Per-statement masks
    let mut pre_wx = vec![0u32; n];
    let mut pre_wv = vec![0u32; n];
    let mut post_wx = vec![0u32; n];
    let mut post_wv = vec![0u32; n];
    let mut pre_tx = vec![0u32; n];
    let mut pre_tv = vec![0u32; n];
    let mut post_tx = vec![0u32; n];
    let mut post_tv = vec![0u32; n];
    let mut kill_x = vec![0u32; n];
    let mut kill_v = vec![0u32; n];
    let mut is_exit = vec![false; n];

    for (i, s) in work.iter().enumerate() {
        if let Some((cs, ce, is_tail, _)) = call_spans[i] {
            let pre = &s[..cs];
            let post = &s[ce..];
            let (wx0, wv0) = stmt_written_regs(pre);
            let (wx1, wv1) = stmt_written_regs(post);
            pre_wx[i] = wx0;
            pre_wv[i] = wv0;
            post_wx[i] = wx1;
            post_wv[i] = wv1;
            // Include call expression itself (e.g. call_indirect(c, c->x[9])) in pre_t
            scan_touched_regs(&s[..ce], &mut pre_tx[i], &mut pre_tv[i]);
            scan_touched_regs(post, &mut post_tx[i], &mut post_tv[i]);
            if is_tail {
                is_exit[i] = true;
            }
        } else {
            let (wx, wv) = stmt_written_regs(s);
            pre_wx[i] = wx;
            pre_wv[i] = wv;
            scan_touched_regs(s, &mut pre_tx[i], &mut pre_tv[i]);
            let (kx, kv) = stmt_kill_regs(s);
            kill_x[i] = kx;
            kill_v[i] = kv;
            if s.contains("return;") || s.contains("guest_trap(") || s.contains("guest_unimpl(") {
                is_exit[i] = true;
            }
        }
    }

    // Pass 1: Forward may-be-dirty fixed-point (including synthetic EXIT node at index `n`)
    let mut din_x = vec![0u32; n + 1];
    let mut din_v = vec![0u32; n + 1];
    let mut flush_x = vec![0u32; n];
    let mut flush_v = vec![0u32; n];
    let mut changed = true;
    while changed {
        changed = false;
        for i in 0..n {
            let (out_x, out_v) = if let Some((_, _, is_tail, _)) = call_spans[i] {
                flush_x[i] = din_x[i] | pre_wx[i];
                flush_v[i] = din_v[i] | pre_wv[i];
                if is_tail {
                    if call_is_cond[i] {
                        // Untaken branch skips the flush and preserves incoming dirty masks
                        (din_x[i] | pre_wx[i], din_v[i] | pre_wv[i])
                    } else {
                        (0, 0)
                    }
                } else {
                    (post_wx[i], post_wv[i])
                }
            } else if is_exit[i] {
                flush_x[i] = din_x[i] | pre_wx[i];
                flush_v[i] = din_v[i] | pre_wv[i];
                if stmt_can_fallthrough(&work[i]) {
                    (din_x[i] | pre_wx[i], din_v[i] | pre_wv[i])
                } else {
                    (0, 0)
                }
            } else {
                (din_x[i] | pre_wx[i], din_v[i] | pre_wv[i])
            };
            for &su in &succs[i] {
                let nx = din_x[su] | out_x;
                let nv = din_v[su] | out_v;
                if nx != din_x[su] || nv != din_v[su] {
                    din_x[su] = nx;
                    din_v[su] = nv;
                    changed = true;
                }
            }
        }
    }
    let exit_flush_x = din_x[exit_node];
    let exit_flush_v = din_v[exit_node];

    // Pass 2: Backward need-for-read-or-flush fixed-point
    // Any flush of register k (including the synthetic EXIT epilogue flush) is treated as a USE
    // of local k so no stale local can ever be flushed.
    let mut nin_x = vec![0u32; n + 1];
    let mut nin_v = vec![0u32; n + 1];
    nin_x[exit_node] = exit_flush_x;
    nin_v[exit_node] = exit_flush_v;
    let mut reload_x = vec![0u32; n];
    let mut reload_v = vec![0u32; n];
    changed = true;
    while changed {
        changed = false;
        for i in (0..n).rev() {
            let (mut out_x, mut out_v) = (0u32, 0u32);
            for &su in &succs[i] {
                out_x |= nin_x[su];
                out_v |= nin_v[su];
            }
            let (ix, iv) = if let Some((_, _, is_tail, _)) = call_spans[i] {
                if !is_tail {
                    reload_x[i] = out_x | post_tx[i];
                    reload_v[i] = out_v | post_tv[i];
                    (pre_tx[i] | flush_x[i], pre_tv[i] | flush_v[i])
                } else if call_is_cond[i] {
                    // Untaken branch continues to successors; taken branch flushes flush_{x,v}[i]
                    (pre_tx[i] | flush_x[i] | out_x, pre_tv[i] | flush_v[i] | out_v)
                } else {
                    (pre_tx[i] | flush_x[i], pre_tv[i] | flush_v[i])
                }
            } else if is_exit[i] {
                if stmt_can_fallthrough(&work[i]) {
                    (pre_tx[i] | flush_x[i] | out_x, pre_tv[i] | flush_v[i] | out_v)
                } else {
                    (pre_tx[i] | flush_x[i], pre_tv[i] | flush_v[i])
                }
            } else {
                let read_x = pre_tx[i] & !kill_x[i];
                let read_v = pre_tv[i] & !kill_v[i];
                (read_x | (out_x & !kill_x[i]), read_v | (out_v & !kill_v[i]))
            };
            if ix != nin_x[i] || iv != nin_v[i] {
                nin_x[i] = ix;
                nin_v[i] = iv;
                changed = true;
            }
        }
    }

    Some(CallSyncPlan { flush_x, flush_v, reload_x, reload_v, exit_flush_x, exit_flush_v })
}

/// Apply function-local register shadowing to `lines` in place if eligible and sound.
/// Returns `Some(ShadowInfo)` on transformation, or `None` if skipped.
pub fn shadow_function(
    entry: i64,
    lines: &mut [(i64, String)],
    mode: u8,
    allowlist: Option<&HashSet<i64>>,
    has_census: bool,
) -> Option<ShadowInfo> {
    if mode == 0 || has_census || lines.is_empty() || lines.len() > 5000 {
        return None;
    }
    if let Some(allow) = allowlist {
        if !allow.contains(&entry) {
            return None;
        }
    }
    // Never shadow functions containing dynamic mod switches (complex nested if/else around calls)
    if lines.iter().any(|(_, s)| s.contains("game_mod_on")) {
        return None;
    }

    // Count non-tail calls for mode gating
    let mut n_nontail_calls = 0usize;
    for (_, s) in lines.iter() {
        if let Some((_, _, tail, _)) = find_call_span(s) {
            if !tail {
                n_nontail_calls += 1;
            }
        }
    }
    if allowlist.is_none() {
        match mode {
            1 if n_nontail_calls > 0 || lines.len() < 8 => return None,
            2 if (n_nontail_calls == 0 && lines.len() < 8)
                || (n_nontail_calls > 0
                    && !((n_nontail_calls <= 2 && lines.len() >= n_nontail_calls * 20)
                        || (n_nontail_calls <= 5 && lines.len() >= n_nontail_calls * 35)
                        || (n_nontail_calls <= 96 && lines.len() >= n_nontail_calls * 14))) =>
            {
                return None
            }
            3 if n_nontail_calls > 0 && (lines.len() < 12 || lines.len() < n_nontail_calls * 5) => return None,
            _ => {}
        }
    }

    // Stage 1: prepare copies with v_tbl / v_ldn / v_stn converted to explicit-operand forms
    let mut work: Vec<String> = Vec::with_capacity(lines.len());
    let mut pcs: Vec<i64> = Vec::with_capacity(lines.len());
    let (mut touched_x, mut written_x) = (0u32, 0u32);
    let (mut touched_v, mut written_v) = (0u32, 0u32);

    for (pc, orig) in lines.iter() {
        let s = if let Some((rd, rn, len, rm, q, tbx)) = parse_v_tbl(orig) {
            let mut targs = Vec::with_capacity(4);
            for k in 0..4u32 {
                let r = if k < len { (rn + k) & 31 } else { rn & 31 };
                if k < len {
                    touched_v |= 1u32 << r;
                }
                targs.push(format!("&c->v[{}]", r));
            }
            touched_v |= (1u32 << (rm & 31)) | (1u32 << (rd & 31));
            written_v |= 1u32 << (rd & 31);
            format!(
                "v_tbl_v(&c->v[{}], {}, {}, {}, {}, {}, &c->v[{}], {}, {});",
                rd, targs[0], targs[1], targs[2], targs[3], len, rm, q, tbx
            )
        } else if let Some((rewritten, tv, wv)) = rewrite_v_ldn_stn_ctx(orig) {
            touched_v |= tv;
            written_v |= wv;
            rewritten
        } else {
            orig.clone()
        };

        if !check_c_uses_safe(&s) {
            return None;
        }
        // Scan touched & written c->x[N] and c->v[N]
        let (wx, wv) = stmt_written_regs(&s);
        written_x |= wx;
        written_v |= wv;
        scan_touched_regs(&s, &mut touched_x, &mut touched_v);
        pcs.push(*pc);
        work.push(s);
    }

    if touched_x == 0 && touched_v == 0 {
        return None;
    }

    let call_spans: Vec<Option<(usize, usize, bool, bool)>> = work.iter().map(|s| find_call_span(s)).collect();
    let cfg_plan = compute_cfg_sync(&pcs, &work, &call_spans);
    // In mode 2, high-call-count functions (>5 calls) require CFG-pruned sync; skip if L_dispatch prevents CFG pruning.
    if allowlist.is_none() && mode == 2 && n_nontail_calls > 5 && cfg_plan.is_none() {
        return None;
    }

    // Build declarations (loaded at top before EH landing-pad switch)
    let mut decls = String::new();
    let mut x_inits = Vec::new();
    for k in 0..32u32 {
        if (touched_x >> k) & 1 != 0 {
            x_inits.push(format!("rx{} = c->x[{}]", k, k));
        }
    }
    if !x_inits.is_empty() {
        decls += &format!("\n  uint64_t {};", x_inits.join(", "));
    }
    let mut v_inits = Vec::new();
    for k in 0..32u32 {
        if (touched_v >> k) & 1 != 0 {
            v_inits.push(format!("rv{} = c->v[{}]", k, k));
        }
    }
    if !v_inits.is_empty() {
        decls += &format!("\n  V128 {};", v_inits.join(", "));
    }

    let flush_written = build_sync_list(written_x, written_v, true);
    let reload_touched = build_sync_list(touched_x, touched_v, false);

    // Stage 2: rewrite each statement to use rxN / rvN and inject call/return/trap boundaries
    for (idx, s) in work.iter().enumerate() {
        let mut r = replace_ctx_regs(s);
        // Drop vput asm barrier on local V128 registers (never backed by Ctx store buffer)
        r = r
            .replace("vset(&rv", "vset_l(&rv")
            .replace("vlow_f(&rv", "vlow_f_l(&rv")
            .replace("vlow_h(&rv", "vlow_h_l(&rv")
            .replace("vlow_w(&rv", "vlow_w_l(&rv")
            .replace("vlow_df(&rv", "vlow_df_l(&rv")
            .replace("vlow_d(&rv", "vlow_d_l(&rv");

        let flush_here = match &cfg_plan {
            Some(p) => build_sync_list(p.flush_x[idx], p.flush_v[idx], true),
            None => flush_written.clone(),
        };
        let reload_here = match &cfg_plan {
            Some(p) => build_sync_list(p.reload_x[idx], p.reload_v[idx], false),
            None => reload_touched.clone(),
        };

        if let Some((cs, ce, is_tail, is_indirect)) = find_call_span(&r) {
            if is_tail {
                if is_indirect {
                    // { fl_out(c, &fl); call_indirect(c, expr); return; } -> capture expr before flush!
                    let call_str = &r[cs..ce];
                    let expr = call_str
                        .strip_prefix("call_indirect(c, ")
                        .and_then(|t| t.strip_suffix(");"))
                        .unwrap();
                    let new_call = format!("uint64_t _ic = {}; {}call_indirect(c, _ic);", expr, flush_here);
                    r = format!("{}{}{}", &r[..cs], new_call, &r[ce..]);
                } else {
                    r = format!("{}{}{}{}", &r[..cs], flush_here, &r[cs..ce], &r[ce..]);
                }
            } else {
                // Non-tail call: flush dirty right before call, reload live-after right after call.
                r = format!("{}{}{}{}{}", &r[..cs], flush_here, &r[cs..ce], reload_here, &r[ce..]);
            }
        } else if r == "return;" {
            r = if flush_here.is_empty() { r } else { format!("{{ {}return; }}", flush_here) };
        } else if r == "{ fl_out(c, &fl); return; }" {
            r = if flush_here.is_empty() { r } else { format!("{{ {}fl_out(c, &fl); return; }}", flush_here) };
        } else if r.contains("return;") {
            if !flush_here.is_empty() {
                r = r.replace("return;", &format!("{{ {}return; }}", flush_here));
            }
        } else if r.contains("guest_trap(") || r.contains("guest_unimpl(") {
            r = if flush_here.is_empty() { r } else { format!("{{ {}{} }}", flush_here, r) };
        }

        lines[idx].1 = r;
    }

    let exit_flush = match &cfg_plan {
        Some(p) => build_sync_list(p.exit_flush_x, p.exit_flush_v, true),
        None => flush_written.clone(),
    };
    Some(ShadowInfo { decls, flush_written, exit_flush })
}

fn rewrite_v_ldn_stn_ctx(s: &str) -> Option<(String, u32, u32)> {
    let (is_ld, tag) = if s.contains("v_ldn(c, a, ") {
        (true, "v_ldn(c, a, ")
    } else if s.contains("v_stn(c, a, ") {
        (false, "v_stn(c, a, ")
    } else {
        return None;
    };
    let pos = s.find(tag)?;
    let rest = &s[pos + tag.len()..];
    let end = rest.find(");")?;
    let parts: Vec<u32> = rest[..end].split(", ").map(|p| p.parse::<u32>().ok()).collect::<Option<_>>()?;
    if parts.len() != 4 {
        return None;
    }
    let (rt, n, sz, q) = (parts[0], parts[1], parts[2], parts[3]);
    if !(2..=4).contains(&n) {
        return None;
    }
    let mut r_args = Vec::with_capacity(4);
    let mut mask = 0u32;
    for k in 0..4u32 {
        let reg = if k < n { (rt + k) & 31 } else { rt & 31 };
        if k < n {
            mask |= 1u32 << reg;
        }
        r_args.push(format!("&c->v[{}]", reg));
    }
    let repl = format!(
        "{}(a, {}, {}, {}, {}, {}, {}, {});",
        if is_ld { "v_ldn_v" } else { "v_stn_v" },
        r_args[0], r_args[1], r_args[2], r_args[3], n, sz, q
    );
    let mut out = String::with_capacity(s.len() + 32);
    out.push_str(&s[..pos]);
    out.push_str(&repl);
    out.push_str(&rest[end + 2..]);
    Some((out, mask, if is_ld { mask } else { 0 }))
}

fn scan_touched_regs(s: &str, tx: &mut u32, tv: &mut u32) {
    let b = s.as_bytes();
    let mut i = 0;
    while i + 5 < b.len() {
        if &b[i..i + 5] == b"c->x[" || &b[i..i + 5] == b"c->v[" {
            let is_x = b[i + 3] == b'x';
            let mut j = i + 5;
            let mut n = 0u32;
            while j < b.len() && b[j].is_ascii_digit() {
                n = n * 10 + (b[j] - b'0') as u32;
                j += 1;
            }
            if j < b.len() && b[j] == b']' && n < 32 {
                if is_x {
                    *tx |= 1u32 << n;
                } else {
                    *tv |= 1u32 << n;
                }
            }
            i = j;
            continue;
        }
        i += 1;
    }
}

fn replace_ctx_regs(s: &str) -> String {
    let b = s.as_bytes();
    let mut out = String::with_capacity(s.len());
    let mut i = 0;
    while i < b.len() {
        if i + 5 < b.len() && (&b[i..i + 5] == b"c->x[" || &b[i..i + 5] == b"c->v[") {
            let is_x = b[i + 3] == b'x';
            let mut j = i + 5;
            let mut n = 0u32;
            let start_d = j;
            while j < b.len() && b[j].is_ascii_digit() {
                n = n * 10 + (b[j] - b'0') as u32;
                j += 1;
            }
            if j > start_d && j < b.len() && b[j] == b']' && n < 32 {
                out.push_str(if is_x { "rx" } else { "rv" });
                out.push_str(&n.to_string());
                i = j + 1;
                continue;
            }
        }
        out.push(b[i] as char);
        i += 1;
    }
    out
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn tbl_masks_edge_cases() {
        // Mixed 2-table + out-of-range + Q=0 (upper 8 bytes must be 0x80 -> zeroed!)
        let idx: [u8; 16] = [0, 15, 16, 31, 32, 255, 7, 20, 1, 2, 3, 4, 5, 6, 7, 8];
        let (u0, lo0, hi0, u1, lo1, hi1) = build_tbl_masks(&idx, 2, 0);
        assert!(u0 && u1);
        assert_eq!(hi0, 0x8080808080808080);
        assert_eq!(hi1, 0x8080808080808080);
        assert_eq!(lo0.to_le_bytes(), [0, 15, 0x80, 0x80, 0x80, 0x80, 7, 0x80]);
        assert_eq!(lo1.to_le_bytes(), [0x80, 0x80, 0, 15, 0x80, 0x80, 0x80, 4]);

        // 2-table where all indices fall in second register only
        let idx2: [u8; 16] = [16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31];
        let (u0, _, _, u1, lo1, hi1) = build_tbl_masks(&idx2, 2, 1);
        assert!(!u0 && u1);
        assert_eq!(lo1.to_le_bytes(), [0, 1, 2, 3, 4, 5, 6, 7]);
        assert_eq!(hi1.to_le_bytes(), [8, 9, 10, 11, 12, 13, 14, 15]);

        // All out of range -> neither table used
        let idx3: [u8; 16] = [32; 16];
        let (u0, _, _, u1, _, _) = build_tbl_masks(&idx3, 2, 1);
        assert!(!u0 && !u1);
    }

    #[test]
    fn shadow_preserves_blr_and_tailcall_order() {
        let mut lines = vec![
            (0x100, "{ uint64_t t = c->x[8]; c->x[30] = 0x104ULL; fl_out(c, &fl); call_indirect(c, t); fl_in(c, &fl); }".into()),
            (0x104, "{ fl_out(c, &fl); call_indirect(c, c->x[9]); return; }".into()),
            (0x108, "{ fl_out(c, &fl); f_7100001000(c); return; }".into()),
            (0x10c, "{ fl_out(c, &fl); return; }".into()),
        ];
        let info = shadow_function(0x100, &mut lines, 3, Some(&[0x100].into_iter().collect()), false).unwrap();
        assert!(info.decls.contains("rx8 = c->x[8]"));
        assert!(info.decls.contains("rx30 = c->x[30]"));
        // BLR must capture t = rx8 and set rx30 before flushing c->x[30] = rx30; rx9 is live after call so reloaded!
        assert!(lines[0].1.contains("uint64_t t = rx8; rx30 = 0x104ULL; fl_out(c, &fl); c->x[30] = rx30; call_indirect(c, t);"));
        assert!(lines[0].1.contains("rx9 = c->x[9];"));
        assert!(!lines[0].1.contains("rx8 = c->x[8];")); // rx8 is dead after call!
        // Tail indirect call must capture _ic = rx9 before flushing, and must NOT reload after call
        assert!(lines[1].1.contains("uint64_t _ic = rx9; call_indirect(c, _ic); return;"));
        assert!(!lines[1].1.contains("rx9 = c->x[9]"));
    }

    #[test]
    fn cfg_sync_straight_line_pruning() {
        // Straight-line dirty + live + unconditional GPR kill pruning:
        // x1 written before call 1 -> MUST flush before call 1
        // x2 written ONLY after call 1 -> MUST NOT flush before call 1, MUST flush before return
        // x3 read ONLY after call 1 -> MUST reload after call 1
        // x4 overwritten unconditionally after call 1 before read -> MUST NOT reload after call 1
        let mut lines = vec![
            (0x200, "c->x[1] = 42ULL;".into()),
            (0x204, "c->x[30] = 0x208ULL; f_7100001000(c);".into()),
            (0x208, "c->x[4] = 99ULL;".into()),
            (0x20c, "c->x[2] = (uint64_t)(c->x[3] + c->x[4]);".into()),
            (0x210, "return;".into()),
        ];
        shadow_function(0x200, &mut lines, 3, Some(&[0x200].into_iter().collect()), false).unwrap();
        // Call 1 flushes ONLY x1 and x30 (NOT x2 or x4!)
        assert!(lines[1].1.contains("c->x[1] = rx1;"));
        assert!(lines[1].1.contains("c->x[30] = rx30;"));
        assert!(!lines[1].1.contains("c->x[2] = rx2;"));
        assert!(!lines[1].1.contains("c->x[4] = rx4;"));
        // Call 1 reloads ONLY x3 (NOT x1, x2, x4, x30!)
        assert!(lines[1].1.contains("rx3 = c->x[3];"));
        assert!(!lines[1].1.contains("rx1 = c->x[1];"));
        assert!(!lines[1].1.contains("rx4 = c->x[4];"));
        // Return flushes ONLY x2 and x4 (x1 and x30 were already flushed and clean!)
        assert!(lines[4].1.contains("c->x[2] = rx2;"));
        assert!(lines[4].1.contains("c->x[4] = rx4;"));
        assert!(!lines[4].1.contains("c->x[1] = rx1;"));
        assert!(!lines[4].1.contains("c->x[30] = rx30;"));
    }

    #[test]
    fn cfg_cond_tail_call_preserves_dirty_and_live() {
        // Regression for P0-1 (c_015f.c:10430-10438 pattern):
        // x20 written before conditional tail call 1 -> untaken edge MUST keep x20 dirty into tail call 2 AND final return;
        // x5 read only after conditional tail call 1 -> preceding non-tail call MUST reload x5!
        let mut lines = vec![
            (0x300, "c->x[30] = 0x304ULL; f_7100001000(c);".into()),
            (0x304, "c->x[20] = c->x[0];".into()),
            (0x308, "if (c->x[20] == 0) { f_7100002000(c); return; }".into()),
            (0x30c, "c->x[8] = c->x[5];".into()),
            (0x310, "if (c->x[8] != 0) { f_7100003000(c); return; }".into()),
            (0x314, "return;".into()),
        ];
        shadow_function(0x300, &mut lines, 3, Some(&[0x300].into_iter().collect()), false).unwrap();
        // Non-tail call at 0x300 MUST reload x0 (used at 0x304) AND x5 (used on untaken path at 0x30c!)
        assert!(lines[0].1.contains("rx0 = c->x[0];"));
        assert!(lines[0].1.contains("rx5 = c->x[5];"));
        // Conditional tail call 1 flushes x20
        assert!(lines[2].1.contains("c->x[20] = rx20;"));
        // Conditional tail call 2 MUST STILL flush x20 (preserved on untaken bypass edge of tail call 1!) AND x8
        assert!(lines[4].1.contains("c->x[20] = rx20;"));
        assert!(lines[4].1.contains("c->x[8] = rx8;"));
        // Final return MUST ALSO flush x20 and x8
        assert!(lines[5].1.contains("c->x[20] = rx20;"));
        assert!(lines[5].1.contains("c->x[8] = rx8;"));
    }

    #[test]
    fn cfg_vset_partial_lane_never_killed() {
        // Regression for P0-2: vset() modifies a single lane and reads the remaining lanes!
        // A non-tail call before vset(&c->v[0], ...) MUST reload rv0 = c->v[0].
        let mut lines = vec![
            (0x400, "c->x[30] = 0x404ULL; f_7100001000(c);".into()),
            (0x404, "vset(&c->v[0], 3, 1, c->x[8]);".into()),
            (0x408, "return;".into()),
        ];
        shadow_function(0x400, &mut lines, 3, Some(&[0x400].into_iter().collect()), false).unwrap();
        assert!(lines[0].1.contains("rv0 = c->v[0];"), "v0 must be reloaded before partial-lane vset: {}", lines[0].1);
        assert!(lines[0].1.contains("rx8 = c->x[8];"));
        assert!(lines[2].1.contains("c->v[0] = rv0;"));
    }

    #[test]
    fn cfg_synthetic_fallthrough_exit_soundness() {
        // Regression for P0-3:
        // Case A: Final non-tail BL falls through to synthetic epilogue -> exit_flush MUST NOT clobber callee's x0/x30!
        let mut lines_a = vec![
            (0x500, "c->x[0] = c->x[19];".into()),
            (0x504, "c->x[30] = 0x508ULL; f_7100001000(c);".into()),
        ];
        let info_a = shadow_function(0x500, &mut lines_a, 3, Some(&[0x500].into_iter().collect()), false).unwrap();
        assert!(lines_a[1].1.contains("c->x[0] = rx0;"));
        assert!(info_a.exit_flush.is_empty(), "exit_flush must be empty after final BL: {}", info_a.exit_flush);

        // Case B: Diamond into synthetic fallthrough where branch 1 writes x0 and branch 2 calls BL ->
        // exit_flush flushes x0 AND BL MUST reload x0 so branch 2 never overwrites callee's x0 with stale rx0!
        let mut lines_b = vec![
            (0x600, "if (c->x[1] == 0) goto L_60c;".into()),
            (0x604, "c->x[0] = 77ULL;".into()),
            (0x608, "goto L_610;".into()),
            (0x60c, "c->x[30] = 0x610ULL; f_7100001000(c);".into()),
            (0x610, "c->x[2] = 1ULL;".into()),
        ];
        let info_b = shadow_function(0x600, &mut lines_b, 3, Some(&[0x600].into_iter().collect()), false).unwrap();
        assert!(info_b.exit_flush.contains("c->x[0] = rx0;"));
        assert!(info_b.exit_flush.contains("c->x[2] = rx2;"));
        assert!(lines_b[3].1.contains("rx0 = c->x[0];"), "BL must reload x0 because synthetic exit flushes x0: {}", lines_b[3].1);

        // Case C: Final statement is a conditional tail call falling through to synthetic exit
        let mut lines_c = vec![
            (0x700, "c->x[10] = 55ULL;".into()),
            (0x704, "if (c->x[1] == 0) { f_7100001000(c); return; }".into()),
        ];
        let info_c = shadow_function(0x700, &mut lines_c, 3, Some(&[0x700].into_iter().collect()), false).unwrap();
        assert!(lines_c[1].1.contains("c->x[10] = rx10;"));
        assert!(info_c.exit_flush.contains("c->x[10] = rx10;"));
    }

    #[test]
    fn cfg_diamond_loop_backedge_and_multi_exit() {
        // Real diamond + loop back-edge + multiple exits:
        // - Loop writes x6 AFTER call, reads x6 BEFORE call on next iteration -> call MUST flush x6 AND NOT drop it across back-edge
        // - Diamond branch 1 writes x7, branch 2 does NOT write x7, join calls f_join -> call MUST flush x7, and preceding call in branch 2 MUST reload x7
        let mut lines = vec![
            (0x800, "if (c->x[1] == 0) goto L_80c;".into()),
            (0x804, "c->x[7] = 123ULL;".into()),
            (0x808, "goto L_810;".into()),
            (0x80c, "c->x[30] = 0x810ULL; f_7100001000(c);".into()),
            (0x810, "c->x[3] = c->x[6];".into()),
            (0x814, "c->x[30] = 0x818ULL; f_7100002000(c);".into()),
            (0x818, "c->x[6] = c->x[0];".into()),
            (0x81c, "if (c->x[6] != 0) goto L_810;".into()),
            (0x820, "if (c->x[2] != 0) return;".into()),
            (0x824, "c->x[4] = c->x[6];".into()),
            (0x828, "return;".into()),
        ];
        shadow_function(0x800, &mut lines, 3, Some(&[0x800].into_iter().collect()), false).unwrap();
        // Call at 0x80c MUST reload x7 (because join's call at 0x814 flushes x7 from branch 1!) AND x6 (read at 0x810!)
        assert!(lines[3].1.contains("rx7 = c->x[7];"), "0x80c must reload x7: {}", lines[3].1);
        assert!(lines[3].1.contains("rx6 = c->x[6];"), "0x80c must reload x6: {}", lines[3].1);
        // Call at 0x814 MUST flush x3, x6 (written at 0x818 along back-edge!), x7 (written at 0x804), x30
        assert!(lines[5].1.contains("c->x[3] = rx3;"));
        assert!(lines[5].1.contains("c->x[6] = rx6;"), "0x814 must flush x6 from loop back-edge: {}", lines[5].1);
        assert!(lines[5].1.contains("c->x[7] = rx7;"));
        // Call at 0x814 MUST reload x0 (used at 0x818) and x2 (used at 0x820)
        assert!(lines[5].1.contains("rx0 = c->x[0];"));
        assert!(lines[5].1.contains("rx2 = c->x[2];"));
        // Both conditional return (0x820) and final return (0x828) MUST flush x6 (dirty from 0x818)
        assert!(lines[8].1.contains("c->x[6] = rx6;"));
        assert!(lines[10].1.contains("c->x[6] = rx6;"));
        assert!(lines[10].1.contains("c->x[4] = rx4;"));
    }

    #[test]
    fn regshadow_mode0_vs_mode2_differential_exec() {
        // Real compiled & executed Mode 0 vs Mode 2 whole-function differential test covering:
        // 1) Conditional tail calls (taken + untaken paths, preceding dirty regs & preceding non-tail calls)
        // 2) Partial vector lane writes (vset at 8/16/32/64-bit widths after callee clobbers all 128 bits)
        // 3) Synthetic fallthrough exits (final BL, diamond into fallthrough, final conditional tail call)
        // 4) Real diamond + loop back-edge + multiple exits + EH landing pad (rp != 0)
        let clang = std::env::var("CC").unwrap_or_else(|_| "clang".into());
        if std::process::Command::new(&clang).arg("--version").output().is_err() {
            return; // skip only if no clang binary exists in PATH
        }

        fn emit_fn(
            name: &str,
            entry: i64,
            orig: &[(i64, String)],
            falls_to: Option<&str>,
            pads: &[i64],
            shadow_mode: Option<(u8, bool)>,
        ) -> String {
            let mut lines = orig.to_vec();
            let info = if let Some((mode, use_allow)) = shadow_mode {
                let allow_set: HashSet<i64> = [entry].into_iter().collect();
                let allow = if use_allow { Some(&allow_set) } else { None };
                Some(
                    shadow_function(entry, &mut lines, mode, allow, false)
                        .expect("expected function to be shadowed"),
                )
            } else {
                None
            };
            let mut out = format!("static void {}(Ctx *c, uint64_t rp) {{\n  (void)rp;\n", name);
            if let Some(sh) = &info {
                out += &sh.decls;
                out += "\n";
            }
            if !pads.is_empty() {
                out += "  if (rp) switch (rp) {\n";
                for &lp in pads {
                    out += &format!("  case 0x{:x}ULL: goto L_{:x};\n", lp, lp);
                }
                out += "  default: abort(); }\n";
            }
            for (pc, stmt) in &lines {
                out += &format!("L_{:x}: {}\n", pc, stmt);
            }
            let ef = info.as_ref().map_or("", |s| s.exit_flush.as_str());
            if let Some(next_fn) = falls_to {
                out += &format!("  {}{}(c); return;\n}}\n", ef, next_fn);
            } else {
                out += &format!("  {}return;\n}}\n", ef);
            }
            out
        }

        // Case 1: Conditional tail calls (exact c_015f.c pattern + preceding call)
        let f_cond_tail: Vec<(i64, String)> = vec![
            (0x100, "c->x[30] = 0x104ULL; f_cal_a(c);".into()),
            (0x104, "c->x[20] = (uint64_t)(c->x[0] ^ 0x55AAULL);".into()),
            (0x108, "if (c->x[1] == 0) { f_tail_1(c); return; }".into()),
            (0x10c, "c->x[8] = (uint64_t)(c->x[5] + 7ULL);".into()),
            (0x110, "if (c->x[2] != 0) { f_tail_2(c); return; }".into()),
            (0x114, "c->x[9] = (uint64_t)(c->x[20] + c->x[8]);".into()),
            (0x118, "return;".into()),
        ];

        // Case 2: Partial vector lane writes at all 4 lane widths after callee overwrites all 128 bits
        let f_vec_ins: Vec<(i64, String)> = vec![
            (0x200, "c->x[30] = 0x204ULL; f_cal_vec(c);".into()),
            (0x204, "if (c->x[3] == 0) goto L_210;".into()),
            (0x208, "if (c->x[3] == 1) goto L_218;".into()),
            (0x20c, "if (c->x[3] == 2) goto L_220;".into()),
            (0x20e, "goto L_228;".into()),
            (0x210, "vset(&c->v[0], 0, 13, c->x[8]);".into()),
            (0x214, "return;".into()),
            (0x218, "vset(&c->v[0], 1, 5, c->x[8]);".into()),
            (0x21c, "return;".into()),
            (0x220, "vset(&c->v[0], 2, 2, c->x[8]);".into()),
            (0x224, "return;".into()),
            (0x228, "vset(&c->v[0], 3, 1, c->x[8]);".into()),
            (0x22c, "return;".into()),
        ];

        // Case 3A: Synthetic fallthrough immediately after non-tail BL
        let f_fall_bl: Vec<(i64, String)> = vec![
            (0x300, "c->x[0] = c->x[19];".into()),
            (0x304, "c->x[30] = 0x308ULL; f_cal_a(c);".into()),
        ];

        // Case 3B: Diamond into synthetic fallthrough (one side writes x0, other calls BL)
        let f_fall_diam: Vec<(i64, String)> = vec![
            (0x400, "if (c->x[1] == 0) goto L_40c;".into()),
            (0x404, "c->x[0] = 0xDEAD0001ULL;".into()),
            (0x408, "goto L_410;".into()),
            (0x40c, "c->x[30] = 0x410ULL; f_cal_a(c);".into()),
            (0x410, "c->x[2] = (uint64_t)(c->x[2] + 1ULL);".into()),
        ];

        // Case 3C: Final conditional tail call falling through to f_next
        let f_fall_ctail: Vec<(i64, String)> = vec![
            (0x500, "c->x[10] = (uint64_t)(c->x[4] ^ 0x1234ULL);".into()),
            (0x504, "if (c->x[1] == 0) { f_tail_1(c); return; }".into()),
        ];

        // Case 4: Real diamond + loop back-edge + multiple exits + EH landing pad (0x62c)
        let f_cfg_all: Vec<(i64, String)> = vec![
            (0x600, "if (c->x[1] == 0) goto L_60c;".into()),
            (0x604, "c->x[7] = 0x7777ULL;".into()),
            (0x608, "goto L_610;".into()),
            (0x60c, "c->x[30] = 0x610ULL; f_cal_a(c);".into()),
            (0x610, "c->x[3] = (uint64_t)(c->x[6] + c->x[7]);".into()),
            (0x614, "c->x[30] = 0x618ULL; f_cal_loop(c);".into()),
            (0x618, "c->x[6] = c->x[0];".into()),
            (0x61c, "if (c->x[6] != 0) goto L_610;".into()),
            (0x620, "if (c->x[2] != 0) return;".into()),
            (0x624, "c->x[4] = (uint64_t)(c->x[7] + c->x[3]);".into()),
            (0x628, "return;".into()),
            (0x62c, "c->x[11] = 0xE4E4ULL;".into()),
            (0x630, "goto L_610;".into()),
        ];

        // Case 5: Naturally Mode-2-eligible function (mode=2, allowlist=None: >= 20 lines, 1 non-tail call,
        // combining conditional tail call + diamond + loop back-edge + partial-lane vset)
        let f_mode2_nat: Vec<(i64, String)> = vec![
            (0x700, "c->x[20] = (uint64_t)(c->x[0] + 11ULL);".into()),
            (0x704, "c->x[21] = (uint64_t)(c->x[1] ^ 0x33ULL);".into()),
            (0x708, "if (c->x[2] == 0) { f_tail_1(c); return; }".into()),
            (0x70c, "c->x[8] = (uint64_t)(c->x[20] + c->x[21]);".into()),
            (0x710, "if (c->x[3] == 0) goto L_720;".into()),
            (0x714, "c->x[7] = (uint64_t)(c->x[8] * 3ULL);".into()),
            (0x718, "c->x[9] = (uint64_t)(c->x[7] + 5ULL);".into()),
            (0x71c, "goto L_72c;".into()),
            (0x720, "c->x[30] = 0x724ULL; f_cal_vec(c);".into()),
            (0x724, "vset(&c->v[0], 3, 1, c->x[8]);".into()),
            (0x728, "c->x[9] = (uint64_t)(c->x[0] ^ 0x77ULL);".into()),
            (0x72c, "c->x[10] = (uint64_t)(c->x[9] + c->x[20]);".into()),
            (0x730, "c->x[11] = (uint64_t)(c->x[10] + 1ULL);".into()),
            (0x734, "c->x[12] = (uint64_t)(c->x[11] ^ 0xAAULL);".into()),
            (0x738, "if (c->x[4] != 0) { f_tail_2(c); return; }".into()),
            (0x73c, "c->x[6] = (uint64_t)(c->x[6] ? c->x[6] - 1ULL : 0ULL);".into()),
            (0x740, "if (c->x[6] != 0) goto L_72c;".into()),
            (0x744, "c->x[13] = (uint64_t)(c->x[12] + c->x[7]);".into()),
            (0x748, "c->x[14] = (uint64_t)(c->x[13] ^ c->x[21]);".into()),
            (0x74c, "c->x[0] = (uint64_t)(c->x[14] + c->x[8]);".into()),
            (0x750, "return;".into()),
        ];

        let mut csrc = String::from(r#"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <math.h>
#include "runtime.h"
#include "rt_ext.h"

typedef struct { uint32_t id; uint64_t x0, x3, x6, x7, x8, x10, x20; uint64_t v0d0, v0d1; } Trace;
static Trace g_tr[64];
static int g_ntr;
static void log_call(uint32_t id, const Ctx *c) {
    if (g_ntr < 64) {
        g_tr[g_ntr++] = (Trace){ id, c->x[0], c->x[3], c->x[6], c->x[7], c->x[8], c->x[10], c->x[20], c->v[0].d[0], c->v[0].d[1] };
    }
}
static void f_cal_a(Ctx *c) {
    log_call(1, c);
    c->x[0] = c->x[0] * 3ULL + 0x1111ULL;
    c->x[5] ^= 0xCAFE0000ULL;
    c->x[7] ^= 0x9999ULL;
}
static void f_cal_vec(Ctx *c) {
    log_call(2, c);
    c->v[0].d[0] = 0x0123456789ABCDEFULL;
    c->v[0].d[1] = 0xFEDCBA9876543210ULL;
    c->x[8] = 0xAABBCCDDEEFF0011ULL;
}
static void f_cal_loop(Ctx *c) {
    log_call(3, c);
    c->x[0] = c->x[6] ? c->x[6] - 1ULL : 0ULL;
}
static void f_tail_1(Ctx *c) { log_call(4, c); c->x[15] = c->x[20] + c->x[10]; }
static void f_tail_2(Ctx *c) { log_call(5, c); c->x[15] = c->x[20] ^ c->x[8]; }
static void f_next(Ctx *c)   { log_call(6, c); c->x[16] = c->x[0] + c->x[10] + c->x[2]; }
"#);

        csrc += &emit_fn("m0_cond_tail", 0x100, &f_cond_tail, None, &[], None);
        csrc += &emit_fn("m2_cond_tail", 0x100, &f_cond_tail, None, &[], Some((3, true)));
        csrc += &emit_fn("m0_vec_ins", 0x200, &f_vec_ins, None, &[], None);
        csrc += &emit_fn("m2_vec_ins", 0x200, &f_vec_ins, None, &[], Some((3, true)));
        csrc += &emit_fn("m0_fall_bl", 0x300, &f_fall_bl, Some("f_next"), &[], None);
        csrc += &emit_fn("m2_fall_bl", 0x300, &f_fall_bl, Some("f_next"), &[], Some((3, true)));
        csrc += &emit_fn("m0_fall_diam", 0x400, &f_fall_diam, Some("f_next"), &[], None);
        csrc += &emit_fn("m2_fall_diam", 0x400, &f_fall_diam, Some("f_next"), &[], Some((3, true)));
        csrc += &emit_fn("m0_fall_ctail", 0x500, &f_fall_ctail, Some("f_next"), &[], None);
        csrc += &emit_fn("m2_fall_ctail", 0x500, &f_fall_ctail, Some("f_next"), &[], Some((3, true)));
        csrc += &emit_fn("m0_cfg_all", 0x600, &f_cfg_all, None, &[0x62c], None);
        csrc += &emit_fn("m2_cfg_all", 0x600, &f_cfg_all, None, &[0x62c], Some((3, true)));
        csrc += &emit_fn("m0_mode2_nat", 0x700, &f_mode2_nat, None, &[], None);
        csrc += &emit_fn("m2_mode2_nat", 0x700, &f_mode2_nat, None, &[], Some((2, false)));

        csrc += r#"
static void init_ctx(Ctx *c, uint64_t seed) {
    memset(c, 0, sizeof *c);
    for (int i = 0; i < 32; i++) {
        c->x[i] = seed * 0x9E3779B97F4A7C15ULL + (uint64_t)i * 0x10001ULL;
        c->v[i].d[0] = c->x[i] ^ 0x5555555555555555ULL;
        c->v[i].d[1] = ~c->x[i];
    }
    c->N = (uint32_t)(seed & 1); c->Z = (uint32_t)((seed >> 1) & 1);
    c->C = (uint32_t)((seed >> 2) & 1); c->V = (uint32_t)((seed >> 3) & 1);
}
static void check_eq(const char *tag, void (*f0)(Ctx*,uint64_t), void (*f2)(Ctx*,uint64_t), const Ctx *in, uint64_t rp) {
    Ctx a = *in, b = *in;
    Trace ta[64], tb[64];
    g_ntr = 0; f0(&a, rp); int na = g_ntr; memcpy(ta, g_tr, (size_t)na * sizeof(Trace));
    g_ntr = 0; f2(&b, rp); int nb = g_ntr; memcpy(tb, g_tr, (size_t)nb * sizeof(Trace));
    if (memcmp(&a, &b, sizeof(Ctx)) != 0 || na != nb || memcmp(ta, tb, (size_t)na * sizeof(Trace)) != 0) {
        fprintf(stderr, "MISMATCH in %s (rp=0x%llx, na=%d, nb=%d)\n", tag, (unsigned long long)rp, na, nb);
        for (int i = 0; i < 32; i++) {
            if (a.x[i] != b.x[i]) fprintf(stderr, "  x[%d]: m0=%016llx m2=%016llx\n", i, (unsigned long long)a.x[i], (unsigned long long)b.x[i]);
            if (a.v[i].d[0] != b.v[i].d[0] || a.v[i].d[1] != b.v[i].d[1])
                fprintf(stderr, "  v[%d]: m0=(%016llx,%016llx) m2=(%016llx,%016llx)\n", i,
                    (unsigned long long)a.v[i].d[0], (unsigned long long)a.v[i].d[1],
                    (unsigned long long)b.v[i].d[0], (unsigned long long)b.v[i].d[1]);
        }
        for (int i = 0; i < na && i < nb; i++) {
            if (memcmp(&ta[i], &tb[i], sizeof(Trace)) != 0)
                fprintf(stderr, "  trace[%d]: id=%u/%u x20=%llx/%llx x0=%llx/%llx\n", i,
                    ta[i].id, tb[i].id, (unsigned long long)ta[i].x20, (unsigned long long)tb[i].x20,
                    (unsigned long long)ta[i].x0, (unsigned long long)tb[i].x0);
        }
        exit(1);
    }
}
int main(void) {
    Ctx c;
    for (uint64_t x1 = 0; x1 <= 1; x1++)
        for (uint64_t x2 = 0; x2 <= 1; x2++) {
            init_ctx(&c, 10 + x1 * 2 + x2);
            c.x[1] = x1; c.x[2] = x2;
            check_eq("cond_tail", m0_cond_tail, m2_cond_tail, &c, 0);
        }
    for (uint64_t lane_w = 0; lane_w < 4; lane_w++) {
        init_ctx(&c, 100 + lane_w);
        c.x[3] = lane_w;
        check_eq("vec_ins", m0_vec_ins, m2_vec_ins, &c, 0);
    }
    init_ctx(&c, 200); check_eq("fall_bl", m0_fall_bl, m2_fall_bl, &c, 0);
    for (uint64_t x1 = 0; x1 <= 1; x1++) {
        init_ctx(&c, 300 + x1); c.x[1] = x1;
        check_eq("fall_diam", m0_fall_diam, m2_fall_diam, &c, 0);
        check_eq("fall_ctail", m0_fall_ctail, m2_fall_ctail, &c, 0);
    }
    for (uint64_t x1 = 0; x1 <= 1; x1++)
        for (uint64_t x2 = 0; x2 <= 1; x2++)
            for (uint64_t it = 0; it <= 3; it++) {
                init_ctx(&c, 400 + x1 * 10 + x2 * 5 + it);
                c.x[1] = x1; c.x[2] = x2; c.x[6] = it;
                check_eq("cfg_all", m0_cfg_all, m2_cfg_all, &c, 0);
                check_eq("cfg_all_eh", m0_cfg_all, m2_cfg_all, &c, 0x62c);
            }
    for (uint64_t x2 = 0; x2 <= 1; x2++)
        for (uint64_t x3 = 0; x3 <= 1; x3++)
            for (uint64_t x4 = 0; x4 <= 1; x4++) {
                init_ctx(&c, 500 + x2 * 4 + x3 * 2 + x4);
                c.x[2] = x2; c.x[3] = x3; c.x[4] = x4; c.x[6] = 3;
                check_eq("mode2_nat", m0_mode2_nat, m2_mode2_nat, &c, 0);
            }
    return 0;
}
"#;
        let tmp = std::env::temp_dir().join(format!("ag_regshadow_diff_{}", std::process::id()));
        let cpath = tmp.with_extension("c");
        let bpath = tmp.with_extension(if cfg!(windows) { "exe" } else { "bin" });
        std::fs::write(&cpath, &csrc).unwrap();
        let rt_dir = std::path::Path::new(env!("CARGO_MANIFEST_DIR")).join("../../runtime");
        let comp = std::process::Command::new(&clang)
            .args(["-O2", "-Wall", "-Wextra", "-Wno-unused-label", "-Werror", "-I"])
            .arg(&rt_dir)
            .arg(&cpath)
            .args(["-lm", "-o"])
            .arg(&bpath)
            .output()
            .expect("failed to invoke clang");
        assert!(
            comp.status.success(),
            "clang compile failed:\n{}",
            String::from_utf8_lossy(&comp.stderr)
        );
        let run = std::process::Command::new(&bpath).output().expect("failed to run diff binary");
        let _ = std::fs::remove_file(&cpath);
        let _ = std::fs::remove_file(&bpath);
        assert!(
            run.status.success(),
            "Mode 0 vs Mode 2 differential execution FAILED:\n{}",
            String::from_utf8_lossy(&run.stderr)
        );
    }
}
