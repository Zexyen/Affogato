//! `agbuild textures`: the game's ASTC textures as BC7, converted once ahead of play (from Moon River #143).
//!
//! A GPU without ASTC makes the runtime decode every texture on the CPU and encode it as BC7 at its first draw, and a game
//! hands most of them over one frame before that draw: a frame of 100 ms and more where an area starts. This reads every
//! BNTX texture in the RomFS (the pieces of it that crate::game names), converts it with the runtime's own decoder and
//! encoder (runtime/tex_decode.c, so the blocks are the ones the game would make) and writes the pack the runtime looks
//! for in `build/cache/bc7` (runtime/tex_pack.c, `bc7_textures` in graphics.ini).

use intel_tex_2::{bc7, RgbaSurface};
use rayon::prelude::*;
use std::collections::HashSet;
use std::fs::{self, File};
use std::io::{Read, Seek, SeekFrom, Write};
use std::path::{Path, PathBuf};
use std::time::Instant;

#[inline]
pub(crate) fn r_u16_le(b: &[u8], o: usize) -> u16 {
    u16::from_le_bytes([b[o], b[o + 1]])
}
#[inline]
pub(crate) fn r_u32_le(b: &[u8], o: usize) -> u32 {
    u32::from_le_bytes([b[o], b[o + 1], b[o + 2], b[o + 3]])
}
#[inline]
pub(crate) fn r_u64_le(b: &[u8], o: usize) -> u64 {
    u64::from_le_bytes(b[o..o + 8].try_into().unwrap())
}
/// runtime/tex_pack.c tex_pack_hash
pub(crate) fn tex_pack_hash(p: &[u8]) -> u64 {
    let mut h = 0x9E37_79B9_7F4A_7C15u64 ^ (p.len() as u64);
    for chunk in p.chunks_exact(8) {
        let w = u64::from_le_bytes(chunk.try_into().unwrap());
        h = (h ^ w).wrapping_mul(0x0000_0100_0000_01B3u64);
        h ^= h >> 29;
    }
    h
}

/// The NVN format of a BNTX ASTC format (0x2D to 0x3A in its high byte, 4x4 to 12x12). sRGB or not is the runtime's to ignore.
fn astc_fmt(bntx_fmt: u32) -> Option<u32> {
    let f = bntx_fmt >> 8;
    (0x2D..=0x3A).contains(&f).then(|| f - 0x2D + 0x79)
}

#[derive(Clone)]
pub(crate) struct PackedTex {
    pub(crate) hash: u64,
    pub(crate) data_size: u64,
    pub(crate) format: u32,
    pub(crate) width: u32,
    pub(crate) height: u32,
    pub(crate) levels: u16,
    pub(crate) layers: u16,
    pub(crate) out_fmt: u16,
    pub(crate) raw_len: u32,
    pub(crate) stored: Vec<u8>,
}

/// The pack files' name ending (project.h PROJECT_PACK_EXT, "wtx" without it).
const EXT: &str = env!("PROJECT_PACK_EXT");

/// Writes a texture pack (index.wtx, <prefix>N.wtx shards, `complete`) in the format of runtime/tex_pack.c / tex_pack.h.
pub(crate) struct PackWriter {
    out_dir: PathBuf,
    prefix: &'static str,
    seen: HashSet<(u64, u64, u32, u32, u32, u16, u16)>,
    shard_names: Vec<String>,
    shard_file: Option<File>,
    shard_off: u64,
    pub(crate) entries: Vec<(u64, u64, u64, u32, u32, u32, u32, u32, u16, u16, u16, u16)>,
    pub(crate) total_raw: u64,
    pub(crate) total_stored: u64,
}

impl PackWriter {
    const SHARD_LIMIT: u64 = 512 * 1024 * 1024;

    /// Removes the `complete` marker: the pack counts only once finish() has written it again.
    pub(crate) fn new(out_dir: &Path, prefix: &'static str) -> Result<Self, String> {
        fs::create_dir_all(out_dir).map_err(|e| format!("{}: {}", out_dir.display(), e))?;
        let _ = fs::remove_file(out_dir.join("complete"));
        Ok(PackWriter {
            out_dir: out_dir.to_path_buf(),
            prefix,
            seen: HashSet::new(),
            shard_names: Vec::new(),
            shard_file: None,
            shard_off: 0,
            entries: Vec::new(),
            total_raw: 0,
            total_stored: 0,
        })
    }

