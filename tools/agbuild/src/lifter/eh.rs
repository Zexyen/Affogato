//! The whole-program lift of main with C++ landing-pad resume entries, ported from ssbu-recomp's
//! tools/lifter/recomp_eh.py (GPL-3.0). Writes <outdir>/c_<bucket>.c, funcs.h, table.c and imports.c, byte for byte
//! what it wrote with RECOMPS_REGCACHE off (tests::lift_fake_main pins them).
//!
//!   - a function with landing pads becomes u_<entry>(Ctx *c, uint64_t rp) (rp = 0 from the top, else the pad to resume
//!     at) plus f_<entry>(Ctx *c) { u_<entry>(c, 0); }
//!   - a function with a catch clause whose handler can return is entered through nro_catch_call(c, u_<entry>)
//!   - the start of every FDE is a function entry; table.c also holds resume_table_main

use super::{extent, fps, lift_lines, lift_pcs, CallEnv, Fn, Image, Plt, Unimpl};
use crate::game::HOST_OVERRIDES;
use crate::game_hooks::{edit_function, native_edit, GUARDS};
use crate::util::{hx, i32_at, sext, u32_at, u64_at};
use rayon::prelude::*;
use std::collections::{BTreeMap, BTreeSet, HashMap, HashSet};
use std::fs;
use std::path::Path;

pub struct EhInfo {
    pub pads: Vec<i64>,
    pub catchers: HashSet<i64>,
    pub starts: Vec<i64>,
    pub fde_starts: Vec<i64>,
}

struct Rd<'a> {
    im: &'a Image,
}

impl Rd<'_> {
    fn byte(&self, o: i64) -> u8 {
        self.im.img[self.im.file_off + o as usize]
    }
    fn u32(&self, o: i64) -> u32 {
        u32_at(&self.im.img, self.im.file_off + o as usize)
    }
    fn s32(&self, o: i64) -> i64 {
        i32_at(&self.im.img, self.im.file_off + o as usize) as i64
    }
    fn uleb(&self, mut o: i64) -> (i64, i64) {
        let (mut r, mut s) = (0i64, 0u32);
        loop {
            let b = self.byte(o) as i64;
            o += 1;
            if s < 64 {
                r |= (b & 0x7f) << s;
            }
            s += 7;
            if b & 0x80 == 0 {
                return (r, o);
            }
        }
    }
    fn sleb(&self, mut o: i64) -> (i64, i64) {
        let (mut r, mut s) = (0i64, 0u32);
        loop {
            let b = self.byte(o) as i64;
            o += 1;
            if s < 64 {
                r |= (b & 0x7f) << s;
            }
            s += 7;
            if b & 0x80 == 0 {
                if b & 0x40 != 0 && s < 64 {
                    r -= 1 << s;
                }
                return (r, o);
            }
        }
    }
    /// value of a DW_EH_PE field as an image offset (indirect pointers are not followed)
    fn enc(&self, o: i64, e: u8) -> Result<(i64, i64), String> {
        let f = e & 0x0f;
        let (mut v, n) = match f {
            0 | 4 => (u64_at(&self.im.img, self.im.file_off + o as usize) as i64, 8),
            0xc => (u64_at(&self.im.img, self.im.file_off + o as usize) as i64, 8),
            3 => (self.u32(o) as i64, 4),
            0xb => (self.s32(o), 4),
            1 => {
                let (v, o2) = self.uleb(o);
                (v, o2 - o)
            }
            _ => return Err(format!("unknown pointer encoding {:#x}", e)),
        };
        if v != 0 && e & 0x70 == 0x10 {
            v += o;
        }
        Ok((v, o + n))
    }
}

/// The exception tables of main (parse_main_eh): landing pads, functions entered through nro_catch_call, FDE starts.
pub fn parse_main_eh(im: &Image, log: &mut dyn FnMut(String)) -> Result<EhInfo, String> {
    let rd = Rd { im };
    let mut plt = Plt::new();
    let bl_target = |a: i64| -> Option<i64> {
        let w = im.word(a);
        if w & 0xfc000000 != 0x94000000 {
            return None;
        }
        Some(a + sext((w & 0x3ffffff) as i64, 26) * 4)
    };
    let mut term: HashMap<i64, bool> = HashMap::new();
    let mut is_terminate_helper = |plt: &mut Plt, t: i64| -> bool {
        if let Some(&v) = term.get(&t) {
            return v;
        }
        let mut calls: Vec<Option<String>> = Vec::new();
        for i in 0..6 {
            if let Some(x) = bl_target(t + i * 4) {
                calls.push(plt.symbol(im, x));
            }
        }
        let v = calls.len() >= 2 && calls[0].as_deref() == Some("__cxa_begin_catch") && calls[1].as_deref() == Some("_ZSt9terminatev");
        term.insert(t, v);
        v
    };
    let mod0 = rd.u32(4) as i64;
    let hdr = mod0 + rd.s32(mod0 + 0x10);
    let count = rd.u32(hdr + 8) as i64;
    let mut cies: HashMap<i64, (u8, u8)> = HashMap::new();
    let (mut pads, mut catchers, mut starts, mut fde_starts) = (HashSet::new(), HashSet::new(), HashSet::new(), HashSet::new());
    let mut n_term = 0;
    for i in 0..count {
        let fde = hdr + rd.s32(hdr + 16 + i * 8);
        let cie = fde + 4 - rd.u32(fde + 4) as i64;
        if !cies.contains_key(&cie) {
            let mut p = cie + 9;
            let mut aug = Vec::new();
            while rd.byte(p) != 0 {
                aug.push(rd.byte(p));
                p += 1;
            }
            p += 1;
            p = rd.uleb(p).1;
            p = rd.sleb(p).1;
            p += 1;
            let (mut le, mut fe) = (0xffu8, 0u8);
            if aug.first() == Some(&b'z') {
                p = rd.uleb(p).1;
                for &ch in &aug[1..] {
                    if ch == 76 {
                        le = rd.byte(p);
                        p += 1;
                    } else if ch == 82 {
                        fe = rd.byte(p);
                        p += 1;
                    } else if ch == 80 {
                        let e = rd.byte(p);
                        p += 1;
                        p = rd.enc(p, e & 0x7f)?.1;
                    }
                }
            }
            cies.insert(cie, (le, fe));
        }
        let (le, fe) = cies[&cie];
        let mut p = fde + 8;
        let start;
        (start, p) = rd.enc(p, fe)?;
        p = rd.enc(p, fe & 0x0f)?.1;
        if start.rem_euclid(4) == 0 && 0 <= start && start < im.orig_text_size {
            fde_starts.insert(im.base + start);
        }
        p = rd.uleb(p).1;
        let lsda = if le != 0xff { rd.enc(p, le)?.0 } else { 0 };
        if lsda == 0 || start.rem_euclid(4) != 0 || !(0 <= start && start < im.orig_text_size) {
            continue;
        }
        starts.insert(im.base + start);
        let mut p = lsda;
        if rd.byte(p) != 0xff {
            return Err(format!("LSDA at {:#x}: unexpected landing-pad base encoding", lsda));
        }
        p += 1;
        let tte = rd.byte(p);
        p += 1;
        if tte != 0xff {
            p = rd.uleb(p).1;
        }
        let cse = rd.byte(p);
        p += 1;
        let csl;
        (csl, p) = rd.uleb(p);
        let cs_end = p + csl;
        while p < cs_end {
            p = rd.enc(p, cse & 0x0f)?.1;
            p = rd.enc(p, cse & 0x0f)?.1;
            let lp;
            (lp, p) = rd.enc(p, cse & 0x0f)?;
            let act;
            (act, p) = rd.uleb(p);
            if lp == 0 {
                continue;
            }
            let pad = im.base + start + lp;
            pads.insert(pad);
            if act != 0 {
                let mut a = cs_end + act - 1;
                let mut clause = false;
                loop {
                    let (filt, a2) = rd.sleb(a);
                    let (nxt, _) = rd.sleb(a2);
                    if filt != 0 {
                        clause = true;
                    }
                    if nxt == 0 {
                        break;
                    }
                    a = a2 + nxt;
                }
                if clause {
                    // the pad's first instruction (after an optional register move) calls __clang_call_terminate
                    let mut terminate = false;
                    for k in 0..2 {
                        if let Some(t) = bl_target(pad + k * 4) {
                            terminate = is_terminate_helper(&mut plt, t);
                            break;
                        }
                    }
                    if terminate {
                        n_term += 1;
                    } else {
                        catchers.insert(im.base + start);
                    }
                }
            }
        }
    }
    log(format!(
        "exception tables of main: {} functions with an LSDA, {} landing pads, {} functions entered through nro_catch_call \
         ({} call-site records lead straight to __clang_call_terminate and need none)",
        starts.len(),
        pads.len(),
        catchers.len(),
        n_term
    ));
    log(format!("FDE function starts: {}", fde_starts.len()));
    let sorted = |s: HashSet<i64>| {
        let mut v: Vec<i64> = s.into_iter().collect();
        v.sort_unstable();
        v
    };
    Ok(EhInfo {
        pads: sorted(pads),
        catchers,
        starts: sorted(starts),
        fde_starts: sorted(fde_starts),
    })
}

