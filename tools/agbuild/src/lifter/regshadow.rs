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
use std::collections::HashSet;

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
                if (after.starts_with('=') && !after.starts_with("==")) || after.starts_with("+=") || after.starts_with("-=") {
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

/// Output of `shadow_function`: prologue declarations and flush snippet for function-end/dispatch.
pub struct ShadowInfo {
    pub decls: String,
    pub flush_written: String,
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
                        || (n_nontail_calls <= 5 && lines.len() >= n_nontail_calls * 35))) =>
            {
                return None
            }
            3 if n_nontail_calls > 0 && (lines.len() < 12 || lines.len() < n_nontail_calls * 5) => return None,
            _ => {}
        }
    }

    // Stage 1: prepare copies with v_tbl / v_ldn / v_stn converted to explicit-operand forms
    let mut work: Vec<String> = Vec::with_capacity(lines.len());
    let (mut touched_x, mut written_x) = (0u32, 0u32);
    let (mut touched_v, mut written_v) = (0u32, 0u32);

    for (_, orig) in lines.iter() {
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
        work.push(s);
    }

    if touched_x == 0 && touched_v == 0 {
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

        if let Some((cs, ce, is_tail, is_indirect)) = find_call_span(&r) {
            if is_tail {
                if is_indirect {
                    // { fl_out(c, &fl); call_indirect(c, expr); return; } -> capture expr before flush!
                    let call_str = &r[cs..ce];
                    let expr = call_str
                        .strip_prefix("call_indirect(c, ")
                        .and_then(|t| t.strip_suffix(");"))
                        .unwrap();
                    let new_call = format!("uint64_t _ic = {}; {}call_indirect(c, _ic);", expr, flush_written);
                    r = format!("{}{}{}", &r[..cs], new_call, &r[ce..]);
                } else {
                    r = format!("{}{}{}{}", &r[..cs], flush_written, &r[cs..ce], &r[ce..]);
                }
            } else {
                // Non-tail call: flush written right before call, reload touched right after call.
                // Note: for BLR `{ uint64_t t = rxN; rx30 = ...; fl_out(c, &fl); call_indirect(c, t); fl_in(c, &fl); }`,
                // cs points right at `call_indirect(c, t);`, AFTER `t` and `rx30` were computed!
                r = format!("{}{}{}{}{}", &r[..cs], flush_written, &r[cs..ce], reload_touched, &r[ce..]);
            }
        } else if r == "return;" {
            r = format!("{{ {}return; }}", flush_written);
        } else if r == "{ fl_out(c, &fl); return; }" {
            r = format!("{{ {}fl_out(c, &fl); return; }}", flush_written);
        } else if r.contains("return;") {
            // Unexpected compound return not matched as tail call: safely flush right before return
            r = r.replace("return;", &format!("{{ {}return; }}", flush_written));
        } else if r.contains("guest_trap(") || r.contains("guest_unimpl(") {
            r = format!("{{ {}{} }}", flush_written, r);
        }

        lines[idx].1 = r;
    }

    Some(ShadowInfo { decls, flush_written })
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
        // BLR must capture t = rx8 and set rx30 before flushing c->x[30] = rx30
        assert!(lines[0].1.contains("uint64_t t = rx8; rx30 = 0x104ULL; fl_out(c, &fl); c->x[30] = rx30; call_indirect(c, t);"));
        assert!(lines[0].1.contains("rx8 = c->x[8];"));
        // Tail indirect call must capture _ic = rx9 before flushing, and must NOT reload after call
        assert!(lines[1].1.contains("uint64_t _ic = rx9; c->x[30] = rx30; call_indirect(c, _ic); return;"));
        assert!(!lines[1].1.contains("rx9 = c->x[9]"));
        // Direct tail call must flush before call and NOT reload or double-flush
        assert!(lines[2].1.contains("c->x[30] = rx30; f_7100001000(c); return;"));
        // Bare return must flush before return
        assert!(lines[3].1.contains("c->x[30] = rx30; fl_out(c, &fl); return;"));
    }
}