    fn key(t: &PackedTex) -> (u64, u64, u32, u32, u32, u16, u16) {
        (t.hash, t.data_size, t.format, t.width, t.height, t.levels, t.layers)
    }

    pub(crate) fn has(&self, t: &PackedTex) -> bool {
        self.seen.contains(&Self::key(t))
    }

    /// false: the pack already holds a texture with this key.
    pub(crate) fn add(&mut self, t: PackedTex) -> Result<bool, String> {
        if !self.seen.insert(Self::key(&t)) {
            return Ok(false);
        }
        if self.shard_file.is_none() || (self.shard_off > 0 && self.shard_off + t.stored.len() as u64 > Self::SHARD_LIMIT) {
            let name = format!("{}{}.{}", self.prefix, self.shard_names.len(), EXT);
            self.shard_file = Some(File::create(self.out_dir.join(&name)).map_err(|e| format!("{}: {}", name, e))?);
            self.shard_names.push(name);
            self.shard_off = 0;
        }
        self.shard_file.as_mut().unwrap().write_all(&t.stored).map_err(|e| format!("shard write: {}", e))?;
        self.entries.push((
            t.hash,
            t.data_size,
            self.shard_off,
            t.stored.len() as u32,
            t.raw_len,
            t.format,
            t.width,
            t.height,
            t.levels,
            t.layers,
            (self.shard_names.len() - 1) as u16,
            t.out_fmt,
        ));
        self.shard_off += t.stored.len() as u64;
        self.total_raw += t.raw_len as u64;
        self.total_stored += t.stored.len() as u64;
        Ok(true)
    }

    /// Writes the sorted index and the marker: (textures, raw bytes, stored bytes, shards).
    pub(crate) fn finish(mut self) -> Result<(usize, u64, u64, usize), String> {
        self.shard_file = None;
        let (mut entries, shard_names, out_dir) = (std::mem::take(&mut self.entries), &self.shard_names, &self.out_dir);
        entries.sort_by_key(|e| e.0);
        let mut idx = File::create(out_dir.join(format!("index.{}", EXT))).map_err(|e| format!("index.{}: {}", EXT, e))?;
        idx.write_all(format!("{}I", EXT.to_uppercase()).as_bytes()).map_err(|e| e.to_string())?;
        idx.write_all(&1u32.to_le_bytes()).map_err(|e| e.to_string())?;
        idx.write_all(&(shard_names.len() as u32).to_le_bytes()).map_err(|e| e.to_string())?;
        idx.write_all(&(entries.len() as u32).to_le_bytes()).map_err(|e| e.to_string())?;
        for name in shard_names.iter() {
            let mut slot = [0u8; 32];
            let nb = name.as_bytes();
            slot[..nb.len().min(31)].copy_from_slice(&nb[..nb.len().min(31)]);
            idx.write_all(&slot).map_err(|e| e.to_string())?;
        }
        for e in &entries {
            idx.write_all(&e.0.to_le_bytes()).map_err(|e| e.to_string())?;
            idx.write_all(&e.1.to_le_bytes()).map_err(|e| e.to_string())?;
            idx.write_all(&e.2.to_le_bytes()).map_err(|e| e.to_string())?;
            idx.write_all(&e.3.to_le_bytes()).map_err(|e| e.to_string())?;
            idx.write_all(&e.4.to_le_bytes()).map_err(|e| e.to_string())?;
            idx.write_all(&e.5.to_le_bytes()).map_err(|e| e.to_string())?;
            idx.write_all(&e.6.to_le_bytes()).map_err(|e| e.to_string())?;
            idx.write_all(&e.7.to_le_bytes()).map_err(|e| e.to_string())?;
            idx.write_all(&e.8.to_le_bytes()).map_err(|e| e.to_string())?;
            idx.write_all(&e.9.to_le_bytes()).map_err(|e| e.to_string())?;
            idx.write_all(&e.10.to_le_bytes()).map_err(|e| e.to_string())?;
            idx.write_all(&e.11.to_le_bytes()).map_err(|e| e.to_string())?;
            idx.write_all(&0u32.to_le_bytes()).map_err(|e| e.to_string())?;
        }
        drop(idx);

        fs::write(out_dir.join("complete"), format!("{}\n", entries.len())).map_err(|e| format!("complete: {}", e))?;
        Ok((entries.len(), self.total_raw, self.total_stored, shard_names.len()))
    }
}

