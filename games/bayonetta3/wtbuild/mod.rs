//! Bayonetta 3 (Witch Time): what wtbuild knows about this one game. The dump it accepts, the addresses the lifter
//! patches or sends to host functions (games/bayonetta3/runtime/game_shim_eh.c in this folder), and the runtime sources that only this
//! game needs. tools/wtbuild/src/main.rs includes this folder as `crate::game`.

pub mod texpack;
pub mod text;
pub mod text_strings;

use crate::lifter::Image;
use crate::util::{u16_at, u32_at, u64_at};

/// the folder under games/
pub const NAME: &str = "bayonetta3";

/// this game's own runtime sources (games/bayonetta3/runtime), built into the host runtime after the shared ones
pub const RUNTIME_SOURCES: &[&str] = &["pkz_dump.c", "options_row.c", "prompts.c", "presence.c"];

// ---- the one version this port handles
pub const VERSION: &str = "the build with main build ID b47cc79b88b7091e";
/// name, size, sha256, NSO build id
pub const EXEFS: [(&str, u64, &str, Option<&str>); 5] = [
    (
        "main",
        16894145,
        "499983f6adabc071488be7fe75f547c079c8c8dac95c3573e78a4277d7641800",
        Some("b47cc79b88b7091ea514b2b725c50ae01c6f00df"),
    ),
    (
        "sdk",
        5989236,
        "2a89fa1c0e677710e89ed29b578162affef530a0c9b8c93cda15d50a57a20d28",
        Some("357efc198e728cb5d55265aff304f03cfc9cc0e3"),
    ),
    (
        "subsdk0",
        3385425,
        "f38d30e8241ee208cbf3090f44613e328af517ad199eb5985619416bb2cbcb55",
        Some("a8cb97803f7f442a3b6cce1c7cd4ee4a78b7def3"),
    ),
    (
        "rtld",
        7132,
        "8e08c8cf2e4d6b39d69643af10ce765d39c06860878224c68f8cafc45a2636aa",
        Some("567cdd4c5251494c5cd70822e3ccc740c190c2b2"),
    ),
    ("main.npdm", 1604, "0a716fe54a6bad240c5ae69310e6daebd0f94eccbd0348c15f3e786fd60089ca", None),
];
pub const REQUIRED: [&str; 4] = ["main", "sdk", "subsdk0", "main.npdm"]; // subsdk0: main imports from it (movie playback)
pub const ROMFS_FILES: [(&str, u64, &str); 3] = [
    ("root_000.pkz", 7323136, "87e7d717d1ced64d155d07e0b5197b2b24c08317b03c89d7ad49671699b2ce88"),
    ("Text_000.pkz", 2395648, "e9eb6c45bf8ea944578497831e46baa80a6aedea3d2464e2f323b821f8b6c3c9"),
    ("chapter_000.pkz", 39040, "dac504642db7b44018613a0c8aef968208ab65f7d54bfd54dab77c48aa05209e"),
];
pub const ROMFS_MANIFEST: (usize, u64, &str) = (552, 15047510227, "4926189e02ad8f4a385ac36f21fd62a914926fd70778869bec2f4bd19afab741");

/// [witchtime] program 1 of the application (issue 115): the Old Picture Book's story (the Bayonetta Origins prologue),
/// which Bayonetta 3 starts with nn::oe::ExecuteProgram. From the dump's program1/ folder (exefs/ main, sdk, main.npdm and
/// romfs/, extracted from the update as the game's own), when it has one: convert, tables, lift, compile and link on its
/// own folders (layout.rs), into targets/program1 and build/program1. Without it the book cannot open; the rest plays.
pub const PROGRAM1_EXEFS: [(&str, u64, &str); 3] = [
    ("main", 12840018, "d6e43604b86503373c108e40800af680c8f4133d6d42af869f462a39dd7f3cdf"),
    ("sdk", 5989236, "2a89fa1c0e677710e89ed29b578162affef530a0c9b8c93cda15d50a57a20d28"),
    ("main.npdm", 1604, "060e9cc8c9541b245240ce76c44401a6984cc6f070e96d1d9ed428d553f05153"),
];

/// [witchtime] the module path at the start of main's rodata (the second PT_LOAD) names the project: Bayonetta 3 is
/// "...\PRJ_040.nss" (program 1 of the same game, the picture book, is PRJ_041)
pub fn is_b3(img: &[u8]) -> bool {
    let phoff = u64_at(img, 0x20) as usize;
    let ro = (0..u16_at(img, 0x38) as usize).map(|i| phoff + i * 0x38).filter(|&p| u32_at(img, p) == 1).nth(1);
    let Some(p) = ro else { return false };
    let off = u64_at(img, p + 8) as usize;
    let len = (u32_at(img, off + 4) as usize).min(0x200);
    img.get(off + 8..off + 8 + len).map_or(false, |s| s.ends_with(b"\\PRJ_040.nss"))
}

