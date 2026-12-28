//! CP4B/4C: Constant `.rodata` TBL folding.
//!
//! Runs at function granularity in `lifter/eh.rs` (keeping `Fn::lift` / `lift_words` byte-for-byte intact).
//! - `RoData` indexes immutable file-backed read-only PT_LOAD segments, excluding all RELA/JMPREL relocations,
//!   instruction patches, and runtime mod switches.
//! - `fold_const_tbl` tracks straight-line GPR addresses and vector byte constants per basic block and folds
//!   1- and 2-register `v_tbl` (with `tbx == 0`) into single/dual constant-mask `v_tbl1_c` / `v_tbl2_c` calls.

use super::Image;
use crate::util::{bits, sext, u32_at, u64_at};
use std::collections::HashSet;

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
}