/// Env of the full lift: every call is a lifted function (or a host override); targets are remembered.
struct FullEnv {
    base: i64,
    text_end: i64,
    wanted: Vec<i64>,
    wanted_set: HashSet<i64>,
    overrides: HashMap<i64, &'static str>,
    overrides_used: BTreeSet<&'static str>,
}

impl FullEnv {
    fn new(im: &Image, game: bool) -> FullEnv {
        FullEnv {
            base: im.base,
            text_end: im.text_end(),
            wanted: Vec::new(),
            wanted_set: HashSet::new(),
            overrides: if game { HOST_OVERRIDES.iter().cloned().collect() } else { HashMap::new() },
            overrides_used: BTreeSet::new(),
        }
    }
    fn want(&mut self, a: i64) {
        if self.wanted_set.insert(a) {
            self.wanted.push(a);
        }
    }
}

impl CallEnv for FullEnv {
    fn call(&mut self, target: i64) -> String {
        if let Some(&n) = self.overrides.get(&target) {
            self.overrides_used.insert(n);
            return format!("h_{}(c);", n);
        }
        if target < self.base || target >= self.text_end || (target & 3) != 0 {
            return format!("guest_trap(\"branch target outside code\", 0x{:x}ULL);", target as u64);
        }
        self.want(target);
        format!("f_{}(c);", hx(target))
    }
}

/// Reachable instruction addresses of a code-cave function (`entry >= im.orig_text_end()`), staying inside the cave
/// `[im.orig_text_end(), im.text_end())`. Following control flow avoids lifting inline literal pools or trailing zero
/// padding in the cave as code.
fn cave_reachable(im: &Image, entry: i64) -> Vec<i64> {
    let cave_lo = im.orig_text_end();
    let cave_hi = im.text_end();
    let in_cave = |a: i64| cave_lo <= a && a < cave_hi && (a & 3) == 0;
    let mut seen = BTreeSet::new();
    let mut work = Vec::new();
    if in_cave(entry) {
        seen.insert(entry);
        work.push(entry);
    }
    while let Some(pc) = work.pop() {
        let w = im.word(pc);
        let mut push = |a: i64| {
            if in_cave(a) && seen.insert(a) {
                work.push(a);
            }
        };
        let op0 = (w >> 25) & 0xf;
        let mut fallthrough = true;
        if op0 == 10 || op0 == 11 {
            if (w >> 26) & 0x1f == 5 {
                // B (bit 31 == 0) or BL (bit 31 == 1)
                if (w >> 31) & 1 == 0 {
                    let target = pc + sext((w & 0x3ffffff) as i64, 26) * 4;
                    push(target);
                    fallthrough = false;
                }
            } else if (w >> 24) == 0x54 {
                // B.cond
                let target = pc + sext(((w >> 5) & 0x7ffff) as i64, 19) * 4;
                push(target);
            } else if (w >> 25) & 0x3f == 0x1a {
                // CBZ / CBNZ
                let target = pc + sext(((w >> 5) & 0x7ffff) as i64, 19) * 4;
                push(target);
            } else if (w >> 25) & 0x3f == 0x1b {
                // TBZ / TBNZ
                let target = pc + sext(((w >> 5) & 0x3fff) as i64, 14) * 4;
                push(target);
            } else if (w >> 25) == 0x6b {
                // BR (opc == 0), BLR (opc == 1), RET (opc == 2)
                let opc = (w >> 21) & 0xf;
                if opc == 0 || opc == 2 {
                    fallthrough = false;
                }
            } else if w & 0xffe0001f == 0xd4200000 {
                // BRK
                fallthrough = false;
            }
        }
        if fallthrough {
            push(pc + 4);
        }
    }
    seen.into_iter().collect()
}

const TAILS: [&str; 7] = ["return;", "goto", "{ jt", "{ f_", "{ imp_", "{ h_", "{ fl_out"];

struct Ctx<'a> {
    im: &'a Image,
    starts: &'a [i64],
    eh: &'a EhInfo,
    ro: Option<&'a super::regshadow::RoData>,
    regshadow_mode: u8,
    regshadow_allow: Option<&'a HashSet<i64>>,
    const_tbl: bool,
}

/// The edits of one function's statements: the game's own (agbuild/mod.rs edit_function), then the frame counters. Returns
/// how many of its GUARDS the game's part applied
fn port_edits(im: &Image, entry: i64, end: i64, lines: &mut [(i64, String)]) -> usize {
    let guards = if im.game { edit_function(im, entry, lines) } else { 0 };
    let listed = &im.fps_counters;
    if lines.iter().any(|(pc, _)| listed.contains(pc)) {
        for s in fps::sites(im, entry, end).into_iter().filter(|s| listed.contains(&s.store)) {
            let i = ((s.op - entry) / 4) as usize;
            lines[i].1 = fps::patch_op(&s, &lines[i].1).unwrap_or_else(|e| panic!("{}", e));
        }
    }
    guards
}

/// [witchtime] the words code mods switch (Image::switches) as `if (game_mod_on[k]) { the mod's } else { the game's }`,
/// the last switch of a word first (a later file wins, as when it is patched in). Not where the port patches the word
/// itself (Image::patches), which wins as it does over a mod patched in. -> whether the function's last statement is one
fn switch_lines(im: &Image, env: &mut dyn CallEnv, f: &mut Fn, lines: &mut [(i64, String)]) -> bool {
    let mut last = false;
    let n = lines.len();
    for (i, (pc, stmt)) in lines.iter_mut().enumerate() {
        let Some(ws) = im.switches.words.get(&(*pc - im.base)).filter(|_| !im.patches.contains_key(pc)) else { continue };
        let mut s = String::from("{ extern volatile unsigned char game_mod_on[]; ");
        for &(k, w) in ws.iter().rev() {
            let alt = f.lift(env, w, *pc).unwrap_or_else(|Unimpl(e)| format!("guest_unimpl(0x{}ULL, 0x{:08x}U, \"{}\");", hx(*pc), w, e));
            s += &format!("if (game_mod_on[{}]) {{ {} }} else ", k, alt);
        }
        *stmt = format!("{}{{ {} }} }}", s, stmt);
        last |= i + 1 == n;
    }
    last
}