/// [witchtime] Game functions whose direct calls (BL) go to a host function instead (games/bayonetta3/runtime/game_shim_eh.c); the lifted
/// body stays (indirect calls, the check WT_HOSTFN_CHECK=1). 0x7100b382c0: splits a 32-bit value into its even and odd
/// bits with three bit reversals and a 32-step loop; a tree walk of B3 calls it so often that the main thread spent
/// 115-130 ms a frame in it in trains of frames in Tokyo. 0x7100d02de0: the main loop's frame-rate mode setter (one
/// caller, 0x7100670c4c; 0 = 60 fps, 1 = 30, 2 = 15): with cutscene_fps = 60 a 1 becomes 0; 0x7100c1f600: the per-frame
/// clock, whose fixed step is then halved (real time).
/// The last five are the Options screen's fifth tab (games/bayonetta3/docs/RE_NOTES.md section 8, "The fifth tab").
pub const HOST_OVERRIDES: &[(i64, &str)] = &[
    (0x7100b382c0, "morton_split32"),
    (0x7100d02de0, "fps_mode_set"),
    (0x7100c1f600, "frame_clock"),
    (0x71007e1fe4, "quad_walk"),
    (0x7100b20a20, "main_pass"),
    (0x710067037c, "step_kind"),
    (0x7100983610, "rebind_pads"),
    (0x710095f464, "rebind_menu_pads"),
    (0x7100b22cc0, "prompt_number"),
    (0x7100b22ee0, "action_mask"),
    (0x7100b31b60, "control_type"),
    (0x7100c0f960, "text_symbol"),
    (0x710070a740, "screen_docked"),
    (0x710070a760, "screen_handheld"),
    (0x7100d01380, "gfx_setup"),
    (0x7100cba90c, "camera_perspective"),
    (0x7100cba97c, "camera_fov"),
    (0x7100c0ef04, "ui_element"),
    (0x7100d02d70, "screen_w"),
    (0x7100a6f5a0, "aim_pos"),
    (0x7100d02d90, "target_w"),
    (0x7100d04414, "clip_cmd"),
    (0x7100d07610, "ui_ortho"),
    (0x7100c025a4, "capture_quad"),
    (0x7100c00b98, "gauss_quad"),
    (0x7100c1656c, "ui_pos"),
    (0x7100bfcf70, "ui_w"),
    (0x7100bfcf80, "ui_h"),
    (0x7100d02db0, "target_h"),
    (0x7100bd563c, "model_lod"),
    (0x7100cb9440, "cam_upload"),
    (0x7100c0f6d0, "ui_file"),
    (0x7100aa4c64, "tabs_ctor"),
    (0x7100aa4de4, "tabs_dtor"),
    (0x7100aa5718, "tabs_select"),
    (0x7100a32390, "options_list"),
];

/// [witchtime] aspect ratios: a sprite in the UI's screen mode (+0x4c = 1: the dims, 16 x 9 or 100 x 100 in their layouts) is as
/// large as the screen, 1280.0 and 720.0, immediates, in these functions (0x7100c15ae4, 0x7100c180xx, 0x7100c190fc,
/// 0x7100c19590 ...). Each load (pc, register) gets the UI's size from the game library instead (game_shim_eh.c
/// wt_ui_w_bits, wt_ui_h_bits), checked against the expected statement so another binary keeps its own.
pub const UI_SIZE_SITES: &[(i64, u32)] = &[
    (0x7100c15b78, 9),
    (0x7100c15bd8, 8),
    (0x7100c1818c, 8),
    (0x7100c181dc, 8),
    (0x7100c19108, 8),
    (0x7100c19110, 8),
    (0x7100c19250, 8),
    (0x7100c19270, 8),
    (0x7100c19330, 8),
    (0x7100c19350, 8),
    (0x7100c19688, 9),
    (0x7100c19694, 9),
    (0x7100c19d18, 8),
    (0x7100c19d30, 8),
    (0x7100c19df4, 8),
    (0x7100c19e0c, 8),
    (0x7100c19ea4, 10),
    (0x7100c19f00, 10),
    (0x7100c19f64, 10),
    (0x7100c19fd8, 8),
    (0x7100c1a06c, 10),
    (0x7100c1a0e8, 10),
    (0x7100c1a108, 8),
    (0x7100c1a1a4, 8),
    (0x7100c1a610, 10),
    (0x7100c1a628, 10),
    (0x7100c1a6c8, 10),
    (0x7100c1a6ec, 10),
    (0x7100c1a7d4, 10),
    (0x7100c1a7f4, 8),
    (0x7100c1a808, 8),
    (0x7100c1a8f4, 8),
];

