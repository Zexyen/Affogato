//! The game this checkout builds: what agbuild knows about one game only. The dump it accepts, the addresses the lifter
//! patches or sends to host functions (../runtime/game_shim_eh.c), and the runtime sources only this game needs.
//! tools/agbuild/src/main.rs includes this file as `crate::game`.
//!
//! This is the stand-in: it accepts no dump and has no addresses. A project made from the template fills it in.

use crate::lifter::Image;
use std::path::{Path, PathBuf};

/// the folder under games/
pub const NAME: &str = "standin";

/// this game's own runtime sources (../runtime), built into the host runtime after the shared ones
pub const RUNTIME_SOURCES: &[&str] = &["prompts.c"];

/// data the game library exports to the runtime besides the tables every game has (../runtime/game_shim_eh.c)
pub const EXPORTS: &[&str] = &[
    "game_fsr_w",
    "game_fsr_h",
    "game_fsr_phases",
    "game_pace_hz",
    "game_rs_sx",
    "game_rs_sy",
    "game_mv_pairs",
    "game_cam_ring",
    "game_cam_seq",
    "game_cutscene_fps",
    "game_model_lod",
    "game_effects",
    "game_mouse_cam",
    "game_mouse_cam_live",
    "game_mouse_spin",
    "game_mouse_spin_mrad",
    "game_mash_assist",
];

// ---- the one version this port handles
pub const DISPLAY_NAME: &str = "Stand-in";
pub const UPDATE_LABEL: &str = "";
pub const VERSION: &str = "no game: games/standin/agbuild/mod.rs names no dump yet";
/// Nintendo Switch Title IDs (base: 0100..., update: base | 0x800). Filled in per game for NSP/XCI extraction.
pub const TITLE_MASK: u64 = 0xFFFF_FFFF_FFFF_F000;
pub const TITLE_BASE_ID: u64 = 0;
pub const TITLE_UPDATE_ID: u64 = 0x800;
/// the dump's exefs files: name, size, sha256, NSO build id. The first is main
pub const EXEFS: &[(&str, u64, &str, Option<&str>)] = &[];
/// the files of EXEFS a dump must have
pub const REQUIRED: &[&str] = &[];
/// a few RomFS files checked one by one: path, size, sha256
pub const ROMFS_FILES: &[(&str, u64, &str)] = &[];
/// the whole RomFS: file count, bytes, sha256 of its manifest (the verify step prints the one it found)
pub const ROMFS_MANIFEST: (usize, u64, &str) = (0, 0, "");

/// this main is the game the tables below are for (another program of the same application has other code)
pub fn is_game(_img: &[u8]) -> bool {
    false
}

/// game functions whose direct calls (BL) go to a host function instead: (address, name) calls h_<name>(Ctx *c)
pub const HOST_OVERRIDES: &[(i64, &str)] = &[];

/// `agbuild textures`: the pieces of the RomFS to look for BNTX textures in: file, offset, size. The stand-in takes every
/// file as it is; a game that keeps them in archives lists the archives' members, so that one piece fits into memory
pub fn texture_pieces(romfs: &Path) -> Result<Vec<(PathBuf, u64, usize)>, String> {
    crate::textures::romfs_files(romfs)
}

/// one piece of texture_pieces as read, unpacked when the game compresses it
pub fn texture_unpack(raw: Vec<u8>) -> Vec<u8> {
    raw
}

/// for `patches`: the instruction `BL target` at pc. A game function's instruction replaced by a call to an address no code has,
/// which HOST_OVERRIDES names, is a host hook in the middle of the function; the hook does the replaced instruction's work too
#[allow(dead_code)]
fn encode_bl(pc: i64, target: i64) -> Result<u32, String> {
    let diff = target - pc;
    if diff & 3 != 0 || !(-(1 << 27)..1 << 27).contains(&diff) {
        return Err(format!("BL out of range: {pc:#x} -> {target:#x}"));
    }
    Ok(0x9400_0000 | ((diff >> 2) as u32 & 0x03ff_ffff))
}

/// for `patches`: the word at addr replaced, after a check that it is the one the patch was made for
#[allow(dead_code)]
fn patch_word(im: &mut Image, addr: i64, expected: u32, replacement: u32) -> Result<(), String> {
    let got = im.word(addr);
    if got != expected {
        return Err(format!("patch {addr:#x}: expected word {expected:#010x}, found {got:#010x}"));
    }
    im.patches.insert(addr, replacement);
    Ok(())
}

/// instruction patches of main, checked against the words the binary has (im.patches), and its frame counters
pub fn patches(im: &mut Image) -> Result<(), String> {
    if !im.game {
        return Ok(());
    }
    im.fps_counters = counters();
    Ok(())
}

/// ../lifter/fps_counters.txt: the store address of every site of main whose add counts the game time due
pub fn counters() -> std::collections::HashSet<i64> {
    include_str!("../lifter/fps_counters.txt")
        .lines()
        .filter_map(|l| l.split_whitespace().next())
        .filter(|w| !w.starts_with('#'))
        .map(|w| i64::from_str_radix(w, 16).expect("fps_counters.txt: a hex store address"))
        .collect()
}

#[cfg(test)]
mod tests {
    #[test]
    fn bl_words() {
        assert_eq!(super::encode_bl(0x7100001000, 0x7100001004), Ok(0x9400_0001));
        assert_eq!(super::encode_bl(0x7100001004, 0x7100001000), Ok(0x97ff_ffff));
        assert!(super::encode_bl(0x7100001000, 0x7110001000).is_err());
        assert!(super::encode_bl(0x7100001000, 0x7100001002).is_err());
    }
}