/// One function: (text, instruction count, words not translated, [(pad, entry)], (br sites, decoded sites, cases from the
/// tables, guards applied))
fn lift_function(cx: &Ctx, plt: &mut Plt, env: &mut FullEnv, entry: i64) -> (String, usize, usize, Vec<(i64, i64)>, (usize, usize, bool, usize)) {
    let im = cx.im;
    let is_cave = entry >= im.orig_text_end();
    if !is_cave {
        if let Some((sym, shndx, value)) = plt.entry(im, entry) {
            // a PLT stub: a jump to the function it binds, or to the host import
            if shndx != 0 {
                env.want(im.base + value as i64);
                return (format!("void f_{}(Ctx *c) {{ f_{}(c); }}", hx(entry), hx(im.base + value as i64)), 0, 0, vec![], (0, 0, false, 0));
            }
            return (format!("void f_{}(Ctx *c) {{ host_import(c, {}); }}", hx(entry), sym), 0, 0, vec![], (0, 0, false, 0));
        }
    }
    let (end, mut f, lines, bad) = if is_cave {
        let pcs = cave_reachable(im, entry);
        let mut f = Fn::new(im.orig_text_end(), im.text_end());
        f.fl = super::local_flags();
        let (lines, bad) = lift_pcs(im, env, &mut f, &pcs, |_, _| None);
        (im.text_end(), f, lines, bad)
    } else {
        let end = extent(cx.starts, entry, im.orig_text_end());
        let mut f = Fn::new(entry, end);
        f.fl = super::local_flags();
        let (lines, bad) = lift_lines(im, env, &mut f, |_, _| None);
        (end, f, lines, bad)
    };
    let pads: &[i64] = if is_cave {
        &[]
    } else {
        let lo = cx.eh.pads.partition_point(|&p| p < entry);
        let hi = cx.eh.pads.partition_point(|&p| p < end);
        &cx.eh.pads[lo..hi]
    };
    let catcher = !is_cave && cx.eh.catchers.contains(&entry);
    let two = !pads.is_empty() || catcher;
    let e = hx(entry);
    let falls = !is_cave
        && end < im.orig_text_end()
        && lines.last().is_some_and(|(_, last)| !TAILS.iter().any(|t| last.starts_with(t)));
    let census = if !is_cave && fps::census_on() { fps::sites(im, entry, end) } else { Vec::new() };
    let mut lines = lines;
    let lifted = if f.has_br || cx.const_tbl { lines.clone() } else { Vec::new() };
    let guards = if is_cave { 0 } else { port_edits(im, entry, end, &mut lines) };
    // a switched last word may fall through where the game's did not: the call to what follows, after it (dead otherwise)
    let switched_last = !is_cave && !im.switches.words.is_empty() && switch_lines(im, env, &mut f, &mut lines);
    let falls = falls || (switched_last && end < im.orig_text_end());
    let edited: HashSet<i64> = if !lifted.is_empty() {
        lines.iter().zip(&lifted).filter(|(a, b)| a.1 != b.1).map(|(a, _)| a.0).collect()
    } else {
        HashSet::new()
    };
    let tables = if f.has_br && !is_cave {
        super::jumptable::decode(im, entry, &lines, &edited, pads)
    } else {
        super::jumptable::Tables {
            sites: 0,
            decoded: 0,
            targets: None,
            tailcalls: HashSet::new(),
        }
    };
    if cx.const_tbl {
        if let Some(ro) = cx.ro {
            super::regshadow::fold_const_tbl(
                im,
                ro,
                entry,
                &mut lines,
                pads,
                tables.targets.as_ref(),
                f.has_br && tables.targets.is_none(),
                &edited,
            );
        }
    }
    let use_fl = super::strip_unused_fl(f.fl, &mut lines);
    let spill = if use_fl { "fl_out(c, &fl); " } else { "" };
    for &i in &tables.tailcalls {
        if let Some(expr) = lines[i].1.strip_prefix("{ jt = ").and_then(|s| s.strip_suffix("; goto L_dispatch; }")) {
            lines[i].1 = format!("{{ {}call_indirect(c, {}); return; }}", spill, expr);
        }
    }
    let has_dispatch = f.has_br && lines.iter().any(|(_, s)| s.contains("goto L_dispatch;"));
    let shadow = if cx.regshadow_mode != 0 && census.is_empty() {
        // Apply whole_line scalar-write lowering before shadowing so vlow_* becomes vlow_*_l (no vput asm barrier)
        for (_, stmt) in lines.iter_mut() {
            if let std::borrow::Cow::Owned(w) = whole_line(stmt) {
                *stmt = w;
            }
        }
        super::regshadow::shadow_function(entry, &mut lines, cx.regshadow_mode, cx.regshadow_allow, false)
    } else {
        None
    };
    let shadow_flush = shadow.as_ref().map_or("", |s| s.flush_written.as_str());
    let shadow_exit_flush = shadow.as_ref().map_or("", |s| s.exit_flush.as_str());
    let mut out = String::with_capacity(lines.len() * 64);
    out += &format!(
        "void {}_{}(Ctx *c{}) {{\n  c->fn = 0x{}ULL;",
        if two { "u" } else { "f" },
        e,
        if two { ", uint64_t rp" } else { "" },
        e
    );
    if use_fl {
        out += "\n  RcFlags fl = {c->N, c->Z, c->C, c->V};";
    }
    if let Some(sh) = &shadow {
        out += &sh.decls;
    }
    if has_dispatch {
        out += "\n  uint64_t jt = 0;";
    }
    if !pads.is_empty() {
        out += "\n  if (rp) switch (rp) {";
        for lp in pads {
            out += &format!("\n  case 0x{}ULL: goto L_{};", hx(*lp), hx(*lp));
        }
        out += "\n  default: guest_trap(\"resume at an address that is not a landing pad of this function\", rp); }";
    }
    if is_cave && lines.first().is_some_and(|(pc, _)| *pc != entry) {
        out += &format!("\n  goto L_{};", e);
    }
    for (pc, stmt) in &lines {
        match census.iter().find(|s| s.store == *pc) {
            Some(s) => {
                let (v, code) = match s.kind {
                    fps::Kind::Int { size, .. } | fps::Kind::IntReg { size } => (format!("c->x[{}]", s.src), size),
                    _ => (format!("(uint64_t)c->v[{}].w[0]", s.src), 0),
                };
                out += &format!("\nL_{}: fps_census(c, 0x{}ULL, c->x[{}] + (uint64_t){}LL, {}, {}); {}", hx(*pc), hx(*pc), s.base, s.off, v, code, stmt)
            }
            None => out += &format!("\nL_{}: {}", hx(*pc), stmt),
        }
    }
    if falls {
        out += &format!("\n  {}{}f_{}(c); return;", shadow_exit_flush, spill, hx(end));
    } else {
        out += &format!("\n  {}{}return;", shadow_exit_flush, spill);
    }
    if has_dispatch {
        out += "\nL_dispatch: switch (jt) {";
        let cases: Vec<i64> = match &tables.targets {
            Some(t) => t.iter().cloned().collect(),
            None => lines.iter().map(|l| l.0).collect(),
        };
        for pc in cases {
            out += &format!("\n  case 0x{}ULL: goto L_{};", hx(pc), hx(pc));
        }
        out += &format!("\n  default: {}{}call_indirect(c, jt); return; }}", shadow_flush, spill);
    }
    out += "\n}";
    if two {
        let body = if catcher {
            format!("nro_catch_call(c, u_{});", e)
        } else {
            format!("u_{}(c, 0);", e)
        };
        out += &format!("\nvoid f_{}(Ctx *c) {{ {} }}", e, body);
    }
    if falls {
        env.want(end);
    }
    let n = lines.len();
    let jt = (tables.sites, tables.decoded, tables.targets.is_some(), guards);
    (out, n, bad.len(), pads.iter().map(|&lp| (lp, entry)).collect(), jt)
}

/// every function of main: the exception tables, the sorted entries the extents are cut by, and the functions to lift
fn discover(im: &Image, log: &mut dyn FnMut(String)) -> Result<(EhInfo, Vec<i64>, Vec<i64>, usize, usize), String> {
    let t0 = std::time::Instant::now();
    let el = || t0.elapsed().as_secs_f64();
    let info = parse_main_eh(im, log)?;
    let mut set: HashSet<i64> = im.compute_starts().into_iter().collect();
    set.extend(info.starts.iter().cloned());
    set.extend(info.fde_starts.iter().cloned());
    let mut starts: Vec<i64> = set.into_iter().collect();
    starts.sort_unstable();
    log(format!("function entries: {}  ({:.0}s)", starts.len(), el()));
    let mut known: HashSet<i64> = starts.iter().cloned().collect();
    let mut pending: Vec<i64> = starts.clone();
    let mut all_funcs: Vec<i64> = Vec::new();
    let (mut total, mut bad) = (0usize, 0usize);
    let in_text = |a: i64| im.base <= a && a < im.text_end() && (a & 3) == 0;
    while !pending.is_empty() {
        pending.sort_unstable();
        let cx = Ctx { im, starts: &starts, eh: &info, ro: None, regshadow_mode: 0, regshadow_allow: None, const_tbl: false };
        let results: Vec<(usize, usize, Vec<i64>)> = pending
            .par_chunks(400)
            .map(|part| {
                let (mut plt, mut env) = (Plt::new(), FullEnv::new(im, im.game));
                let (mut n, mut b) = (0, 0);
                for &a in part {
                    let (_, k, kb, _, _) = lift_function(&cx, &mut plt, &mut env, a);
                    n += k;
                    b += kb;
                }
                (n, b, env.wanted)
            })
            .collect();
        let mut new: HashSet<i64> = HashSet::new();
        for (n, b, wanted) in results {
            total += n;
            bad += b;
            new.extend(wanted.into_iter().filter(|w| !known.contains(w) && in_text(*w)));
        }
        all_funcs.extend(pending.iter().cloned());
        log(format!(
            "discovery: {} functions, {} extra branch targets  ({:.0}s)",
            pending.len(),
            new.len(),
            el()
        ));
        known.extend(new.iter().cloned());
        pending = new.into_iter().collect();
    }
    all_funcs.sort_unstable();
    if !im.fps_counters.is_empty() {
        // every address of fps_counters.txt must be a site the patch finds (a typo, or a site whose form changed, fails here)
        let listed = &im.fps_counters;
        let found: HashSet<i64> = all_funcs
            .par_iter()
            .filter(|&&a| a < im.orig_text_end())
            .flat_map_iter(|&a| fps::sites(im, a, extent(&starts, a, im.orig_text_end())).into_iter().map(|s| s.store).filter(|s| listed.contains(s)))
            .collect();
        // a code mod (a cheat) that turns the store into a nop has taken the counter out: nothing to scale (Moon River #146)
        let (mut nops, mut missing): (Vec<i64>, Vec<i64>) =
            listed.iter().filter(|a| !found.contains(a)).partition(|&&a| in_text(a) && im.word(a) == 0xd503201f);
        nops.sort_unstable();
        missing.sort_unstable();
        let list = |v: &[i64]| v.iter().map(|&a| hx(a)).collect::<Vec<_>>().join(" ");
        if !missing.is_empty() {
            return Err(format!("fps_counters.txt: not a counter site of main: {}", list(&missing)));
        }
        if !nops.is_empty() {
            log(format!("fps counters: a mod made these stores a nop, left as they are: {}", list(&nops)));
        }
        log(format!("fps counters: {} sites move by the game time due above 60 fps (lifter/fps_counters.txt of the game)", found.len()));
    }
    Ok((info, starts, all_funcs, total, bad))
}

