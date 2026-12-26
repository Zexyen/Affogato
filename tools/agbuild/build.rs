use std::path::{Path, PathBuf};
use std::{env, fs};

/// the game this build is for: games/<slug> of the project that depends on Affogato (this checkout is then its affogato/
/// folder, beside its games/), else Affogato's own stand-in. launcher/CMakeLists.txt and tests/run.sh find it the same way
fn game_dir(ag: &Path) -> PathBuf {
    let games = ag.join("../games");
    if ag.file_name().is_some_and(|n| n == "affogato") && games.is_dir() {
        println!("cargo:rerun-if-changed={}", games.display());
        let found: Vec<PathBuf> = fs::read_dir(&games).unwrap().flatten().map(|e| e.path()).filter(|p| p.join("runtime/project.h").is_file()).collect();
        assert!(found.len() == 1, "{}: one folder with a runtime/project.h is needed, found {:?}", games.display(), found);
        return found[0].canonicalize().unwrap();
    }
    ag.join("games/standin")
}

/// crate::game_hooks: what a game's agbuild/mod.rs may have, and what stands in for it when it does not
fn game_hooks(rs: &str) -> String {
    const HOOKS: [(&str, &str, &str); 11] = [
        // the game's own changes to the lifted C files (build/gen_eh) of its main, after the lift
        ("pub fn post_lift(", "post_lift", "pub fn post_lift(_: &std::path::Path, _: &mut dyn FnMut(String)) -> Result<(), String> { Ok(()) }"),
        // `agbuild <word> ...` that Affogato does not know: None when it is not the game's either
        ("pub fn command(", "command", "pub fn command(_: &[String], _: &std::path::Path) -> Option<Result<(), String>> { None }"),
        // setup's steps after link that only the game has (setup::GameStep), for example a second program of the application
        ("pub const STEPS:", "STEPS", "pub const STEPS: &[crate::setup::GameStep] = &[];"),
        // more checks of an NSP/XCI or .nup dump at the verify step: its warnings
        ("pub fn verify_package(", "verify_package", "pub fn verify_package(_: &crate::setup::Ctx) -> Result<Vec<String>, crate::setup::Fail> { Ok(Vec::new()) }"),
        // `agbuild textures`: the pieces of the RomFS to look for BNTX textures in (file, offset, size), and one as read, unpacked
        ("pub fn texture_pieces(", "texture_pieces", "pub use crate::textures::romfs_files as texture_pieces;"),
        ("pub fn texture_unpack(", "texture_unpack", "pub fn texture_unpack(raw: Vec<u8>) -> Vec<u8> { raw }"),
        // `agbuild textures` for a game whose textures are not in BNTX files (textures.rs): its arguments and the project
        ("pub fn textures(", "textures", "pub use crate::textures::main as textures;"),
        // the game's own edits of one lifted function's statements (address, C statement), before its file is written: returns how
        // many of its GUARDS it applied, the edits whose absence the lift warns of
        ("pub fn edit_function(", "edit_function", "pub fn edit_function(_: &crate::lifter::Image, _: i64, _: &mut [(i64, String)]) -> usize { 0 }"),
        ("pub const GUARDS:", "GUARDS", "pub const GUARDS: usize = 0;"),
        // Android, where main runs in place: how one of those edits is done there (function, address, the statement before and
        // after); None: a statement taken out, or a form this function does not know, which stops the build
        ("pub fn native_edit(", "native_edit", "pub fn native_edit(_: i64, _: i64, _: &str, _: &str) -> Option<crate::lifter::eh::NativeEdit> { None }"),
        // more compiler arguments for the runtime's C files; an -I folder is below the game's runtime/
        ("pub const RUNTIME_FLAGS:", "RUNTIME_FLAGS", "pub const RUNTIME_FLAGS: &[&str] = &[];"),
    ];
    let one = |&(has, name, or): &(&str, &str, &str)| if rs.contains(has) { format!("    pub use crate::game::{};\n", name) } else { format!("    {}\n", or) };
    format!("mod game_hooks {{\n{}}}\n", HOOKS.iter().map(one).collect::<String>())
}

fn main() {
    let ag = Path::new(&env::var("CARGO_MANIFEST_DIR").unwrap()).join("../..").canonicalize().unwrap();
    let game = game_dir(&ag);
    let plain = |p: &Path| p.to_str().unwrap().trim_start_matches(r"\\?\").replace('\\', "/"); // Windows' canonical spelling
    let out = Path::new(&env::var("OUT_DIR").unwrap()).join("game.rs");
    let rs = game.join("agbuild/mod.rs");
    println!("cargo:rerun-if-changed={}", rs.display());
    fs::write(out, format!("#[path = {:?}]\nmod game;\n{}", plain(&rs), game_hooks(&fs::read_to_string(&rs).unwrap()))).unwrap();
    println!("cargo:rustc-env=AG_GAME_DIR={}", plain(&game));
    // the project's names (games/<slug>/runtime/project.h) as env!("PROJECT_NAME") and so on
    let h = game.join("runtime/project.h");
    println!("cargo:rerun-if-changed={}", h.display());
    let text = fs::read_to_string(&h).unwrap();
    let name = |k: &str| text.lines().find_map(|l| l.strip_prefix(&format!("#define {} \"", k))?.split('"').next());
    for k in ["PROJECT_NAME", "PROJECT_SLUG", "PROJECT_ENV"] {
        println!("cargo:rustc-env={}={}", k, name(k).unwrap_or_else(|| panic!("{}: no {}", h.display(), k)));
    }
    // runtime/project_names.h has the same default
    let program = name("PROJECT_PROGRAM").map_or_else(|| format!("{}-game", name("PROJECT_SLUG").unwrap()), str::to_string);
    println!("cargo:rustc-env=PROJECT_PROGRAM={}", program);
    println!("cargo:rustc-env=PROJECT_PACK_EXT={}", name("PROJECT_PACK_EXT").unwrap_or("wtx"));

    // `agbuild textures` converts with the runtime's own decoder and BC7 encoder, so the pack holds the blocks the game would make.
    println!("cargo:rerun-if-changed=../../runtime/tex_decode.c");
    println!("cargo:rerun-if-changed=../../runtime/tex_decode.h");
    println!("cargo:rerun-if-changed=src/tex_shim.c");
    cc::Build::new().file("../../runtime/tex_decode.c").file("src/tex_shim.c").include("../../runtime").opt_level(3).warnings(false).compile("texdec");
    if env::var("CARGO_CFG_TARGET_OS").as_deref() == Ok("linux") {
        println!("cargo:rustc-link-lib=stdc++"); // intel_tex_2's Linux archive refers to the C++ unwinder
    }
}