/// [witchtime] aspect ratios: markers kept on screen (0x71009a81f4, 0x71009b0444) place themselves at 0..1 of the screen times
/// its size, clamped, which is a position from the UI's left edge. Their position (pc; x and y registers) gets the UI's
/// left and top edge (game_shim_eh.c wt_ui_mark) just before it is stored; the operand names the statement expected.
pub const UI_MARK_SITES: &[(i64, u32, u32, &str)] = &[(0x71009a83e8, 1, 0, "&c->v[1]"), (0x71009b05fc, 8, 0, "&c->v[8]")];

/// games/bayonetta3/runtime/options_row.c OPTX_BASE: the page after main's image
pub const OPTX_PAGE: i64 = 0x7105a00000;

/// [witchtime] the PC settings rows of the Options screen: instruction patches.
pub fn options_row_patches(im: &mut Image) -> Result<(), String> {
    if !im.b3 {
        return Ok(()); // another program: these addresses are Bayonetta 3's
    }
    fn adrp(rd: u32, pc: i64, target: i64) -> u32 {
        let imm = (((target >> 12) - (pc >> 12)) & 0x1fffff) as u32;
        0x90000000 | (imm & 3) << 29 | (imm >> 2) << 5 | rd
    }
    fn add(rd: u32, imm: u32) -> u32 {
        0x91000000 | imm << 10 | rd << 5 | rd
    }
    fn movz_w(rd: u32, imm: u32) -> u32 {
        0x52800000 | imm << 5 | rd
    }
    fn ldr_w(rt: u32, rn: u32, off: u32) -> u32 {
        0xb9400000 | (off / 4) << 10 | rn << 5 | rt
    }
    let mut want: Vec<(i64, (u32, u32))> = Vec::new();
    let put = |want: &mut Vec<(i64, (u32, u32))>, a: i64, v: (u32, u32)| {
        if let Some(e) = want.iter_mut().find(|e| e.0 == a) {
            e.1 = v;
        } else {
            want.push((a, v));
        }
    };
    for (a, r) in [
        (0x7100a30db0, 9),
        (0x7100a31808, 9),
        (0x7100a31890, 9),
        (0x7100a319fc, 9),
        (0x7100a31b48, 9),
        (0x7100a31bd8, 9),
        (0x7100a31d10, 9),
        (0x7100a31e1c, 9),
        (0x7100a31f08, 9),
        (0x7100a320dc, 9),
        (0x7100a321e0, 9),
        (0x7100a322fc, 9),
        (0x7100a32438, 28),
    ] {
        put(&mut want, a - 4, (adrp(r, a - 4, 0x7101851000), adrp(r, a - 4, OPTX_PAGE)));
        put(&mut want, a, (add(r, 0x1bc), add(r, 0)));
    }
    for (a, r) in [
        (0x7100a30dc0, 10),
        (0x7100a318b8, 10),
        (0x7100a31a0c, 10),
        (0x7100a31b58, 10),
        (0x7100a31be8, 10),
        (0x7100a31d20, 10),
        (0x7100a31e44, 10),
        (0x7100a31f10, 23),
        (0x7100a3245c, 24),
    ] {
        put(&mut want, a, (adrp(r, a, 0x7101c2b000), adrp(r, a, OPTX_PAGE)));
        put(&mut want, a + 4, (add(r, 0x1a8), add(r, 0x100)));
    }
    put(&mut want, 0x7100a31fe8, (movz_w(21, 7), ldr_w(21, 20, 0x28bc)));
    put(&mut want, 0x7100a32430, (movz_w(20, 7), adrp(28, 0x7100a32430, OPTX_PAGE)));
    let old434 = want.iter().find(|e| e.0 == 0x7100a32434).unwrap().1 .0;
    put(&mut want, 0x7100a32434, (old434, ldr_w(20, 28, 0xffc)));
    let old438 = want.iter().find(|e| e.0 == 0x7100a32438).unwrap().1 .0;
    put(&mut want, 0x7100a32438, (old438, add(28, 0)));
    for (a, (old, new)) in want {
        let have = im.raw_word(a);
        if have != old {
            return Err(format!("options row patch {:x}: the binary has {:08x}, expected {:08x}", a, have, old));
        }
        im.patches.insert(a, new);
    }
    im.fps_counters = counters();
    Ok(())
}

/// lifter/fps_counters.txt: the store address of every site of main whose add counts the game time due
/// (fps_ci / fps_cf / fps_fs). Taken with main's instruction patches (eh::options_row_patches): a stand-in (`lift
/// --no-patches`) has none
pub fn counters() -> std::collections::HashSet<i64> {
    include_str!("../lifter/fps_counters.txt")
        .lines()
        .filter_map(|l| l.split_whitespace().next())
        .filter(|w| !w.starts_with('#'))
        .map(|w| i64::from_str_radix(w, 16).expect("fps_counters.txt: a hex store address"))
        .collect()
}