extern "C" {
    // tools/agbuild/src/tex_shim.c
    fn tx_info(fmt: i32, w: i32, h: i32, mips: i32, layout: i32, levels: *mut i32, bc7_size: *mut i64) -> i64;
    fn tx_bc7(fmt: i32, w: i32, h: i32, mips: i32, layout: i32, src: *const u8, out: *mut u8) -> i32;
}

// shortcut: intel_tex_2's Windows archives are built for MSVC; release.yml gives them to the gnullvm build. These are what
// they ask of the MSVC runtime, plus the ASTC encoder's C++ half (a stub: only BC7 is called).
#[cfg(all(windows, target_env = "gnu"))]
mod msvc_shim {
    #[no_mangle]
    #[used]
    pub static _fltused: i32 = 0;
    #[no_mangle]
    pub extern "C" fn pack_block_c() {
        std::process::abort()
    }
    std::arch::global_asm!(".globl __chkstk", "__chkstk:", "jmp ___chkstk_ms");
}

/// One RGBA8 level as BC7 by Intel's encoder, for a game's own `textures` hook: some 6 dB above the runtime's mode 6 blocks at its
/// very fast setting. A texture without alpha spends the block's bits on colour.
/// shortcut: the packs below keep the runtime's blocks, use this there too when a game's packs should look better
#[allow(dead_code)]
pub fn encode_bc7(w: usize, h: usize, rgba: &[u8], out: &mut Vec<u8>) {
    let (pw, ph, p) = pad4(w, h, rgba);
    let surface = RgbaSurface { data: &p, width: pw as u32, height: ph as u32, stride: (pw * 4) as u32 };
    let s = if p.chunks_exact(4).all(|t| t[3] == 255) { bc7::opaque_very_fast_settings() } else { bc7::alpha_very_fast_settings() };
    out.extend_from_slice(&bc7::compress_blocks(&s, &surface));
}

/// BC7 wants whole blocks: edge texels repeated, as tex_encode_bc3 does
fn pad4(w: usize, h: usize, rgba: &[u8]) -> (usize, usize, Vec<u8>) {
    let (pw, ph) = ((w + 3) & !3, (h + 3) & !3);
    let mut p = vec![0u8; pw * ph * 4];
    for y in 0..ph {
        for x in 0..pw {
            let s = (y.min(h - 1) * w + x.min(w - 1)) * 4;
            let d = (y * pw + x) * 4;
            p[d..d + 4].copy_from_slice(&rgba[s..s + 4]);
        }
    }
    (pw, ph, p)
}

/// One ASTC texture found in a file: where its bytes are and how the runtime will ask for it.
struct Found {
    off: usize,
    data_size: usize,
    bc7_size: usize,
    fmt: u32,
    w: u32,
    h: u32,
    mips: u32,
    levels: u16,
    layout: u32,
    hash: u64,
}

impl Found {
    fn key(&self) -> PackedTex {
        PackedTex {
            hash: self.hash,
            data_size: self.data_size as u64,
            format: self.fmt,
            width: self.w,
            height: self.h,
            levels: self.levels,
            layers: 1,
            out_fmt: 0x4D,
            raw_len: self.bc7_size as u32,
            stored: Vec::new(),
        }
    }
}

/// Every plain 2D ASTC texture of the BNTX files in `buf`, wherever they sit (.wtp, .wtb, inside a .dat or alone).
fn find_textures(buf: &[u8]) -> Vec<Found> {
    let mut out = Vec::new();
    let mut at = 0;
    while let Some(p) = buf[at..].windows(8).position(|w| w == b"BNTX\0\0\0\0") {
        let base = at + p;
        at = base + 8;
        let bntx = &buf[base..];
        if bntx.len() < 0x40 || &bntx[0x20..0x24] != b"NX  " {
            continue;
        }
        let count = r_u32_le(bntx, 0x24) as usize;
        let ptrs = r_u64_le(bntx, 0x28) as usize;
        for i in 0..count.min(4096) {
            let Some(brti) = bntx.get(ptrs + i * 8..ptrs + i * 8 + 8).map(|b| r_u64_le(b, 0) as usize) else { break };
            let Some(hdr) = bntx.get(brti..brti + 0x78) else { continue };
            // shortcut: cube maps, arrays and 3D textures are left to the runtime's decode at their use, add them if they show in nvn_vk_upl
            if &hdr[0..4] != b"BRTI" || hdr[0x11] != 2 || r_u32_le(hdr, 0x2C) != 1 || r_u32_le(hdr, 0x30) != 1 {
                continue;
            }
            let (mips, w, h, layout) = (r_u16_le(hdr, 0x16) as u32, r_u32_le(hdr, 0x24), r_u32_le(hdr, 0x28), r_u32_le(hdr, 0x34));
            let Some(fmt) = astc_fmt(r_u32_le(hdr, 0x1C)) else { continue };
            if w == 0 || h == 0 || w > 16384 || h > 16384 || mips == 0 || mips > 16 {
                continue;
            }
            let Some(off) = bntx.get(r_u64_le(hdr, 0x70) as usize..).filter(|b| b.len() >= 8).map(|b| r_u64_le(b, 0) as usize) else { continue };
            let (mut levels, mut bc7) = (0i32, 0i64);
            let data_size = unsafe { tx_info(fmt as i32, w as i32, h as i32, mips as i32, layout as i32, &mut levels, &mut bc7) };
            if data_size <= 0 || bc7 <= 0 || bc7 > u32::MAX as i64 {
                continue;
            }
            let Some(data) = bntx.get(off..off + data_size as usize) else { continue };
            out.push(Found {
                off: base + off,
                data_size: data_size as usize,
                bc7_size: bc7 as usize,
                fmt,
                w,
                h,
                mips,
                levels: levels as u16,
                layout,
                hash: tex_pack_hash(data),
            });
        }
    }
    out
}