/// Scalar results and inserts into the upper half, written as one store of the whole register (runtime.h vput). It works on
/// the finished files: a game's edit_function and post_lift look for the text the lifter writes, which stays as it is.
pub fn whole_writes(dir: &Path) -> Result<(), String> {
    let files: Vec<_> = fs::read_dir(dir)
        .map_err(|e| format!("{}: {}", dir.display(), e))?
        .filter_map(|e| e.ok().map(|e| e.path()))
        .filter(|p| p.file_name().and_then(|n| n.to_str()).is_some_and(|n| n.starts_with("c_") && n.ends_with(".c")))
        .collect();
    files.par_iter().try_for_each(|p| {
        let s = fs::read_to_string(p).map_err(|e| format!("{}: {}", p.display(), e))?;
        let t: String = s.split_inclusive('\n').map(whole_line).collect();
        crate::util::write_if_changed(p, t.as_bytes()).map(|_| ()).map_err(|e| format!("{}: {}", p.display(), e))
    })
}

pub fn whole_line(line: &str) -> std::borrow::Cow<'_, str> {
    const ZERO: &str = "vzero(&c->v[";
    if let Some(at) = line.find(ZERO) {
        let Some((n, rest)) = line[at + ZERO.len()..].split_once("]); ") else { return line.into() };
        // the lane set to the statement's own `t`, and nothing after it: "c->v[N].f[0] = t; }"
        let lane = rest.strip_prefix(&format!("c->v[{}].", n)).and_then(|r| r.split_once("[0] = t; }"));
        if let Some((ty @ ("f" | "df" | "h" | "w" | "d"), tail)) = lane {
            return format!("{}vlow_{}(&c->v[{}], t); }}{}", &line[..at], ty, n, tail).into();
        }
        // a lane moved to a scalar of the same size: vget has cleared what is above it
        let lane = rest.strip_prefix(&format!("vset(&c->v[{}], ", n)).and_then(|r| r.split_once(", 0, t); }"));
        let from = line[..at].rsplit_once("{ uint64_t t = vget(&c->v[").and_then(|(_, a)| a.strip_suffix("); "));
        if let (Some((size, tail)), Some(from)) = (lane, from) {
            let f: Vec<&str> = from.split(", ").collect(); // "N]", the size, the lane: the vget alone, nothing done to it
            let number = |x: &str| !x.is_empty() && x.bytes().all(|b| b.is_ascii_digit());
            if f.len() == 3 && f[0].strip_suffix(']').is_some_and(number) && f[1] == size && number(f[1]) && number(f[2]) {
                return format!("{}vlow_d(&c->v[{}], t); }}{}", &line[..at], n, tail).into();
            }
        }
    } else if let Some((head, rest)) = line.split_once("c->v[") {
        // the statement alone on its line: "L_7100000000: c->v[N].d[1] = x;"
        if let (true, Some((n, x))) = (head.trim_end().ends_with(':') || head.trim().is_empty(), rest.split_once("].d[1] = ")) {
            if let Some((x, tail)) = x.split_once(';').filter(|_| n.bytes().all(|b| b.is_ascii_digit())) {
                return format!("{}vset(&c->v[{}], 3, 1, {});{}", head, n, x, tail).into();
            }
        }
    }
    line.into()
}

/// lift every function of main into outdir.
pub fn lift_main(im: &Image, outdir: &Path, log: &mut dyn FnMut(String)) -> Result<(), String> {
    let t0 = std::time::Instant::now();
    let el = || t0.elapsed().as_secs_f64();
    let (info, starts, all_funcs, total, bad) = discover(im, log)?;
    fs::create_dir_all(outdir).map_err(|e| format!("{}: {}", outdir.display(), e))?;
    let ro = super::regshadow::RoData::from_image(im);
    let regshadow_mode = super::regshadow::regshadow_mode();
    let regshadow_allow = super::regshadow::regshadow_allowlist();
    let const_tbl = super::regshadow::const_tbl_on();
    let cx = Ctx {
        im,
        starts: &starts,
        eh: &info,
        ro: Some(&ro),
        regshadow_mode,
        regshadow_allow: regshadow_allow.as_ref(),
        const_tbl,
    };
    const BUCKET: i64 = 0xC000; // one output file per 48 KB of guest code: file contents stay stable across runs
    let mut buckets: BTreeMap<i64, Vec<i64>> = BTreeMap::new();
    for &a in &all_funcs {
        buckets.entry((a - im.base) / BUCKET).or_default().push(a);
    }
    let jobs: Vec<(String, Vec<i64>)> = buckets.into_iter().map(|(b, e)| (format!("c_{:04x}.c", b), e)).collect();
    let written: Vec<Result<(String, bool, Vec<(i64, i64)>, [usize; 5]), String>> = jobs
        .par_iter()
        .map(|(name, entries)| {
            let (mut plt, mut env) = (Plt::new(), FullEnv::new(im, im.game));
            let mut texts = Vec::with_capacity(entries.len());
            let mut resume = Vec::new();
            let mut jt = [0usize; 5];
            for &a in entries {
                let (t, _, _, r, (sites, decoded, ok, guards)) = lift_function(&cx, &mut plt, &mut env, a);
                texts.push(t);
                resume.extend(r);
                jt = [jt[0] + sites, jt[1] + decoded, jt[2] + (sites > 0) as usize, jt[3] + ok as usize, jt[4] + guards];
            }
            let mut decls = String::new();
            if entries.iter().any(|a| *a < im.orig_text_end() && cx.eh.catchers.contains(a)) {
                decls += "void nro_catch_call(Ctx *c, void (*body)(Ctx *, uint64_t));\n";
            }
            let mut wanted = env.wanted;
            wanted.sort_unstable();
            for a in wanted {
                decls += &format!("void f_{}(Ctx *c);\n", hx(a));
            }
            for n in env.overrides_used {
                decls += &format!("void h_{}(Ctx *c);\n", n);
            }
            if !im.fps_counters.is_empty() {
                decls += "uint32_t fps_ci(Ctx *c, uint64_t key, uint64_t field, uint32_t wb, int k, int sign);\n";
                decls += "int fps_cf(Ctx *c, uint64_t key, uint64_t field, float w, int sign);\n";
                decls += "float fps_fs(Ctx *c, uint64_t key, uint64_t field);\n";
            }
            if fps::census_on() {
                decls += "void fps_census(Ctx *c, uint64_t site, uint64_t field, uint64_t v, int code);\n";
            }
            let content = format!(
                "/* generated by recomp_eh.py -- do not edit */\n#include \"runtime.h\"\n#include \"rt_ext.h\"\n{}\n{}\n",
                decls,
                texts.join("\n\n")
            );
            let changed = crate::util::write_if_changed(&outdir.join(name), content.as_bytes()).map_err(|e| format!("{}: {}", name, e))?;
            Ok((name.clone(), changed, resume, jt))
        })
        .collect();
    let (mut files, mut changed, mut resume, mut jt) = (Vec::new(), 0, Vec::new(), [0usize; 5]);
    for r in written {
        let (name, ch, res, j) = r?;
        files.push(name);
        changed += ch as usize;
        resume.extend(res);
        for k in 0..5 {
            jt[k] += j[k];
        }
    }
    // a pad lifted twice (it is also a branch target lifted on its own): the outer function
    resume.sort_unstable();
    let mut first: BTreeMap<i64, i64> = BTreeMap::new();
    for (lp, e) in resume {
        first.entry(lp).or_insert(e);
    }
    let all_set: HashSet<i64> = all_funcs.iter().cloned().collect();
    let catchers: HashSet<i64> = info.catchers.iter().filter(|c| all_set.contains(c)).cloned().collect();
    let mut f = String::from("/* generated by recomp_eh.py -- do not edit */\n");
    f += "void nro_catch_call(Ctx *c, void (*body)(Ctx *, uint64_t));\n";
    for a in &all_funcs {
        f += &format!("void f_{}(Ctx *c);\n", hx(*a));
    }
    if im.game {
        let mut ov: Vec<&str> = HOST_OVERRIDES.iter().map(|o| o.1).collect();
        ov.sort_unstable();
        ov.dedup();
        for n in ov {
            f += &format!("void h_{}(Ctx *c);\n", n);
        }
    }
    let mut us: Vec<i64> = first
        .values()
        .cloned()
        .chain(catchers.iter().cloned())
        .collect::<HashSet<_>>()
        .into_iter()
        .collect();
    us.sort_unstable();
    for a in us {
        f += &format!("void u_{}(Ctx *c, uint64_t rp);\n", hx(a));
    }
    if !im.fps_counters.is_empty() {
        // runtime/fps_counters.h; without counters (a stand-in) funcs.h has none of them
        f += "uint32_t fps_ci(Ctx *c, uint64_t key, uint64_t field, uint32_t wb, int k, int sign);\n";
        f += "int fps_cf(Ctx *c, uint64_t key, uint64_t field, float w, int sign);\n";
        f += "float fps_fs(Ctx *c, uint64_t key, uint64_t field);\n";
    }
    if fps::census_on() {
        // the census build: every counter site reports its store (runtime/fps_counters.h), and the list of the sites
        f += "void fps_census(Ctx *c, uint64_t site, uint64_t field, uint64_t v, int code);\n";
        let mut t = String::from("# store function load op kind field (lifter/fps.rs; AGBUILD_FPS_CENSUS=1)\n");
        for &a in &all_funcs {
            if a >= im.orig_text_end() {
                continue;
            }
            for s in fps::sites(im, a, extent(&starts, a, im.orig_text_end())) {
                let k = match s.kind {
                    fps::Kind::Int { size, delta } => format!("int{}{:+}", size * 8, delta),
                    fps::Kind::IntReg { size } => format!("int{}+reg", size * 8),
                    fps::Kind::F1 { delta } => format!("f32{:+}", delta),
                    fps::Kind::FReg => "f32+reg".to_string(),
                };
                t += &format!("{} {} {} {} {} [x{} {:+}]\n", hx(s.store), hx(a), hx(s.load), hx(s.op), k, s.base, s.off);
            }
        }
        fs::write(outdir.join("fps_sites.txt"), t).map_err(|e| e.to_string())?;
        log(format!("fps census: every counter site reports its store (fps_sites.txt)"));
    }
    fs::write(outdir.join("funcs.h"), f).map_err(|e| e.to_string())?;
    let mut t = String::from("/* generated by recomp_eh.py -- do not edit */\n#include \"runtime.h\"\n#include \"funcs.h\"\n\n");
    t += "const FnEntry fn_table[] = {\n";
    for a in &all_funcs {
        // an overridden function is reached through a pointer too (LM3's screen shape has no direct call at all)
        match HOST_OVERRIDES.iter().find(|o| im.game && o.0 == *a) {
            Some(o) => t += &format!("  {{ 0x{}ULL, h_{} }},\n", hx(*a), o.1),
            None => t += &format!("  {{ 0x{}ULL, f_{} }},\n", hx(*a), hx(*a)),
        }
    }
    t += &format!("}};\nconst int fn_table_count = {};\n", all_funcs.len());
    t += "\n/* landing pad -> the function to call as fn(c, landing pad); sorted by address */\n";
    t += "typedef struct { uint64_t lp; void (*fn)(Ctx *, uint64_t); } NroResume;\n";
    t += "const NroResume resume_table_main[] = {\n";
    for (lp, e) in &first {
        t += &format!("  {{ 0x{}ULL, u_{} }},\n", hx(*lp), hx(*e));
    }
    t += &format!("  {{ 0, 0 }}\n}};\nconst int resume_count_main = {};\n", first.len());
    fs::write(outdir.join("table.c"), t).map_err(|e| e.to_string())?;
    fs::write(outdir.join("imports.c"), imports_c(im)).map_err(|e| e.to_string())?;
    crate::util::write_if_changed(&outdir.join("mod_switches.c"), mod_switches_c(im).as_bytes()).map_err(|e| format!("mod_switches.c: {}", e))?;
    let mut keep: HashSet<String> = files.iter().cloned().collect();
    keep.insert("table.c".into());
    keep.insert("imports.c".into());
    keep.insert("mod_switches.c".into());
    if let Ok(rd) = fs::read_dir(outdir) {
        for e in rd.flatten() {
            let n = e.file_name().to_string_lossy().to_string();
            if n.ends_with(".c") && !keep.contains(&n) {
                let _ = fs::remove_file(e.path());
            }
        }
    }
    let missing = info.pads.iter().filter(|lp| !first.contains_key(lp)).count();
    log(format!(
        "functions: {}   files: {} ({} rewritten)   instructions: {}   not translated: {}   ({:.0}s)",
        all_funcs.len(),
        files.len(),
        changed,
        total,
        bad,
        el()
    ));
    log(format!(
        "jump tables: {} of {} br sites decoded; {} of {} functions with a br switch over their tables' targets only, {} keep every instruction{}",
        jt[1],
        jt[0],
        jt[3],
        jt[2],
        jt[2] - jt[3],
        if super::jumptable::on() { "" } else { " (AGBUILD_JUMP_TABLES=0)" }
    ));
    if im.game && GUARDS > 0 {
        // a guard whose site no longer matches the lifted text is silent otherwise
        log(format!("port guards: {} of {} applied{}", jt[4], GUARDS, if jt[4] == GUARDS { "" } else { " -- WARNING: a guarded crash can come back" }));
    }
    if !im.switches.keys.is_empty() {
        log(format!(
            "code mod switches: {} ({} words), on or off at the game's start (main.switches, mod_switches.c)",
            im.switches.keys.len(),
            im.switches.words.len()
        ));
    }
    log(format!(
        "resume entries: {} landing pads ({} pads of the tables are in no lifted function), {} functions through nro_catch_call",
        first.len(),
        missing,
        catchers.len()
    ));
    Ok(())
}

/// [witchtime] the switches' table: the runtime sets game_mod_on from config/mods.ini at the game's start
/// (runtime/nnfs.c mod_switches_init). Always written (empty without mods): the runtime reads it from every game library.
fn mod_switches_c(im: &Image) -> String {
    let k = &im.switches.keys;
    let esc = |s: &str| -> String {
        s.bytes().map(|b| if (0x20..0x7f).contains(&b) && b != b'"' && b != b'\\' && b != b'?' { (b as char).to_string() } else { format!("\\{:03o}", b) }).collect()
    };
    let mut t = String::from("/* generated by agbuild (lifter/eh.rs) -- do not edit */\n");
    t += "/* the code mods compiled in as switches: per switch its mod, file and block key (as pchtxt.rs norm_key makes\n";
    t += " * them), each of which must be on in config/mods.ini; the block's default; and whether it is on, set at start */\n";
    t += &format!("const int game_mod_count = {};\nconst char *const game_mod_keys[] = {{\n", k.len());
    for (_, ks) in k {
        t += &format!("  \"{}\", \"{}\", \"{}\",\n", esc(&ks[0]), esc(&ks[1]), esc(&ks[2]));
    }
    t += "  0\n};\nconst unsigned char game_mod_default[] = {";
    for (d, _) in k {
        t += if *d { "1, " } else { "0, " };
    }
    t += &format!("0}};\n/* volatile: the PC Settings panel switches them while the game runs (a loop must not keep an old one) */\nvolatile unsigned char game_mod_on[{}];\n", k.len() + 1);
    t += &format!("/* blocks patched into main.elf, not switches: code mods on for the whole run */\nconst int game_mod_patched = {};\n", im.switches.patched);
    t += "/* per switch: its mod's folder as the player wrote it (the PC Settings panel's Mods page, runtime/pcmenu.c) */\nconst char *const game_mod_names[] = {\n";
    for (i, (_, ks)) in k.iter().enumerate() {
        t += &format!("  \"{}\",\n", esc(im.switches.names.get(i).unwrap_or(&ks[0])));
    }
    t += "  0\n};\n";
    t
}