fn convert(buf: &[u8], f: &Found) -> Option<PackedTex> {
    let mut raw = vec![0u8; f.bc7_size];
    let src = &buf[f.off..f.off + f.data_size];
    if unsafe { tx_bc7(f.fmt as i32, f.w as i32, f.h as i32, f.mips as i32, f.layout as i32, src.as_ptr(), raw.as_mut_ptr()) } != 0 {
        return None;
    }
    let comp = lz4_flex::block::compress(&raw);
    Some(PackedTex { stored: if comp.len() < raw.len() { comp } else { raw }, ..f.key() })
}

/// Every file below the RomFS as it is, for games whose textures lie in plain files.
pub fn romfs_files(romfs: &Path) -> Result<Vec<(PathBuf, u64, usize)>, String> {
    let mut files = Vec::new();
    crate::setup::walk_files(romfs, "", &mut files);
    files.sort(); // the same pack from the same dump
    files.into_iter().map(|(_, p)| fs::metadata(&p).map(|m| (p.clone(), 0, m.len() as usize)).map_err(|e| format!("{}: {}", p.display(), e))).collect()
}

pub fn main(args: &[String], repo: &Path) -> Result<(), String> {
    let (mut romfs, mut out_dir) = (repo.join("targets/romfs"), repo.join("build/cache/bc7"));
    let mut it = args.iter();
    while let Some(a) = it.next() {
        let mut dir = || it.next().map(PathBuf::from).ok_or(format!("{} needs a folder", a));
        match a.as_str() {
            "--romfs" => romfs = dir()?,
            "--out" => out_dir = dir()?,
            "--repo" => drop(dir()?), // main.rs reads it
            _ => return Err(format!("unexpected argument: {} (usage: agbuild textures [--romfs <dir>] [--out <dir>])", a)),
        }
    }
    if !romfs.is_dir() {
        return Err(format!("{}: no RomFS there (run setup first or pass --romfs)", romfs.display()));
    }
    let t0 = Instant::now();
    let work = crate::game_hooks::texture_pieces(&romfs)?;
    println!("[textures] {} files in {}", work.len(), romfs.display());

    // shortcut: a stopped run starts over, keep the finished shards and skip their keys if the conversion gets slow enough to matter
    let mut pack = PackWriter::new(&out_dir, "bc7_")?;
    for name in fs::read_dir(&out_dir).map_err(|e| format!("{}: {}", out_dir.display(), e))?.flatten().map(|e| e.path()) {
        if name.extension().and_then(|s| s.to_str()) == Some(EXT) {
            fs::remove_file(&name).map_err(|e| format!("{}: {}", name.display(), e))?;
        }
    }

    // disk reads stay in order; unpacking, searching and converting use every core. A batch is at most 32 files or 512 MB
    let mut done = 0;
    while done < work.len() {
        let (first, mut bytes) = (done, 0);
        let mut raws = Vec::new();
        while done < work.len() && (done == first || (done - first < 32 && bytes + work[done].2 <= 512 << 20)) {
            let (p, off, size) = &work[done];
            let mut b = vec![0u8; *size];
            let mut f = File::open(p).map_err(|e| format!("{}: {}", p.display(), e))?;
            f.seek(SeekFrom::Start(*off)).and_then(|_| f.read_exact(&mut b)).map_err(|e| format!("{}: {}", p.display(), e))?;
            raws.push(b);
            bytes += size;
            done += 1;
        }
        let found: Vec<(Vec<u8>, Vec<Found>)> = raws
            .into_par_iter()
            .map(|raw| {
                let buf = crate::game_hooks::texture_unpack(raw);
                let f = find_textures(&buf);
                (buf, f)
            })
            .collect();
        // the same texture sits in many files: convert each key once
        let mut todo: Vec<(usize, &Found)> = Vec::new();
        let mut batch_keys = HashSet::new();
        for (bi, (_, fs_)) in found.iter().enumerate() {
            for f in fs_ {
                if !pack.has(&f.key()) && batch_keys.insert((f.hash, f.data_size, f.fmt, f.w, f.h, f.levels)) {
                    todo.push((bi, f));
                }
            }
        }
        let made: Vec<Option<PackedTex>> = todo.par_iter().map(|&(bi, f)| convert(&found[bi].0, f)).collect();
        for t in made.into_iter().flatten() {
            pack.add(t)?;
        }
        // the launcher's progress bar reads this line
        println!("[{}/{}] textures ({} unique, {:.1} MB written)", done, work.len(), pack.entries.len(), pack.total_stored as f64 / (1024.0 * 1024.0));
    }
    if pack.entries.is_empty() {
        return Err("no ASTC textures found (are they in archives crate::game does not unpack?)".into());
    }
    let (n, raw, stored, shards) = pack.finish()?;
    println!(
        "[textures] done in {:.1}s: {} textures, {:.2} GiB raw -> {:.2} GiB in {} shards -> {}",
        t0.elapsed().as_secs_f64(),
        n,
        raw as f64 / (1024.0 * 1024.0 * 1024.0),
        stored as f64 / (1024.0 * 1024.0 * 1024.0),
        shards,
        out_dir.display()
    );
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    /// A BNTX with one 16x16 ASTC 8x8 texture of 5 levels around `data`.
    fn bntx(data: &[u8]) -> Vec<u8> {
        let mut b = vec![0u8; 0x200];
        b[0..4].copy_from_slice(b"BNTX");
        b[0x20..0x24].copy_from_slice(b"NX  ");
        b[0x24..0x28].copy_from_slice(&1u32.to_le_bytes());
        b[0x28..0x30].copy_from_slice(&0x40u64.to_le_bytes());
        b[0x40..0x48].copy_from_slice(&0x80u64.to_le_bytes());
        let h = 0x80;
        b[h..h + 4].copy_from_slice(b"BRTI");
        b[h + 0x11] = 2;
        b[h + 0x16..h + 0x18].copy_from_slice(&5u16.to_le_bytes());
        b[h + 0x1C..h + 0x20].copy_from_slice(&0x3401u32.to_le_bytes());
        for o in [0x24, 0x28] {
            b[h + o..h + o + 4].copy_from_slice(&16u32.to_le_bytes());
        }
        for o in [0x2C, 0x30] {
            b[h + o..h + o + 4].copy_from_slice(&1u32.to_le_bytes());
        }
        b[h + 0x70..h + 0x78].copy_from_slice(&0x100u64.to_le_bytes());
        b[0x100..0x108].copy_from_slice(&0x200u64.to_le_bytes());
        b.extend_from_slice(data);
        b
    }

    #[test]
    fn finds_and_converts_a_texture() {
        // five levels of one 64-byte row of blocks each, rounded up to a GOB: what the runtime hashes
        let size = 2560;
        let data: Vec<u8> = (0..size).map(|i| (i * 7) as u8).collect();
        let mut file = vec![0u8; 0x30]; // not at the start of the file, as in a .dat
        file.extend_from_slice(&bntx(&data));
        let found = find_textures(&file);
        assert_eq!(found.len(), 1);
        let f = &found[0];
        assert_eq!((f.off, f.data_size, f.fmt, f.levels), (0x230, size, 0x80, 5));
        assert_eq!(f.hash, tex_pack_hash(&data));
        // 16, 8, 4, 2, 1 texels: 16 + 4 + 1 + 1 + 1 blocks of 16 bytes
        assert_eq!(f.bc7_size, 23 * 16);
        let t = convert(&file, f).unwrap();
        assert_eq!((t.raw_len, t.out_fmt, t.layers), (23 * 16, 0x4D, 1));
        // a header cut short is skipped, not read past its end
        assert!(find_textures(&file[..0x30 + 0x90]).is_empty());
    }
}