/// [witchtime] main's own code run in place (runtime/native.c; Android, whose processor is the console's): nothing is
/// lifted but the port's edits, written as the `p` lines of the game's table file (runtime/game_tbl.c reads it; no C, so
/// a phone makes it without a compiler). Every function is lifted twice, as the binary has it and with the edits; each
/// statement that differs must be one of the forms below, which the runtime runs in place of that instruction or before
/// it. Also: the instruction patches (Image::patches) as words, every `mrs xN, tpidr_el0` (bionic owns that register),
/// and main's dynamic symbols.
///   p <pc> <kind> <old word> <other exit> <a> <b> <c> <d> <name>     (hex; name "-" for none)
pub fn native_table(im: &Image, log: &mut dyn FnMut(String)) -> Result<String, String> {
    let (info, starts, all_funcs, _, _) = discover(im, &mut |_| {})?;
    let cx = Ctx { im, starts: &starts, eh: &info, ro: None, regshadow_mode: 0, regshadow_allow: None, const_tbl: false };
    let recs: Vec<Result<Vec<(i64, String)>, String>> = all_funcs
        .par_chunks(400)
        .map(|part| {
            let (mut plt, mut plain, mut port) = (Plt::new(), FullEnv::new(im, false), FullEnv::new(im, im.game));
            let mut out = Vec::new();
            for &entry in part {
                if entry >= im.orig_text_end() {
                    let pcs = cave_reachable(im, entry);
                    let (a, _) = lift_pcs(im, &mut plain, &mut Fn::new(im.orig_text_end(), im.text_end()), &pcs, |_, _| None);
                    let (b, _) = lift_pcs(im, &mut port, &mut Fn::new(im.orig_text_end(), im.text_end()), &pcs, |_, _| None);
                    for (a, b) in a.iter().zip(&b).filter(|(a, b)| a.1 != b.1) {
                        out.push((a.0, native_record(im, entry, a.0, &a.1, &b.1, &[])?));
                    }
                    continue;
                }
                if plt.entry(im, entry).is_some() {
                    continue;
                }
                let end = extent(cx.starts, entry, im.orig_text_end());
                let (a, _) = lift_lines(im, &mut plain, &mut Fn::new(entry, end), |_, _| None);
                let (mut b, _) = lift_lines(im, &mut port, &mut Fn::new(entry, end), |_, _| None);
                port_edits(im, entry, end, &mut b);
                let counters = fps::sites(im, entry, end);
                for (a, b) in a.iter().zip(&b).filter(|(a, b)| a.1 != b.1) {
                    out.push((a.0, native_record(im, entry, a.0, &a.1, &b.1, &counters)?));
                }
            }
            Ok(out)
        })
        .collect();
    // a statement lifted in two functions (an extra branch target): the same edit, or the function it belongs to
    let mut sites: BTreeMap<i64, String> = BTreeMap::new();
    for r in recs {
        for (pc, rec) in r? {
            sites.entry(pc).or_insert(rec);
        }
    }
    let mut t = format!("text {:x}\n", im.text_size);
    let nsym = (im.strtab - im.symtab) / 24;
    for i in 0..nsym {
        let (name_off, _, shndx, value) = im.sym(i);
        t += &format!("sym {:x} {} {}\n", value, if shndx != 0 { 1 } else { 0 }, im.sym_name(name_off));
    }
    let mut words: Vec<(&i64, &u32)> = im.patches.iter().filter(|(a, _)| !sites.contains_key(a)).collect();
    words.sort();
    let mut n = [words.len(), 0, sites.len()];
    for (&pc, &new) in words {
        t += &format!("p {} word {:x} 0 {:x} 0 0 0 -\n", hx(pc), im.raw_word(pc), new);
    }
    for (_, rec) in &sites {
        t += rec;
    }
    let mut pc = im.base;
    while pc < im.orig_text_end() {
        let w = im.word(pc);
        if w & 0xffffffe0 == 0xd53bd040 {
            if sites.contains_key(&pc) || im.patches.contains_key(&pc) {
                return Err(format!("native: {} reads the thread pointer and is edited", hx(pc)));
            }
            t += &format!("p {} tpidr {:x} 0 {:x} 0 0 0 -\n", hx(pc), w, w & 31);
            n[1] += 1;
        }
        pc += 4;
    }
    // Only scan reachable instructions in code caves (never literal pool data) for mrs xN, tpidr_el0
    let mut cave_pcs = BTreeSet::new();
    for &entry in all_funcs.iter().filter(|&&a| a >= im.orig_text_end()) {
        cave_pcs.extend(cave_reachable(im, entry));
    }
    for pc in cave_pcs {
        let w = im.word(pc);
        if w & 0xffffffe0 == 0xd53bd040 {
            if sites.contains_key(&pc) || im.patches.contains_key(&pc) {
                return Err(format!("native: {} reads the thread pointer and is edited", hx(pc)));
            }
            t += &format!("p {} tpidr {:x} 0 {:x} 0 0 0 -\n", hx(pc), w, w & 31);
            n[1] += 1;
        }
    }
    log(format!("native: {} words, {} thread pointer reads, {} edits of the port run in place", n[0], n[1], n[2]));
    Ok(t)
}

/// a game's edited statement as main runs it in place: the `p` line's fields after the word (runtime/game_tbl.c g_kinds): the
/// handler, the other exit (0: none; its kinds that have one go there when the condition holds), and what it is given
pub struct NativeEdit {
    pub kind: &'static str,
    pub alt: i64,
    pub args: [i64; 4],
    pub name: &'static str,
}

/// one edited statement as a `p` line: Err when it is not a form the runtime runs (a new edit needs its form in
/// the game's native_edit and its handler in runtime/game_tbl.c)
fn native_record(im: &Image, entry: i64, pc: i64, plain: &str, port: &str, counters: &[fps::Site]) -> Result<String, String> {
    let w = im.raw_word(pc);
    let line = |kind: &str, alt: i64, a: i64, b: i64, c: i64, d: i64, name: &str| {
        Ok(format!("p {} {} {:x} {:x} {:x} {:x} {:x} {:x} {}\n", hx(pc), kind, w, alt, a, b, c, d, name))
    };
    // a handler that runs before the instruction moves it: it must mean the same at another address
    let movable = w & 0x7c000000 != 0x14000000 && w & 0x1f000000 != 0x10000000 && w & 0x7e000000 != 0x34000000 && w & 0x7e000000 != 0x36000000 && w & 0xff000010 != 0x54000000 && w & 0x3b000000 != 0x18000000;
    if let Some(e) = native_edit(entry, pc, plain, port) {
        if movable || !port.ends_with(plain) || e.kind == "callstore" {
            return line(e.kind, e.alt, e.args[0], e.args[1], e.args[2], e.args[3], e.name);
        }
    }
    let bad = || Err(format!("native: the edit at {} is not a form that runs in place: {}", hx(pc), port));
    if w & 0x7c000000 == 0x14000000 {
        // a call of a function with a host override
        let h = port.find("h_").map(|i| port[i + 2..].split('(').next().unwrap_or(""));
        if let Some(name) = h.filter(|n| plain.replace(&format!("f_{}(c)", hx(pc + sext((w & 0x3ffffff) as i64, 26) * 4)), &format!("h_{}(c)", n)) == port) {
            return line("call", 0, 0, 0, 0, 0, &format!("h_{}", name));
        }
        return bad();
    }
    if port == ";" {
        return Ok(format!("p {} word {:x} 0 d503201f 0 0 0 -\n", hx(pc), w)); // the statement is gone: a nop
    }
    // a frame counter: its add or subtract takes the frames due (runtime: the instruction's own fields, the +/- 1 scaled)
    if let Some(s) = counters.iter().find(|s| s.op == pc && im.fps_counters.contains(&s.store)) {
        if fps::patch_op(s, plain).as_deref() == Ok(port) {
            return match s.kind {
                fps::Kind::Int { delta, .. } => line("fpsci", 0, s.base as i64, s.val as i64, s.off, s.store, &format!("{}", delta)),
                fps::Kind::F1 { delta } => line("fpscf", 0, s.base as i64, s.val as i64 | (s.one as i64) << 8, s.off, s.store, &format!("{}", delta)),
                fps::Kind::FReg => line("fpsfs", 0, s.base as i64, s.one as i64, s.off, s.store, "-"),
                fps::Kind::IntReg { .. } => bad(),
            };
        }
    }
    bad()
}

/// every dynamic symbol by index: name, and whether this module defines it
fn imports_c(im: &Image) -> String {
    let nsym = (im.strtab - im.symtab) / 24;
    let mut f = String::from("/* generated by recomp.py -- do not edit */\n#include \"runtime.h\"\n\nconst DynSym dyn_syms[] = {\n");
    for i in 0..nsym {
        let (name_off, _, shndx, value) = im.sym(i);
        f += &format!("  {{ \"{}\", 0x{:x}ULL, {} }},\n", im.sym_name(name_off), value, if shndx != 0 { 1 } else { 0 });
    }
    f += &format!("}};\nconst int dyn_sym_count = {};\n", nsym);
    f
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::util::hex;
    use sha2::{Digest, Sha256};

    /// the committed stand-in main (testdata/fake_main) as `agbuild nso2elf` and `agbuild lift --no-patches` make it: the
    /// conversion's report and ELF, every file of the lift and the counts it logs
    #[test]
    fn lift_fake_main() {
        assert!(!fps::census_on(), "AGBUILD_FPS_CENSUS=1 adds the census to the lift: run the tests without it");
        let nso = fs::read(Path::new(env!("CARGO_MANIFEST_DIR")).join("testdata/fake_main/main.nso")).unwrap();
        let c = crate::nso::nso2elf(&nso).unwrap();
        let mut m = format!("{}\n{}  main.elf\n", c.report.join("\n"), hex(&Sha256::digest(&c.elf)));
        let dir = std::env::temp_dir().join(format!("agbuild-lift-{}", std::process::id()));
        let _ = fs::remove_dir_all(&dir);
        let mut log = Vec::new();
        lift_main(&Image::main(c.elf), &dir, &mut |l| log.push(l)).unwrap();
        whole_writes(&dir).unwrap();
        let mut names: Vec<String> = fs::read_dir(&dir).unwrap().map(|e| e.unwrap().file_name().to_string_lossy().into_owned()).collect();
        names.sort();
        for n in names {
            m += &format!("{}  {}\n", hex(&Sha256::digest(fs::read(dir.join(&n)).unwrap())), n);
        }
        for l in &log {
            // without the "(3s)" each step took
            let t = match l.rfind(" (") {
                Some(i) if l.ends_with("s)") && l[i + 2..l.len() - 2].bytes().all(|b| b.is_ascii_digit()) => l[..i].trim_end(),
                _ => l,
            };
            m += t;
            m += "\n";
        }
        if fs::read_to_string(crate::golden::path("lift_main.txt")).map_or(false, |g| g == m) || std::env::var_os("AGBUILD_BLESS").is_some() {
            let _ = fs::remove_dir_all(&dir);
        } else {
            eprintln!("{}the lift is kept in {}: diff -r it with an older build's `agbuild lift <ELF> <dir> --no-patches`", m, dir.display());
        }
        crate::golden::check("lift_main.txt", &m);
    }

    /// a listed counter whose store a mod made a nop is left out; any other address that is no site stops the build
    #[test]
    fn listed_counter_made_nop_by_mod() {
        let nso = fs::read(Path::new(env!("CARGO_MANIFEST_DIR")).join("testdata/fake_main/main.nso")).unwrap();
        let mut im = Image::main(crate::nso::nso2elf(&nso).unwrap().elf);
        let a = im.compute_starts()[0];
        assert!(fps::sites(&im, a, a + 4).is_empty());
        im.fps_counters.insert(a);
        let dir = std::env::temp_dir().join(format!("agbuild-fpsnop-{}", std::process::id()));
        let _ = fs::remove_dir_all(&dir);
        assert!(lift_main(&im, &dir, &mut |_| {}).unwrap_err().contains(&hx(a)));
        let o = im.file_off + (a - im.base) as usize;
        im.img[o..o + 4].copy_from_slice(&0xd503201fu32.to_le_bytes());
        let mut log = Vec::new();
        lift_main(&im, &dir, &mut |l| log.push(l)).unwrap();
        assert!(log.iter().any(|l| l.contains("made these stores a nop") && l.contains(&hx(a))), "{:?}", log);
        assert!(log.iter().any(|l| l.contains("fps counters: 0 sites")));
        let _ = fs::remove_dir_all(&dir);
    }

    /// the table of the stand-in main: every thread pointer read once with its word, and its dynamic symbols
    #[test]
    fn native_table_lists_reads_and_symbols() {
        let nso = fs::read(Path::new(env!("CARGO_MANIFEST_DIR")).join("testdata/fake_main/main.nso")).unwrap();
        let im = Image::main(crate::nso::nso2elf(&nso).unwrap().elf);
        let t = native_table(&im, &mut |_| {}).unwrap();
        let reads = (0..im.text_size / 4).filter(|i| im.word(im.base + i * 4) & 0xffffffe0 == 0xd53bd040).count();
        assert_eq!(t.matches(" tpidr ").count(), reads);
        assert_eq!(t.lines().filter(|l| l.starts_with("sym ")).count() as i64, (im.strtab - im.symtab) / 24);
        assert!(t.starts_with(&format!("text {:x}\n", im.text_size)));
    }

    #[test]
    fn whole_writes_of_scalar_results() {
        for (from, to) in [
            (
                "L_7100000000: { float t = fnan32(c->v[0].f[0] + c->v[1].f[0]); vzero(&c->v[2]); c->v[2].f[0] = t; }   /* a */\n",
                "L_7100000000: { float t = fnan32(c->v[0].f[0] + c->v[1].f[0]); vlow_f(&c->v[2], t); }   /* a */\n",
            ),
            ("{ double t = (double)0.5; vzero(&c->v[31]); c->v[31].df[0] = t; }", "{ double t = (double)0.5; vlow_df(&c->v[31], t); }"),
            ("{ uint64_t t = vget(&c->v[1], 2, 3); vzero(&c->v[4]); vset(&c->v[4], 2, 0, t); }", "{ uint64_t t = vget(&c->v[1], 2, 3); vlow_d(&c->v[4], t); }"),
            ("L_7100000004: c->v[3].d[1] = c->x[8];\n", "L_7100000004: vset(&c->v[3], 3, 1, c->x[8]);\n"),
        ] {
            assert_eq!(whole_line(from), to);
        }
        for same in [
            "{ float t = 0; vzero(&c->v[1]); c->v[2].f[0] = t; }",         // another register
            "{ float t = 0; vzero(&c->v[1]); c->v[1].f[0] = g() ? 1 : t; }", // a game's own value
            "{ uint64_t t = f(); vzero(&c->v[1]); vset(&c->v[1], 2, 0, t); }", // t may be wider than the lane
            "{ uint64_t t = vget(&c->v[1], 2, 0); vzero(&c->v[4]); vset(&c->v[4], 0, 0, t); }",
            "{ uint64_t t = vget(&c->v[1], 2, 0) | (1ULL << 32); vzero(&c->v[4]); vset(&c->v[4], 2, 0, t); }",
            "{ uint64_t t = vget(&c->v[1], 2, 0); t += 1; vzero(&c->v[4]); vset(&c->v[4], 2, 0, t); }",
            "if (c->v[1].d[1] = 2) c->v[3].d[1] = 4;",
            "vzero(&c->v[1]);",
        ] {
            assert_eq!(whole_line(same), same);
        }
    }

    /// a switched word is lifted as if / else, the later switch first; a call a switch makes is lifted as a function;
    /// the table names every switch; the rest of the lift is the same as without switches
    #[test]
    fn lift_switches() {
        let nso = fs::read(Path::new(env!("CARGO_MANIFEST_DIR")).join("testdata/fake_main/main.nso")).unwrap();
        let elf = crate::nso::nso2elf(&nso).unwrap().elf;
        let plain = Image::main(elf.clone());
        let starts = plain.compute_starts();
        let f = *starts.iter().find(|&&a| extent(&starts, a, plain.orig_text_end()) - a >= 0x20).unwrap();
        let callee = plain.orig_text_end() - 4; // the last word of the code: no function starts there
        assert!(!starts.contains(&callee));
        let bl = 0x94000000 | ((((callee - (f + 8)) >> 2) as u32) & 0x03ffffff);
        let mut im = Image::main(elf);
        im.switches = crate::pchtxt::Switches {
            keys: vec![
                (true, ["m".into(), "m/a.pchtxt".into(), "m/a.pchtxt :: ret".into()]),
                (false, ["n".into(), "n/\"q\".pchtxt".into(), "n/\"q\".pchtxt :: #1".into()]),
            ],
            words: [(f + 4 - im.base, vec![(0, 0xd65f03c0), (1, 0xd503201f)]), (f + 8 - im.base, vec![(1, bl)])].into_iter().collect(),
            names: vec!["M".into(), "N".into()],
            patched: 0,
            patched_files: vec![],
        };
        let dir = std::env::temp_dir().join(format!("agbuild-switches-{}", std::process::id()));
        let _ = fs::remove_dir_all(&dir);
        lift_main(&im, &dir, &mut |_| {}).unwrap();
        let all: String = fs::read_dir(&dir).unwrap().flatten().filter(|e| e.file_name().to_string_lossy().starts_with("c_")).map(|e| fs::read_to_string(e.path()).unwrap()).collect();
        let (a, b) = (format!("L_{}: {{ extern volatile unsigned char game_mod_on[]; if (game_mod_on[1]) {{ ; }} else if (game_mod_on[0]) {{ ", hx(f + 4)), format!("L_{}: {{ extern volatile unsigned char game_mod_on[]; if (game_mod_on[1]) {{ ", hx(f + 8)));
        assert!(all.contains(&a), "{}", a);
        assert!(all.contains(&b) && all.contains(&format!("f_{}(c);", hx(callee))), "{}", b);
        assert!(all.contains(&format!("void f_{}(Ctx *c)", hx(callee))), "the switch's call target is lifted");
        let table = fs::read_to_string(dir.join("mod_switches.c")).unwrap();
        assert!(table.contains("const int game_mod_count = 2;"));
        assert!(table.contains("\"n/\\042q\\042.pchtxt :: #1\""), "{}", table);
        assert!(table.contains("const unsigned char game_mod_default[] = {1, 0, 0};") && table.contains("volatile unsigned char game_mod_on[3];") && table.contains("const int game_mod_patched = 0;"));
        assert!(table.contains("const char *const game_mod_names[] = {\n  \"M\",\n  \"N\",\n  0\n};"), "{}", table);
        let _ = fs::remove_dir_all(&dir);
    }

    #[test]
    fn lift_code_cave_hooks_and_literal_pool() {
        let nso = fs::read(Path::new(env!("CARGO_MANIFEST_DIR")).join("testdata/fake_main/main.nso")).unwrap();
        let mut elf = crate::nso::nso2elf(&nso).unwrap().elf;
        let orig_im = Image::main(elf.clone());
        let orig_starts = orig_im.compute_starts();
        // Pick a real function in fake_main with room for a mid-function B detour
        let hook_fn = *orig_starts
            .iter()
            .find(|&&a| extent(&orig_starts, a, orig_im.orig_text_end()) - a >= 0x20)
            .expect("fake_main function with >= 0x20 bytes");
        let hook_pc = hook_fn + 8;
        let mid_return = hook_pc + 4;
        let base = orig_im.base;
        let cave1 = orig_im.orig_text_end(); // 0x7100018a30
        let cave2_pre = cave1 + 0xd0; // backward-branch target before cave2_entry
        let cave2_entry = cave2_pre + 12; // tests `goto L_<entry>;` when reachable PCs start before entry

        let enc_b = |pc: i64, dst: i64| -> u32 { 0x14000000 | ((((dst - pc) >> 2) as u32) & 0x03ffffff) };
        let enc_bl = |pc: i64, dst: i64| -> u32 { 0x94000000 | ((((dst - pc) >> 2) as u32) & 0x03ffffff) };
        let enc_cbz_x = |rt: u32, pc: i64, dst: i64| -> u32 { 0xb4000000 | (((((dst - pc) >> 2) as u32) & 0x7ffff) << 5) | rt };
        let enc_cbnz_x = |rt: u32, pc: i64, dst: i64| -> u32 { 0xb5000000 | (((((dst - pc) >> 2) as u32) & 0x7ffff) << 5) | rt };
        let enc_ldr_s_lit = |rt: u32, pc: i64, dst: i64| -> u32 { 0x1c000000 | (((((dst - pc) >> 2) as u32) & 0x7ffff) << 5) | rt };

        // Cave 1 at cave1:
        //   +0x00: cbz x0, +0x18 (skip over inline literal pool)
        //   +0x04: b +0x18 (also skips over inline literal pool)
        //   +0x08..+0x14: inline literal pool (float 1.0f, bogus out-of-range B, bogus out-of-range BL, bogus mrs tpidr)
        //   +0x18: ldr s0, [pc, #-0x10] (loads float 1.0f from +0x08)
        //   +0x1c: bl cave2_entry
        //   +0x20: b mid_return (tail-call back into mid-function in original .text)
        let lit_float = cave1 + 0x08;
        let lit_tpidr = cave1 + 0x14;
        let cave1_words: [u32; 9] = [
            enc_cbz_x(0, cave1 + 0x00, cave1 + 0x18),
            enc_b(cave1 + 0x04, cave1 + 0x18),
            0x3f800000, // 1.0f (data)
            0x14ffffff, // looks like B way outside .text (data: must not be lifted)
            0x94ffffff, // looks like BL way outside .text (data: must not be lifted)
            0xd53bd040, // looks like mrs x0, tpidr_el0 (data: must not appear in native_table)
            enc_ldr_s_lit(0, cave1 + 0x18, lit_float),
            enc_bl(cave1 + 0x1c, cave2_entry),
            enc_b(cave1 + 0x20, mid_return),
        ];
        // Cave 2 at cave2_pre (after a zero gap from cave1+0x24..cave2_pre):
        //   cave2_pre+0: add x0, x0, #7
        //   cave2_pre+4: mrs x1, tpidr_el0  (reachable: must appear in native_table)
        //   cave2_pre+8: ret
        //   cave2_entry+0: cbnz x0, cave2_pre
        //   cave2_entry+4: mov w0, #99
        //   cave2_entry+8: ret
        let cave2_tpidr = cave2_pre + 4;
        let cave2_words: [u32; 6] = [
            0x91001c00, // add x0, x0, #7
            0xd53bd041, // mrs x1, tpidr_el0
            0xd65f03c0, // ret
            enc_cbnz_x(0, cave2_entry, cave2_pre),
            0x52800c60, // movz w0, #99
            0xd65f03c0, // ret
        ];
        let to_bytes = |ws: &[u32]| -> Vec<u8> { ws.iter().flat_map(|w| w.to_le_bytes()).collect() };
        let mods: Vec<crate::pchtxt::Mod> = vec![(
            "cave.pchtxt".into(),
            "Code Cave".into(),
            vec![
                (hook_pc - base, enc_b(hook_pc, cave1).to_le_bytes().to_vec(), "cave.pchtxt:1".into()),
                (cave1 - base, to_bytes(&cave1_words), "cave.pchtxt:2".into()),
                (cave2_pre - base, to_bytes(&cave2_words), "cave.pchtxt:3".into()),
            ],
        )];
        crate::pchtxt::apply(&mut elf, &mods, &mut |_| {}).unwrap();

        let im = Image::main(elf);
        assert_eq!(im.orig_text_size, orig_im.orig_text_size);
        assert_eq!(im.text_size, (cave2_entry + 12) - base);

        let dir = std::env::temp_dir().join(format!("agbuild-cave-{}", std::process::id()));
        let _ = fs::remove_dir_all(&dir);
        let mut log = Vec::new();
        lift_main(&im, &dir, &mut |l| log.push(l)).unwrap();

        // Zero unimplemented words (literal pool and zero gap were not lifted as instructions)
        assert!(log.iter().any(|l| l.contains("not translated: 0")), "unexpected unimpl in log: {:?}", log);
        let funcs_h = fs::read_to_string(dir.join("funcs.h")).unwrap();
        assert!(funcs_h.contains(&format!("void f_{}(Ctx *c);", hx(cave1))));
        assert!(funcs_h.contains(&format!("void f_{}(Ctx *c);", hx(cave2_entry))));
        assert!(funcs_h.contains(&format!("void f_{}(Ctx *c);", hx(mid_return))));

        // Inspect lifted C for cave1 and cave2_entry
        let mut all_c = String::new();
        for e in fs::read_dir(&dir).unwrap().flatten() {
            let n = e.file_name().to_string_lossy().into_owned();
            if n.starts_with("c_") && n.ends_with(".c") {
                all_c += &fs::read_to_string(e.path()).unwrap();
            }
        }
        // Cave 1 skips the literal pool labels, loads lit_float via rdv, calls cave2_entry, and jumps back to mid_return
        assert!(!all_c.contains(&format!("L_{}:", hx(lit_float))));
        assert!(!all_c.contains(&format!("L_{}:", hx(lit_tpidr))));
        assert!(all_c.contains(&format!("rdv(0x{}ULL, 4)", hx(lit_float))));
        assert!(all_c.contains(&format!("f_{}(c);", hx(cave2_entry))));
        assert!(all_c.contains(&format!("f_{}(c); return; }}", hx(mid_return))));
        // Original .text functions stop at orig_text_end (never bleed into cave1)
        assert_eq!(all_c.matches(&format!("L_{}:", hx(cave1))).count(), 1);
        // Cave 2 emits `goto L_<cave2_entry>;` because cave2_pre < cave2_entry is reachable
        let cave2_pos = all_c.find(&format!("void f_{}(Ctx *c) {{", hx(cave2_entry))).expect("cave2_entry lifted");
        let cave2_body = &all_c[cave2_pos..all_c.len().min(cave2_pos + 600)];
        assert!(cave2_body.contains(&format!("goto L_{};", hx(cave2_entry))), "missing entry jump in {}", cave2_body);
        assert!(cave2_body.contains(&format!("L_{}:", hx(cave2_pre))));

        // native_table (Android): includes reachable cave tpidr read, excludes literal-pool fake tpidr word
        let tbl = native_table(&im, &mut |_| {}).unwrap();
        assert!(tbl.starts_with(&format!("text {:x}\n", im.text_size)));
        assert!(tbl.contains(&format!("p {} tpidr d53bd041 ", hx(cave2_tpidr))));
        assert!(!tbl.contains(&format!("p {} tpidr ", hx(lit_tpidr))));

        let _ = fs::remove_dir_all(&dir);
    }
}
