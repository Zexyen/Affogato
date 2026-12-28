//! The `link` step: build/game.so (Windows: game.dll, macOS: game.dylib) from the lifted objects and the player's own tables, beside the
//! runtime (libaffogato.so, affogato-game, libag_glslang.so; Windows: affogato-game.exe, ag_glslang.dll; macOS:
//! libaffogato.dylib, affogato-game, libag_glslang.dylib).
//!
//! The runtime holds nothing from the dump: the few values it needs from it (runtime/split) are data in game.so
//! (runtime/ag_tables.c, with gen/sdkdata.c and gen/sdklift_gen.c). So a release ships the runtime prebuilt (prebuilt/,
//! made by `agbuild runtime` in CI) and the player's PC only compiles the tables and links game.so, with no system
//! headers or libraries (runtime/freestanding). A checkout without prebuilt/, or whose runtime sources changed since,
//! builds the runtime here, against the system's SDL3, FFmpeg, glslang and GL.
//!
//! Windows: the runtime is one program, affogato-game.exe, importing game.dll's
//! tables (GAME_EXPORTS) through an import library made from game.def. game.dll imports nothing from it: the calls back
//! into the runtime go through the pointers game_bind hands over (game_shim.c). It is linked without the C runtime's
//! start-up code and imports the few C functions it calls from the UCRT, which every Windows 10 and 11 has, through
//! mingw-w64's libucrtbase.a (shipped in prebuilt/). So the player's PC needs only clang and lld there too, and builds
//! the runtime itself only in a checkout (with llvm-mingw, SDL3, the Vulkan headers and glslang).
//!
//! macOS: Linux's split with Mach-O's means. A library there names the library each of its symbols comes from, which
//! neither side can do for the other, so both are linked with `-undefined dynamic_lookup`: the symbols are looked up
//! among everything loaded when the game starts. libaffogato.dylib names game.dylib as a library it needs (a stand-in of
//! that name at link time), so loading the runtime loads the game beside it. Apple's linker refuses a library without
//! libSystem, so game.dylib links against it, which needs the macOS SDK (the Command Line Tools) on the player's Mac.

use crate::compile::{run, tail};
use crate::target::{Target, GAME, GAME_EXE, GAME_EXE_PREBUILT};
use serde_json::{json, Value};
use sha2::{Digest, Sha256};
use std::fs;
use std::path::{Path, PathBuf};
use std::process::Command;
use std::sync::atomic::{AtomicUsize, Ordering};
use std::sync::Mutex;
use std::time::Instant;

/// the runtime's sources, without the player's tables; on Linux also the POSIX platform layer (POSIX_SOURCES)
const HOST_SOURCES: &[&str] = &[
    "hostrt.c",
    "boot.c",
    "nnsdk.c",
    "libcxx.c",
    "os_threads.c",
    "nvn_stub.c",
    "nvn_gl.c",
    "nvn_vk.c",
    "nvn_reflex.c",
    "mx_translate.c",
    "tex_decode.c",
    "tex_pack.c",
    "nnfs.c",
    "clib.c",
    "nntime.c",
    "nnhid.c",
    "nnpad_sdl.c",
    "nnpad_renhdrum.c",
    "display.c",
    "nnpl.c",
    "nnfontll.c",
    "nnmovie.c",
    "nnmisc.c",
    "nnaudio.c",
    "plat_audio_sdl.c", // Linux/macOS: the only sound path; Windows: fallback when waveOutOpen fails (issue 182)
    "nnmovie_mf.c",
    "nniostream.c",
    "nncxxrt.c",
    "nncxxlib.c",
    "nnlibc2.c",
    "sdklift_rt.c",
    "nnsdk2.c",
    "nnnet.c",
    "mp_net.c",
    "nnfsdir.c",
    "nnunwind.c",
    "nvn_sdk.c",
    "nvn_c4.c",
    "nvn_c5.c",
    "gfx_options.c",
    "hitch.c",
    "r2_imports.c",
    "b3_imports.c",
    "watch.c",
    "gamedll.c",
    "native.c", // Android: main's own code in place
    "game_tbl.c", // Android: the game's table file
    "pcmenu.c",
];
const POSIX_SOURCES: &[&str] = &["plat_posix.c"];
/// the player's tables, compiled on their PC into game.so: the dump's sdk data, the lifted sdk code, and the values
/// the runtime reads (runtime/split)
pub const TABLE_SOURCES: &[&str] = &["gen/sdkdata.c", "gen/sdklift_gen.c", "ag_tables.c"];
/// SDL3, OpenGL and FFmpeg (movies): the system's, or in CI the ones a release ships beside the runtime
const LIBS: &[&str] = &[
    "-lSDL3",
    "-lGL",
    "-ldl",
    "-lpthread",
    "-lm",
    "-lavformat",
    "-lavcodec",
    "-lswscale",
    "-lswresample",
    "-lavutil",
];
/// Android: SDL3, FFmpeg (built with the NDK in CI) and bionic; no OpenGL (the GL back end's functions are all null there,
/// plat.h wglGetProcAddress), no libpthread (in libc)
const ANDROID_LIBS: &[&str] = &["-lSDL3", "-ldl", "-lm", "-llog", "-landroid", "-lavformat", "-lavcodec", "-lswscale", "-lswresample", "-lavutil"];
/// clang's compiler-rt builtins for AArch64 Android, shipped with the runtime: the player's bundled clang has none for
/// that target, and game.so links no C library (`builtins` below)
const ANDROID_BUILTINS: &str = "libclang_rt.builtins-aarch64-android.a";
/// the NDK's stand-ins for bionic (symbol tables only), shipped with the runtime: game.so names them as its needs, so that
/// Android's linker, which resolves every symbol when the app loads game.so, finds its C functions
const ANDROID_LIBC_STUBS: &[&str] = &["libc.so", "libm.so", "libdl.so"];
/// macOS: SDL3 and FFmpeg (Homebrew's), and the system's OpenGL framework for the GL names nvn_gl.c refers to
const MAC_LIBS: &[&str] = &[
    "-lSDL3",
    "-framework",
    "OpenGL",
    "-framework",
    "Foundation", // NSProcessInfo, through the Objective-C runtime (display.c no_app_nap)
    "-lobjc",
    "-lavformat",
    "-lavcodec",
    "-lswscale",
    "-lswresample",
    "-lavutil",
];
/// Windows: SDL3, FFmpeg (movies), and the system's libraries (Media Foundation for the
/// album's clips, waveOut)
const WIN_LIBS: &[&str] = &[
    "-lSDL3",
    "-lavformat",
    "-lavcodec",
    "-lswscale",
    "-lswresample",
    "-lavutil",
    "-luser32",
    "-lgdi32",
    "-lwinmm",
    "-lmfplat",
    "-lmfreadwrite",
    "-lmfuuid",
    "-lole32",
    "-lshlwapi",
    "-lopengl32",
    "-lws2_32",
    "-ladvapi32",
    "-luuid",
];
/// the shader compiler shim's glslang: the system's shared libraries; AGBUILD_GLSLANG_LIBS replaces it (CI: a static glslang)
const GLSLANG_LIBS: &str = "-lglslang -lglslang-default-resource-limits";
/// what game.dll exports to affogato-game.exe (runtime/split, gen/sdkdata.c, gen/sdklift_gen.c, game_shim_eh.c): the
/// functions, then the data. A name the runtime uses and this list lacks fails the runtime's link (CI), not the player's.
const GAME_EXPORTS: (&[&str], &[&str]) = (
    &["game_bind", "game_eh_bind"],
    &[
        "game_mod_count",
        "game_mod_keys",
        "game_mod_default",
        "game_mod_on",
        "game_mod_names",
        "game_mod_patched",
        "sdk_data",
        "sdk_data_count",
        "sdk_fns",
        "sdk_fn_count",
        "sdk_host_names",
        "sdk_host_name_count",
        "ag_layout_FILE_IMAGE",
        "ag_layout_IMAGE_SIZE",
        "ag_layout_GUEST_RO_END",
        "ag_layout_RELA",
        "ag_layout_RELASZ",
        "ag_layout_JMPREL",
        "ag_layout_PLTRELSZ",
        "ag_layout_MAIN_SYMTAB",
        "ag_layout_MAIN_STRTAB",
        "ag_layout_INIT_ARRAY_OFF",
        "ag_layout_INIT_ARRAY_SIZE",
        "ag_layout_DT_INIT_OFF",
        "ag_layout_SDK_IMAGE_SPAN",
        "ag_layout_NNINIT_STARTUP_OFF",
        "ag_layout_NN_MAIN_OFF",
        "ag_layout_GAME_ALIGNED_ALLOC_OFF",
        "ag_layout_GAME_FREE_OFF",
        "ag_layout_GAME_OPDELETE_OFF",
        "ag_sdka_chip_descriptor",
        "ag_sdka_format_count",
        "ag_sdka_format_table",
        "ag_sdka_nvnTextureBuilderGetRawStorageClass",
        "ag_sdka_nvnTextureBuilderGetSparseTileLayout",
        "ag_sdka_nvnTextureBuilderGetStorageAlignment",
        "ag_sdka_nvnTextureBuilderGetStorageClass",
        "ag_sdka_nvnTextureBuilderGetStorageSize",
        "ag_sdka_nvnTextureGetRawStorageClass",
        "ag_sdka_nvnTextureGetSparseTileLayout",
        "ag_sdka_nvnTextureGetStorageClass",
        "ag_sdka_nvnTextureGetStorageSize",
        "ag_sdka_texture_layout",
        "ag_sdka_vt_hal_gm200",
        "ag_sdka_vt_nvgpu_device",
        "ag_nvn_devinfo_count",
        "ag_nvn_devinfo_sdk",
        // runtime/game_shim_eh.h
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
    ],
);
/// the UCRT's import library (mingw-w64's), which game.dll links against on the player's PC
const UCRT_IMPLIB: &str = "libucrtbase.a";
/// what `agbuild runtime` makes (with the libraries it was linked against copied beside it beforehand); the .o and .a
/// files are inputs of the player's link, not copied into build/
fn runtime_files(t: Target) -> &'static [&'static str] {
    match t {
        Target::Linux => &["libaffogato.so", GAME, "libag_glslang.so", "game_shim_eh.o"],
        Target::Windows => &[GAME_EXE_PREBUILT, "ag_glslang.dll", "game_shim_eh.o", UCRT_IMPLIB],
        Target::MacOS => &["libaffogato.dylib", GAME, "libag_glslang.dylib", "game_shim_eh.o"],
        Target::Android => &["libaffogato.so", "libag_glslang.so", "libgame.so", "game_shim_eh.o", ANDROID_BUILTINS, "libc.so", "libm.so", "libdl.so"],
    }
}
pub const PREBUILT: &str = "prebuilt";
/// where a release ships the prebuilt runtime: prebuilt/ for this system, prebuilt-android/ for the Android build the
/// player's PC links game.so for
pub fn prebuilt_dir(repo: &Path, t: Target) -> PathBuf {
    repo.join(if t == Target::host() { PREBUILT.to_string() } else { format!("{}-{}", PREBUILT, t.name()) })
}

fn s(p: &Path) -> String {
    p.to_string_lossy().into_owned()
}

fn strs(v: &[&str]) -> Vec<String> {
    v.iter().map(|x| x.to_string()).collect()
}

/// clang flags for code compiled on the player's PC: no system headers, runtime/freestanding instead
pub fn freestanding(repo: &Path) -> Vec<String> {
    vec!["-nostdlibinc".into(), "-isystem".into(), s(&crate::layout::shared(repo).join("runtime").join("freestanding"))]
}

/// the player's tables' flags after the target's, without the header folders (check-freestanding uses them too)
pub fn table_flags(t: Target) -> Vec<String> {
    let mut flags = strs(&["-O1", "-g", "-Wno-everything", "-fno-strict-aliasing"]);
    flags.extend(t.cpu());
    if !t.windows() {
        flags.extend(strs(&["-fPIC", "-D__declspec(x)="]));
    }
    flags
}

/// what the runtime is built from: runtime/ except its generated gen/, the game's runtime/ and its sdklift_install.txt (sorted)
pub fn source_files(repo: &Path) -> Vec<String> {
    fn walk(dir: &Path, rel: &str, out: &mut Vec<String>) {
        let Ok(rd) = fs::read_dir(dir) else { return };
        for e in rd.flatten() {
            let name = e.file_name().to_string_lossy().into_owned();
            let r = format!("{}/{}", rel, name);
            let p = e.path();
            if p.is_dir() {
                if !r.ends_with("runtime/gen") {
                    walk(&p, &r, out);
                }
            } else if p.is_file() {
                out.push(r);
            }
        }
    }
    let mut files = Vec::new();
    walk(&crate::layout::shared(repo).join("runtime"), &format!("{}runtime", crate::layout::shared_rel(repo)), &mut files);
    let game = format!("games/{}", crate::game::NAME);
    walk(&repo.join(&game).join("runtime"), &format!("{}/runtime", game), &mut files);
    files.push(format!("{}/lifter/sdklift_install.txt", game));
    files.sort();
    files
}

/// sha256 of these files (repo-relative, sorted); a missing one hashes as empty
pub fn files_hash(repo: &Path, files: &[String]) -> String {
    let mut h = Sha256::new();
    for r in files {
        h.update(r.as_bytes());
        h.update([0]);
        h.update(Sha256::digest(fs::read(repo.join(r)).unwrap_or_default()));
    }
    crate::util::hex(&h.finalize())
}

pub fn sources_hash(repo: &Path) -> String {
    files_hash(repo, &source_files(repo))
}

struct Clang<'a> {
    path: &'a str,
    t: Target,
    env: &'a (dyn Fn(&mut Command) + Sync),
}

impl Clang<'_> {
    fn run(&self, args: &[String]) -> (Option<i32>, String, f64) {
        let mut c = Command::new(self.path);
        (self.env)(&mut c);
        c.args(self.t.clang_flags());
        c.args(args);
        run(&mut c, None)
    }

    /// `-c src -o obj` for each (src, obj) on default_jobs threads: the failures (name, output), in order
    fn compile_all(&self, jobs: &[(PathBuf, PathBuf)], flags: &[String]) -> Vec<(String, String)> {
        let failed = Mutex::new(Vec::new());
        let next = AtomicUsize::new(0);
        std::thread::scope(|sc| {
            for _ in 0..crate::util::default_jobs() {
                sc.spawn(|| loop {
                    let i = next.fetch_add(1, Ordering::SeqCst);
                    let Some((src, obj)) = jobs.get(i) else { break };
                    let mut a = vec!["-c".to_string()];
                    a.extend(flags.iter().cloned());
                    a.extend([s(src), "-o".into(), s(obj)]);
                    let (code, out, _) = self.run(&a);
                    if code != Some(0) {
                        failed.lock().unwrap().push((i, src.file_name().unwrap().to_string_lossy().into_owned(), out));
                    }
                });
            }
        });
        let mut failed = failed.into_inner().unwrap();
        failed.sort_by_key(|f| f.0);
        failed.into_iter().map(|(_, n, o)| (n, o)).collect()
    }

    /// the compiler's own helper routines (128-bit division, conversions; on Windows the stack probe) for game.so, which
    /// links no C library: clang's compiler-rt builtins, else the libgcc.a it finds; None when it has neither
    fn builtins(&self) -> Option<String> {
        for args in [&["--rtlib=compiler-rt", "-print-libgcc-file-name"][..], &["-print-libgcc-file-name"][..]] {
            let (code, out, _) = self.run(&strs(args));
            let p = out.trim();
            if code == Some(0) && Path::new(p).is_absolute() && Path::new(p).is_file() {
                return Some(p.to_string());
            }
        }
        None
    }
}

/// Builds the runtime into `out` (objects in `objdir`): libaffogato.so (the whole host runtime, needing game.so),
/// affogato-game (a program that runs it), libag_glslang.so and game_shim_eh.o (linked into game.so later).
/// Windows: affogato-game.exe (the whole host runtime, importing game.dll's tables), ag_glslang.dll, game_shim_eh.o
/// and the UCRT import library game.dll links against. `install_inc` holds sdklift_install.h.
pub fn build_runtime(
    repo: &Path,
    clang: &str,
    t: Target,
    env: &(dyn Fn(&mut Command) + Sync),
    out: &Path,
    objdir: &Path,
    install_inc: &Path,
    portable: bool,
    log: &mut dyn FnMut(String),
) -> Result<(), String> {
    let cl = Clang { path: clang, t, env };
    let rt = crate::layout::shared(repo).join("runtime");
    let stub = objdir.join("stub");
    fs::create_dir_all(&stub).map_err(|e| e.to_string())?;
    fs::create_dir_all(out).map_err(|e| e.to_string())?;

    // 1. the host runtime, with runtime/split in place of the player's tables
    // Default stays -O1 for identical baseline behavior across platforms; local builds can opt in via AGBUILD_RT_OPT.
    let rt_opt = if portable {
        "O1".to_string()
    } else {
        std::env::var("AGBUILD_RT_OPT").unwrap_or_else(|_| "O1".into())
    };
    let (base_opt, hot_opt, use_native) = match rt_opt.as_str() {
        "O1" => ("-O1", "-O1", false),
        "O2" => ("-O2", "-O2", false),
        "O2-native" => ("-O2", "-O2", !portable && t == Target::host() && !t.android()),
        "O3" => ("-O2", "-O3", false),
        "O3-native" => ("-O2", "-O3", !portable && t == Target::host() && !t.android()),
        other => return Err(format!("unknown AGBUILD_RT_OPT={other} (expected O1, O2, O2-native, O3, O3-native)")),
    };
    let mut flags = Vec::new();
    if !t.windows() {
        flags.extend(["-I".to_string(), s(&rt.join("posix"))]);
    }
    if t.macos() {
        flags.extend(["-I".to_string(), s(&rt.join("macos"))]); // what glibc and Mesa have and macOS lacks (malloc.h, GL/gl.h)
    }
    flags.extend(strs(&["-g", "-Wno-everything", "-fno-strict-aliasing"]));
    if rt_opt != "O1" {
        flags.push("-ffp-contract=off".into());
    }
    flags.extend(t.cpu());
    if use_native {
        flags.push("-march=native".into());
    }
    flags.extend(t.lib_dirs());
    if t.windows() {
        flags.push("-gcodeview".into()); // debug information in a PDB beside the program (crash addresses -> source)
    }
    let game_rt = crate::layout::game(repo).join("runtime");
    // where this game's runtime spends its time (llvm-profgen, from perf samples of real play,
    // without the .__uniq suffixes, which depend on the checkout's folder); no other instructions are used for it. It goes
    // by line numbers, without checksums: after an edit clang uses the old counts on the wrong lines, which can only cost
    // speed, so record it again after larger changes to hot functions. Portable release prebuilts ignore external overrides.
    let prof_path = if portable {
        let p = game_rt.join("runtime.prof");
        p.is_file().then_some(p)
    } else {
        match std::env::var("AGBUILD_RT_PROF").ok().as_deref() {
            Some("0") => {
                log("runtime: sample PGO disabled (AGBUILD_RT_PROF=0)".into());
                None
            }
            Some(p) if !p.is_empty() => {
                let pb = PathBuf::from(p);
                if !pb.is_file() {
                    return Err(format!("runtime: AGBUILD_RT_PROF={} not found", p));
                }
                log(format!("runtime: sample PGO profile {} (AGBUILD_RT_PROF)", pb.display()));
                Some(pb)
            }
            _ => {
                let p = game_rt.join("runtime.prof");
                p.is_file().then_some(p)
            }
        }
    };
    if let Some(prof) = prof_path {
        flags.extend(["-fdebug-info-for-profiling".into(), format!("-fprofile-sample-use={}", s(&prof))]);
    }
    for d in [rt.join("split"), rt.clone(), game_rt.clone(), rt.join("gen_static"), install_inc.to_path_buf()] {
        flags.extend(["-I".into(), s(&d)]);
    }
    if t.android() {
        flags.push(format!("--embed-dir={}", s(&crate::layout::game(repo).join("lifter")))); // native.c: sdklift_roots.txt
    }
    flags.extend(crate::game_hooks::RUNTIME_FLAGS.iter().map(|f| f.strip_prefix("-I").map_or(f.to_string(), |d| format!("-I{}", s(&game_rt.join(d))))));
    flags.extend(strs(&[
        "-Dfn_table=(*game_fn_table_p)",
        "-Dfn_table_count=(*game_fn_table_count_p)",
        "-Ddyn_syms=(*game_dyn_syms_p)",
        "-Ddyn_sym_count=(*game_dyn_sym_count_p)",
    ]));
    // the release's name for the "version:" line of the game's log (gfx_options.c); the environment, so not in the sources' hash
    if let Ok(v) = std::env::var("AG_VERSION") {
        if !v.is_empty() && v.chars().all(|c| c.is_ascii_alphanumeric() || "._-".contains(c)) {
            flags.push(format!("-DAG_VERSION=\"{v}\""));
        }
    }
    if t.windows() {
        // mingw-w64 defaults to Windows 7; every thread-local must stay one (finding 100)
        flags.extend(strs(&["-D_WIN32_WINNT=0x0A00", "-Werror=unknown-attributes"]));
    } else {
        flags.extend(strs(&["-D_GNU_SOURCE", "-fPIC", "-D__declspec(x)=", "-D__stdcall=", "-D__cdecl="]));
    }
    flags.extend(strs(&[
        "-Werror=implicit-function-declaration",
        "-Werror=incompatible-function-pointer-types",
        "-Werror=int-conversion",
    ]));
    let t0 = Instant::now();
    let mut sources: Vec<&str> = HOST_SOURCES.iter().chain(if t.windows() { &[][..] } else { POSIX_SOURCES }).cloned().collect();
    if t.android() {
        sources.push("ag_main.c"); // SDL_main, called by the app's SDLActivity: the library is the program
        sources.push("posix/gl_android.c"); // the GL 1.1 functions the GL back end calls: no desktop GL there
    }
    let jobs: Vec<(PathBuf, PathBuf)> = sources
        .iter()
        .map(|n| (&rt, n))
        .chain(crate::game::RUNTIME_SOURCES.iter().map(|n| (&game_rt, n)))
        .map(|(d, n)| (d.join(n), objdir.join(format!("{}.obj", Path::new(n).file_stem().unwrap().to_string_lossy()))))
        .collect();
    const HOT_RT: &[&str] = &["nvn_vk.c", "nvn_gl.c", "hostrt.c", "nvn_stub.c", "mx_translate.c", "tex_decode.c"];
    let failed = if hot_opt == base_opt {
        let mut f = vec![base_opt.to_string()];
        f.extend(flags.iter().cloned());
        cl.compile_all(&jobs, &f)
    } else {
        let (hot, rest): (Vec<_>, Vec<_>) = jobs.iter().cloned().partition(|(src, _)| {
            src.file_name().and_then(|n| n.to_str()).is_some_and(|n| HOT_RT.contains(&n))
        });
        let mut f_hot = vec![hot_opt.to_string()];
        f_hot.extend(flags.iter().cloned());
        let mut f_rest = vec![base_opt.to_string()];
        f_rest.extend(flags.iter().cloned());
        let mut fail = cl.compile_all(&hot, &f_hot);
        fail.extend(cl.compile_all(&rest, &f_rest));
        fail
    };
    log(format!(
        "host: {} files compiled ({}) in {:.0}s, {} failed",
        jobs.len(),
        rt_opt,
        t0.elapsed().as_secs_f64(),
        failed.len()
    ));
    for (name, o) in &failed {
        log(format!("==== {}\n{}", name, tail(o, 2500)));
    }
    if !failed.is_empty() {
        return Err("the host runtime did not compile".into());
    }

    // 2. game.so's own part of the runtime: the calls back into the host, the landing-pad resume, host versions of
    // game functions (on Windows also game.dll's entry point: it is linked without the C runtime)
    let mut a = strs(&["-c", base_opt, "-w"]);
    if rt_opt != "O1" {
        a.push("-ffp-contract=off".into());
    }
    a.extend(t.cpu());
    if use_native {
        a.push("-march=native".into());
    }
    a.extend(if t.windows() {
        strs(&["-DAG_GAME_NOSTDLIB"])
    } else {
        strs(&["-fPIC", "-D__declspec(x)="])
    });
    a.extend(["-I".into(), s(&rt), s(&game_rt.join("game_shim_eh.c")), "-o".into(), s(&out.join("game_shim_eh.o"))]);
    let (code, o, _) = cl.run(&a);
    if code != Some(0) {
        log(tail(&o, 3000).to_string());
        return Err("game_shim_eh.c did not compile".into());
    }

    if t.windows() {
        return build_runtime_windows(repo, &cl, &jobs, out, objdir, log);
    }
    if t.macos() {
        return build_runtime_macos(repo, &cl, &jobs, out, &stub, log);
    }

    // 3. libaffogato.so, needing game.so (beside it, rpath $ORIGIN), linked against an empty one of that name: the
    // values from the dump are only looked up when the game starts
    let (code, o, _) = cl.run(&[
        "-shared".into(),
        "-nostdlib".into(),
        "-fuse-ld=lld".into(),
        "-x".into(),
        "c".into(),
        "/dev/null".into(),
        "-Xlinker".into(),
        "-soname=game.so".into(),
        "-o".into(),
        s(&stub.join("game.so")),
    ]);
    if code != Some(0) {
        log(tail(&o, 3000).to_string());
        return Err("the stand-in game.so did not link".into());
    }
    let host = out.join("libaffogato.so");
    let mut a = strs(&["-shared", "-fuse-ld=lld", "-g", "-Xlinker", "--no-dependent-libraries"]);
    a.extend(jobs.iter().map(|j| s(&j.1)));
    a.extend(["-Xlinker".into(), "--no-as-needed".into(), s(&stub.join("game.so"))]);
    a.extend(strs(&["-Xlinker", "-rpath=$ORIGIN", "-Xlinker", "-soname=libaffogato.so"]));
    a.push(format!("-L{}", s(out))); // the libraries shipped beside it (CI copies them there first; the NDK's clang ignores LIBRARY_PATH)
    a.extend(strs(if t.android() { ANDROID_LIBS } else { LIBS }));
    a.extend(["-o".into(), s(&host)]);
    let (code, o, _) = cl.run(&a);
    log(format!("libaffogato.so: link exit {}", code.unwrap_or(-1)));
    if code != Some(0) {
        log(tail(&o, 6000).to_string());
        return Err("libaffogato.so did not link".into());
    }

    if t.android() {
        // the app loads the library: no program. The builtins go to the player's PC, for game.so's link
        let b = cl.builtins().ok_or("the NDK's clang has no compiler-rt builtins for aarch64-linux-android")?;
        fs::copy(&b, out.join(ANDROID_BUILTINS)).map_err(|e| format!("{}: {}", b, e))?;
        for l in ANDROID_LIBC_STUBS {
            let (_, p, _) = cl.run(&[format!("-print-file-name={}", l)]);
            fs::copy(p.trim(), out.join(l)).map_err(|e| format!("{} ({}): {}", l, p.trim(), e))?;
        }
        // [witchtime] the app's own game library (game_tables.c): the overrides, storage for the tables the phone makes
        // of the dump, and the game's functions the overrides call, which run in place (native.c)
        let shim_c = fs::read_to_string(game_rt.join("game_shim_eh.c")).map_err(|e| e.to_string())?;
        let mut c = String::from("#include \"game_tables.c\"\n");
        let mut seen = std::collections::BTreeSet::new();
        for (i, _) in shim_c.match_indices("f_71") {
            let name: String = shim_c[i..].chars().take_while(|ch| ch.is_ascii_alphanumeric() || *ch == '_').collect();
            if seen.insert(name.clone()) {
                c += &format!("void {}(Ctx *c) {{ call_indirect(c, 0x{}ULL); }}\n", name, &name[2..]);
            }
        }
        let generic = objdir.join("game_generic.c");
        fs::write(&generic, c).map_err(|e| e.to_string())?;
        let mut a = strs(&["-c", "-O1", "-w", "-fPIC", "-D__declspec(x)="]);
        a.extend(t.cpu());
        a.extend(["-I".into(), s(&rt), "-I".into(), s(&game_rt), s(&generic), "-o".into(), s(&objdir.join("game_generic.o"))]);
        let (code, o, _) = cl.run(&a);
        if code != Some(0) {
            log(tail(&o, 3000).to_string());
            return Err("game_tables.c did not compile".into());
        }
        let mut a = strs(&["-shared", "-nostdlib", "-fuse-ld=lld", "-Xlinker", "-soname=game.so"]);
        a.extend([s(&out.join("game_shim_eh.o")), s(&objdir.join("game_generic.o")), format!("-L{}", s(out)), "-lc".into(), "-lm".into(), "-ldl".into(), b.clone(), "-o".into(), s(&out.join("libgame.so"))]);
        let (code, o, _) = cl.run(&a);
        log(format!("libgame.so: exit {}", code.unwrap_or(-1)));
        if code != Some(0) {
            log(tail(&o, 3000).to_string());
            return Err("libgame.so did not link".into());
        }
    } else {
        // 4. affogato-game: the same runtime as a program of its own (the launcher starts it when it cannot load the
        // library); what libaffogato.so needs from game.so is resolved when it runs
        let exe = out.join(GAME);
        let mut a = strs(&["-fuse-ld=lld", "-g"]);
        a.extend([s(&rt.join("ag_main.c")), s(&host)]);
        a.extend(strs(&["-Xlinker", "-rpath=$ORIGIN", "-Xlinker", "--allow-shlib-undefined", "-o"]));
        a.push(s(&exe));
        let (code, o, _) = cl.run(&a);
        log(format!("{GAME}: link exit {}", code.unwrap_or(-1)));
        if code != Some(0) {
            log(tail(&o, 3000).to_string());
            return Err(format!("{GAME} did not link"));
        }
    }

    // 5. the shader compiler shim; LoadLibraryA("ag_glslang.dll") opens it beside the program
    let so = out.join("libag_glslang.so");
    let glslang = std::env::var("AGBUILD_GLSLANG_LIBS").unwrap_or_else(|_| GLSLANG_LIBS.into());
    let mut a = strs(&["-shared", "-fPIC", "-O2", "-w", "-D_GNU_SOURCE", "-D__declspec(x)=", "-I"]);
    a.extend([s(&rt.join("posix")), "-I".into(), s(&rt), s(&rt.join("vk_glslang_shim.c"))]);
    a.extend(glslang.split_whitespace().map(String::from));
    if t.android() {
        a.push(s(&host)); // its InitOnceExecuteOnce: Android's linker does not show a library opened later what the app loaded
    }
    a.extend(["-o".into(), s(&so)]);
    let (code, o, _) = cl.run(&a);
    log(format!("libag_glslang.so: exit {}", code.unwrap_or(-1)));
    if code != Some(0) {
        log(tail(&o, 3000).to_string());
        return Err("libag_glslang.so did not build".into());
    }
    Ok(())
}

/// steps 3 to 5 of build_runtime for macOS (the module comment has the linking)
fn build_runtime_macos(repo: &Path, cl: &Clang, jobs: &[(PathBuf, PathBuf)], out: &Path, stub: &Path, log: &mut dyn FnMut(String)) -> Result<(), String> {
    let rt = crate::layout::shared(repo).join("runtime");
    let name = |n: &str| ["-Xlinker".to_string(), "-install_name".into(), "-Xlinker".into(), format!("@rpath/{}", n)];
    let beside = strs(&["-Xlinker", "-rpath", "-Xlinker", "@loader_path"]);
    let lookup = strs(&["-Xlinker", "-undefined", "-Xlinker", "dynamic_lookup"]);

    // 3. libaffogato.dylib, needing game.dylib (beside it), linked against an empty one of that name
    let stand_in = stub.join("game.dylib");
    let mut a = strs(&["-shared", "-x", "c", "/dev/null"]);
    a.extend(name("game.dylib"));
    a.extend(["-o".into(), s(&stand_in)]);
    let (code, o, _) = cl.run(&a);
    if code != Some(0) {
        log(tail(&o, 3000).to_string());
        return Err("the stand-in game.dylib did not link".into());
    }
    let host = out.join("libaffogato.dylib");
    let mut a = strs(&["-shared", "-g"]);
    a.extend(jobs.iter().map(|j| s(&j.1)));
    a.extend(lookup.iter().cloned());
    a.extend(["-Xlinker".into(), "-needed_library".into(), "-Xlinker".into(), s(&stand_in)]);
    a.extend(beside.iter().cloned());
    a.extend(name("libaffogato.dylib"));
    a.extend(cl.t.lib_dirs());
    a.extend(strs(MAC_LIBS));
    a.extend(["-o".into(), s(&host)]);
    let (code, o, _) = cl.run(&a);
    log(format!("libaffogato.dylib: link exit {}", code.unwrap_or(-1)));
    if code != Some(0) {
        log(tail(&o, 6000).to_string());
        return Err("libaffogato.dylib did not link".into());
    }

    // 4. affogato-game: the same runtime as a program of its own
    let exe = out.join(GAME);
    let mut a = strs(&["-g"]);
    a.extend([s(&rt.join("ag_main.c")), s(&host)]);
    a.extend(beside.iter().cloned());
    a.extend(["-o".into(), s(&exe)]);
    let (code, o, _) = cl.run(&a);
    log(format!("{GAME}: link exit {}", code.unwrap_or(-1)));
    if code != Some(0) {
        log(tail(&o, 3000).to_string());
        return Err(format!("{GAME} did not link"));
    }

    // 5. the shader compiler shim; LoadLibraryA("ag_glslang.dll") opens it beside the program
    let so = out.join("libag_glslang.dylib");
    let glslang = std::env::var("AGBUILD_GLSLANG_LIBS").unwrap_or_else(|_| GLSLANG_LIBS.into());
    let mut a = strs(&["-shared", "-fPIC", "-O2", "-w", "-D__declspec(x)=", "-I"]);
    a.extend([s(&rt.join("posix")), "-I".into(), s(&rt.join("macos")), "-I".into(), s(&rt)]);
    a.extend(cl.t.lib_dirs());
    a.push(s(&rt.join("vk_glslang_shim.c")));
    a.extend(glslang.split_whitespace().map(String::from));
    a.extend(strs(&["-lSPIRV-Tools-opt", "-lSPIRV-Tools"])); // the optimizer the shim runs there (vk_glslang_shim.c)
    a.extend(lookup.iter().cloned()); // InitOnceExecuteOnce is the runtime's (plat_posix.c)
    a.extend(name("libag_glslang.dylib"));
    a.extend(["-o".into(), s(&so)]);
    let (code, o, _) = cl.run(&a);
    log(format!("libag_glslang.dylib: exit {}", code.unwrap_or(-1)));
    if code != Some(0) {
        log(tail(&o, 3000).to_string());
        return Err("libag_glslang.dylib did not build".into());
    }
    Ok(())
}

/// game.def: game.dll's exports (GAME_EXPORTS)
fn game_def() -> String {
    let mut d = String::from("LIBRARY game.dll\nEXPORTS\n");
    for f in GAME_EXPORTS.0 {
        d += &format!("    {}\n", f);
    }
    for v in GAME_EXPORTS.1.iter().chain(crate::game::EXPORTS) {
        d += &format!("    {} DATA\n", v);
    }
    d
}

/// steps 3 to 5 of build_runtime for Windows
fn build_runtime_windows(repo: &Path, cl: &Clang, jobs: &[(PathBuf, PathBuf)], out: &Path, objdir: &Path, log: &mut dyn FnMut(String)) -> Result<(), String> {
    let rt = crate::layout::shared(repo).join("runtime");
    // 3. game.dll's import library, from game.def (llvm-dlltool beside clang): the program imports its tables
    let def = objdir.join("game.def");
    fs::write(&def, game_def()).map_err(|e| e.to_string())?;
    let implib = objdir.join("libgame.dll.a");
    let dlltool = Path::new(cl.path).with_file_name(crate::target::exe("llvm-dlltool"));
    let mut c = Command::new(&dlltool);
    c.args(["-m", "i386:x86-64", "-D", "game.dll", "-d"]).arg(&def).arg("-l").arg(&implib);
    let (code, o, _) = run(&mut c, None);
    if code != Some(0) {
        log(tail(&o, 3000).to_string());
        return Err(format!("{} could not make game.dll's import library", dlltool.display()));
    }

    // 4. affogato-game.exe: the whole runtime, with its debug information in a PDB and a fixed base (crash addresses
    // as the logs print them), and its manifest (runtime/win32: UTF-8 as
    // its code page, for paths with any letters in them)
    let res = objdir.join("affogato-game.res");
    let rc = Path::new(cl.path).with_file_name(crate::target::exe("llvm-rc"));
    let mut c = Command::new(&rc);
    c.arg("-FO").arg(&res).arg(rt.join("win32").join("affogato-game.rc"));
    let (code, o, _) = run(&mut c, None);
    if code != Some(0) {
        log(tail(&o, 3000).to_string());
        return Err(format!("{} could not compile the program's resources", rc.display()));
    }
    let exe = out.join(GAME_EXE);
    make_way(&exe).map_err(|e| format!("{}: {}", s(&exe), e))?; // lld cannot replace a running one
    let mut a = strs(&["-fuse-ld=lld", "-g"]);
    a.extend(jobs.iter().map(|j| s(&j.1)));
    a.push(s(&implib));
    a.push(s(&res));
    a.extend(strs(WIN_LIBS));
    a.extend(["-Xlinker".into(), format!("--pdb={}", s(&exe.with_extension("pdb")))]);
    a.extend(strs(&["-Wl,--disable-dynamicbase", "-o"]));
    a.push(s(&exe));
    let (code, o, _) = cl.run(&a);
    log(format!("{GAME}.exe: link exit {}", code.unwrap_or(-1)));
    if code != Some(0) {
        log(tail(&o, 6000).to_string());
        return Err(format!("{GAME}.exe did not link"));
    }

    // 5. the shader compiler shim, which the program loads beside it; AGBUILD_GLSLANG_LIBS: a static glslang (CI)
    let dll = out.join("ag_glslang.dll");
    make_way(&dll).map_err(|e| format!("{}: {}", s(&dll), e))?;
    let glslang = std::env::var("AGBUILD_GLSLANG_LIBS").unwrap_or_else(|_| GLSLANG_LIBS.into());
    let mut a = strs(&["-shared", "-O2", "-w", "-I"]);
    a.extend([s(&rt), s(&rt.join("vk_glslang_shim.c"))]);
    a.extend(glslang.split_whitespace().map(String::from));
    a.extend(["-o".into(), s(&dll)]);
    let (code, o, _) = cl.run(&a);
    log(format!("ag_glslang.dll: exit {}", code.unwrap_or(-1)));
    if code != Some(0) {
        log(tail(&o, 3000).to_string());
        return Err("ag_glslang.dll did not build".into());
    }

    // 6. the UCRT's import library, as this compiler's mingw-w64 has it, for game.dll
    let (code, o, _) = cl.run(&[format!("-print-file-name={}", UCRT_IMPLIB)]);
    let ucrt = PathBuf::from(o.trim());
    if code != Some(0) || !ucrt.is_absolute() || !ucrt.is_file() {
        return Err(format!(
            "{} not found by {} (a mingw-w64 toolchain such as llvm-mingw builds the runtime)",
            UCRT_IMPLIB, cl.path
        ));
    }
    fs::copy(&ucrt, out.join(UCRT_IMPLIB)).map_err(|e| format!("{}: {}", ucrt.display(), e))?;
    Ok(())
}

/// game.so: the lifted objects, game_shim_eh.o and the player's tables, linked without the C library (what they call
/// in it, and in the runtime, is found when the game starts). game.dll: the same, exporting its tables (game.def) and
/// importing the C functions from the UCRT. Android: the compiler-rt builtins and bionic's stand-ins the runtime build
/// shipped (the bundled clang has neither for AArch64). `dir` holds game_shim_eh.o and those (prebuilt, or build/)
fn link_game(repo: &Path, clang: &str, t: Target, env: &(dyn Fn(&mut Command) + Sync), dir: &Path, log: &mut dyn FnMut(String)) -> Result<(), String> {
    let cl = Clang { path: clang, t, env };
    let shim = dir.join("game_shim_eh.o");
    let archives: Vec<PathBuf> = runtime_files(t).iter().filter(|f| f.ends_with(".a")).map(|f| dir.join(f)).collect();
    let rt = crate::layout::shared(repo).join("runtime");
    let build = t.out_dir(repo);
    let (obj, objt) = (t.obj_dir(repo), crate::layout::build(repo).join("obj_tables"));
    fs::create_dir_all(&objt).map_err(|e| e.to_string())?;

    let mut flags = table_flags(t);
    flags.extend(freestanding(repo));
    flags.extend(["-I".into(), s(&rt), "-I".into(), s(&crate::layout::gen(repo))]);
    let jobs: Vec<(PathBuf, PathBuf)> = TABLE_SOURCES
        .iter()
        .map(|n| {
            let src = n.strip_prefix("gen/").map_or_else(|| rt.join(n), |g| crate::layout::gen(repo).join(g)); // the program's tables
            (src, objt.join(format!("{}.obj", Path::new(n).file_stem().unwrap().to_string_lossy())))
        })
        .collect();
    let t0 = Instant::now();
    let failed = cl.compile_all(&jobs, &flags);
    log(format!(
        "tables: {} files compiled in {:.0}s, {} failed",
        jobs.len(),
        t0.elapsed().as_secs_f64(),
        failed.len()
    ));
    for (name, o) in &failed {
        log(format!("==== {}\n{}", name, tail(o, 2500)));
    }
    if !failed.is_empty() {
        return Err("the player's tables did not compile".into());
    }

    let mut objs: Vec<String> = fs::read_dir(&obj)
        .map_err(|e| e.to_string())?
        .flatten()
        .map(|e| s(&e.path()))
        .filter(|p| p.ends_with(".obj"))
        .collect();
    objs.sort();
    let rsp = build.join("game_dll.rsp");
    fs::write(&rsp, objs.iter().map(|o| format!("\"{}\"\n", o.replace('\\', "/"))).collect::<String>()).map_err(|e| e.to_string())?;
    let name = t.game_lib();
    let dll = build.join(name);
    // lld cannot replace a game.dll a running game has loaded either (#127)
    if t.windows() && make_way(&dll).map_err(|e| format!("{}: {}", name, e))? {
        log(format!("{}: the old one is in use (a {}.exe still running?), moved to old/", name, GAME));
    }
    let t0 = Instant::now();
    let mut a = if t.macos() {
        // with libSystem (Apple's linker wants it in every library); the rest is looked up when the game starts
        strs(&["-shared", "-Xlinker", "-undefined", "-Xlinker", "dynamic_lookup", "-Xlinker", "-install_name", "-Xlinker", "@rpath/game.dylib"])
    } else {
        strs(&["-shared", "-nostdlib", "-fuse-ld=lld"])
    };
    if t == Target::Linux || t.android() {
        a.extend(strs(&["-Xlinker", "-soname=game.so"]));
    }
    if t == Target::Linux {
        // a guest bl binds to the lifted function directly instead of through the PLT (nothing interposes f_ / u_)
        a.extend(strs(&["-Xlinker", "-Bsymbolic-functions"]));
        if crate::compile::lift_lto_thin(t) {
            let cache = build.join("thinlto_cache");
            let _ = fs::create_dir_all(&cache);
            a.push("-flto=thin".into());
            a.extend(strs(&["-Xlinker", "--thinlto-jobs=all"]));
            a.extend(["-Xlinker".into(), format!("--thinlto-cache-dir={}", s(&cache))]);
            a.extend(strs(&["-Xlinker", "-mllvm", "-Xlinker", "-import-instr-limit=100"]));
            if crate::compile::lift_native_cpu(t) {
                a.push("-march=native".into());
            }
        }
    }
    a.push(s(&shim));
    a.extend(jobs.iter().map(|j| s(&j.1)));
    a.push(format!("@{}", s(&rsp)));
    if t.windows() {
        let def = build.join("game.def");
        fs::write(&def, game_def()).map_err(|e| e.to_string())?;
        a.push(s(&def));
    }
    a.extend(archives.iter().map(|p| s(p)));
    if t.android() {
        a.push(format!("-L{}", s(dir)));
        a.extend(ANDROID_LIBC_STUBS.iter().map(|l| format!("-l{}", &l[3..l.len() - 3])));
    }
    let builtins = if t.macos() { None } else { cl.builtins() }; // macOS: clang links its own, with libSystem
    a.extend(builtins.iter().cloned());
    a.extend(["-o".into(), s(&dll)]);
    let (code, out, _) = cl.run(&a);
    log(format!(
        "{}: exit {} in {:.0}s, {} objects, builtins {}",
        name,
        code.unwrap_or(-1),
        t0.elapsed().as_secs_f64(),
        objs.len(),
        builtins.as_deref().unwrap_or(if t.macos() { "the compiler's" } else { "(none found)" })
    ));
    if code != Some(0) {
        log(tail(&out, 4000).to_string());
        return Err(format!("{} did not link", name));
    }
    Ok(())
}

/// prebuilt/manifest.json of a release, when its runtime was built from these sources: (folder, its files)
fn prebuilt(repo: &Path, t: Target, log: &mut dyn FnMut(String)) -> Option<(PathBuf, Vec<String>)> {
    let dir = prebuilt_dir(repo, t);
    let name = dir.file_name().unwrap().to_string_lossy().into_owned();
    let m: Value = serde_json::from_slice(&fs::read(dir.join("manifest.json")).ok()?).ok()?;
    let files: Vec<String> = m.get("files")?.as_array()?.iter().filter_map(|v| v.as_str().map(String::from)).collect();
    // only the files the release had: one an older release left behind (an update unpacks over it) builds nothing (#114)
    let listed: Option<Vec<String>> = m.get("source_files").and_then(|v| serde_json::from_value(v.clone()).ok());
    let hash = listed.map_or_else(|| sources_hash(repo), |l| files_hash(repo, &l));
    if m.get("sources").and_then(|v| v.as_str()) != Some(hash.as_str()) {
        log(format!("{}/ was built from other runtime sources: the runtime is built here", name));
        return None;
    }
    let missing = (runtime_files(t).iter().map(|f| f.to_string()).filter(|f| !files.contains(f)))
        .chain(files.iter().filter(|f| !dir.join(f).is_file()).cloned())
        .next();
    if let Some(f) = missing {
        log(format!("{}/ is incomplete (no {}): the runtime is built here", name, f));
        return None;
    }
    Some((dir, files))
}

/// `agbuild runtime --out <dir>` (CI): the runtime of a release, and its manifest.json. The libraries it is linked
/// against and ships with (FFmpeg) are copied into <dir> beforehand and listed too.
pub fn make_prebuilt(repo: &Path, clang: &str, t: Target, out: &Path, log: &mut dyn FnMut(String)) -> Result<(), String> {
    let objdir = repo.join("build").join(if t == Target::host() {
        "obj_runtime".to_string()
    } else {
        format!("obj_runtime_{}", t.name())
    });
    let inc = objdir.join("inc");
    fs::create_dir_all(&inc).map_err(|e| e.to_string())?;
    fs::write(inc.join("sdklift_install.h"), crate::tables::install_header(repo)?).map_err(|e| e.to_string())?;
    build_runtime(repo, clang, t, &|_| {}, out, &objdir, &inc, true, log)?;
    if t.windows() {
        fs::rename(out.join(GAME_EXE), out.join(GAME_EXE_PREBUILT)).map_err(|e| format!("{}: {}", GAME_EXE, e))?;
    }
    let mut files: Vec<String> = fs::read_dir(out)
        .map_err(|e| e.to_string())?
        .flatten()
        .filter(|e| e.path().is_file())
        .map(|e| e.file_name().to_string_lossy().into_owned())
        .filter(|n| n != "manifest.json")
        .collect();
    files.sort();
    let ver = Command::new(clang)
        .arg("--version")
        .output()
        .map(|o| String::from_utf8_lossy(&o.stdout).lines().next().unwrap_or("").to_string())
        .unwrap_or_default();
    let src = source_files(repo);
    let m = json!({"sources": files_hash(repo, &src), "source_files": src, "clang": ver, "target": t.name(), "files": files});
    fs::write(out.join("manifest.json"), serde_json::to_string_pretty(&m).unwrap() + "\n").map_err(|e| e.to_string())?;
    log(format!(
        "{}: {} files, runtime sources {}",
        out.display(),
        files.len(),
        &m["sources"].as_str().unwrap()[..16]
    ));
    Ok(())
}

/// `f` out of the way: deleted, or, when a running process has it loaded, moved to <its folder>/old/, which the next link
/// empties. Windows can move such a program or DLL but not delete or replace it, as the launcher's updater knows (#127).
/// True: it was moved
pub(crate) fn make_way(f: &Path) -> std::io::Result<bool> {
    if !f.exists() || fs::remove_file(f).is_ok() {
        return Ok(false);
    }
    let old = f.parent().unwrap().join("old");
    fs::create_dir_all(&old)?;
    let name = f.file_name().unwrap().to_string_lossy();
    let free = (0..).map(|n| old.join(format!("{}.{}", name, n))).find(|p| !p.exists()).unwrap();
    fs::rename(f, free).map(|_| true)
}

/// copy through a new file and a rename: a running game keeps the file it has open (on Windows by make_way). True: the
/// old one was in use
fn install(from: &Path, to: &Path) -> std::io::Result<bool> {
    let tmp = to.with_extension("new");
    fs::copy(from, &tmp)?;
    if fs::rename(&tmp, to).is_ok() {
        return Ok(false);
    }
    let moved = make_way(to)?;
    fs::rename(&tmp, to).map(|_| moved)
}

/// a prebuilt/ file's name in build/
fn installed_name(f: &str) -> &str {
    if f == GAME_EXE_PREBUILT { GAME_EXE } else { f }
}

/// an input of the player's link (game_shim_eh.o, the UCRT's import library), not a file of the runtime
fn link_input(f: &str) -> bool {
    f.ends_with(".o") || f.ends_with(".a") || ANDROID_LIBC_STUBS.contains(&f)
}

pub fn run_step(repo: &Path, clang: &str, t: Target, env: &(dyn Fn(&mut Command) + Sync), log: &mut dyn FnMut(String)) -> Result<(), String> {
    let build = t.out_dir(repo);
    fs::create_dir_all(&build).map_err(|e| e.to_string())?;
    for e in fs::read_dir(build.join("old")).into_iter().flatten().flatten() {
        let _ = fs::remove_file(e.path()); // what make_way moved, once nothing holds it
    }
    let custom_rt = std::env::var("AGBUILD_RT_PROF").ok().is_some_and(|v| !v.is_empty())
        || std::env::var("AGBUILD_RT_OPT").ok().is_some_and(|v| !v.is_empty() && v != "O1");
    let pre = if custom_rt {
        log("runtime: custom AGBUILD_RT_* override set, building runtime locally instead of using prebuilt/".into());
        None
    } else {
        prebuilt(repo, t, log)
    };
    let dir = match pre {
        Some((dir, files)) => {
            for f in files.iter().filter(|f| !link_input(f)) {
                if install(&dir.join(f), &build.join(installed_name(f))).map_err(|e| format!("{}: {}", f, e))? {
                    log(format!("{}: the old one is in use (a {}.exe still running?), moved to old/", installed_name(f), GAME));
                }
            }
            log(format!("runtime: prebuilt, {} files from {}/", files.len(), dir.file_name().unwrap().to_string_lossy()));
            dir
        }
        None => {
            let gen = crate::layout::gen(repo);
            build_runtime(repo, clang, t, env, &build, &build.join("obj_host"), &gen, false, log)?;
            build
        }
    };
    link_game(repo, clang, t, env, &dir, log)?;
    let build = t.out_dir(repo);
    let mb = |f: &str| fs::metadata(build.join(f)).map(|m| m.len()).unwrap_or(0) as f64 / (1 << 20) as f64;
    let host = match t {
        Target::Windows => GAME_EXE,
        Target::MacOS => "libaffogato.dylib",
        Target::Linux | Target::Android => "libaffogato.so",
    };
    log(format!(
        "{}: {:.1} MB, {} {:.0} MB (TOOLCHAIN={})",
        s(&build.join(host)),
        mb(host),
        t.game_lib(),
        mb(t.game_lib()),
        t.name()
    ));
    Ok(())
}

/// the prebuilt runtime is there and current (the deps step then checks the libraries it needs, not development files)
pub fn has_prebuilt(repo: &Path) -> bool {
    prebuilt(repo, Target::host(), &mut |_| {}).is_some()
}

/// why a release's prebuilt/ (it has a manifest.json) is not used: None when it is, or when there is none (a checkout)
pub fn prebuilt_rejected(repo: &Path) -> Option<String> {
    let manifest = repo.join(PREBUILT).join("manifest.json");
    if !manifest.is_file() {
        return None;
    }
    let mut why = None;
    if prebuilt(repo, Target::host(), &mut |l| why = Some(l)).is_some() {
        return None;
    }
    Some(why.unwrap_or_else(|| format!("{}/manifest.json cannot be read", PREBUILT)))
}

/// libraries the prebuilt runtime needs that this system does not have (game.so is made later). Linux: the sonames ldd
/// does not find. Windows: the DLLs affogato-game.exe imports that are neither beside it (build/, prebuilt/) nor in
/// System32 (the Media Foundation DLLs are missing from Windows N editions without the Media Feature Pack).
pub fn prebuilt_missing(repo: &Path) -> Vec<String> {
    if cfg!(windows) {
        let exe = repo.join(PREBUILT).join(GAME_EXE_PREBUILT);
        let sys = PathBuf::from(std::env::var_os("SystemRoot").unwrap_or_else(|| "C:\\Windows".into())).join("System32");
        return pe_imports(&fs::read(exe).unwrap_or_default())
            .into_iter()
            .filter(|d| {
                let l = d.to_ascii_lowercase();
                !(l == "game.dll" || l.starts_with("api-ms-win-") || l.starts_with("ext-ms-"))
            })
            .filter(|d| ![repo.join("build"), repo.join(PREBUILT), sys.clone()].iter().any(|dir| dir.join(d).is_file()))
            .collect();
    }
    if cfg!(target_os = "macos") {
        return vec![]; // no release ships a prebuilt runtime for macOS yet: the link step builds it
    }
    let mut c = Command::new("ldd");
    c.arg(repo.join(PREBUILT).join("libaffogato.so")).env("LD_LIBRARY_PATH", repo.join("build"));
    let Ok(o) = c.output() else { return vec![] };
    String::from_utf8_lossy(&o.stdout)
        .lines()
        .filter(|l| l.contains("=> not found"))
        .filter_map(|l| l.split_whitespace().next().map(String::from))
        .filter(|n| n != "game.so")
        .collect()
}

/// the DLL names a PE32+ program imports (its import directory); empty when it is not one
pub fn pe_imports(b: &[u8]) -> Vec<String> {
    use crate::util::{u16_at, u32_at};
    let mut out = Vec::new();
    let Some(pe) = b.get(0x3c..0x40).map(|_| u32_at(b, 0x3c) as usize) else {
        return out;
    };
    if b.get(pe..pe + 4) != Some(b"PE\0\0") || b.len() < pe + 24 + 0x80 || u16_at(b, pe + 24) != 0x20b {
        return out;
    }
    let (nsec, opt_size) = (u16_at(b, pe + 6) as usize, u16_at(b, pe + 20) as usize);
    let import_rva = u32_at(b, pe + 24 + 0x78) as usize; // data directory 1
    let sections = pe + 24 + opt_size;
    let file_off = |rva: usize| -> Option<usize> {
        (0..nsec).find_map(|i| {
            let h = sections + i * 40;
            let (vsize, va, raw) = (u32_at(b, h + 8) as usize, u32_at(b, h + 12) as usize, u32_at(b, h + 20) as usize);
            (rva >= va && rva < va + vsize.max(1)).then_some(raw + rva - va)
        })
    };
    let Some(mut d) = file_off(import_rva) else { return out };
    while d + 20 <= b.len() && u32_at(b, d + 12) != 0 {
        if let Some(n) = file_off(u32_at(b, d + 12) as usize).filter(|&n| n < b.len()) {
            out.push(crate::util::cstr(b, n));
        }
        d += 20;
    }
    out
}

#[cfg(test)]
mod tests {
    use super::*;

    /// game.dll cannot import from the program: every runtime function the lifted sdk calls (`sdk_x(c`, in what
    /// sdklift.rs writes and in sdklift.h's macros) is forwarded by game_shim.c and handed over by gamedll.c (#30)
    #[test]
    fn lifted_sdk_calls_are_forwarded() {
        let rt = Path::new(env!("CARGO_MANIFEST_DIR")).join("../../runtime");
        let read = |f: &str| fs::read_to_string(rt.join(f)).unwrap();
        let (shim, host) = (read("game_shim.c"), read("gamedll.c"));
        let callers = include_str!("sdklift.rs").split("mod tests").next().unwrap().to_string() + &read("sdklift.h");
        let mut n = 0;
        for (i, _) in callers.match_indices("sdk_") {
            let name: String = callers[i..].chars().take_while(|c| c.is_ascii_alphanumeric() || *c == '_').collect();
            let after = &callers[i + name.len()..];
            if name == "sdk_call_indirect" || !["(c)", "(c,", "((c)"].iter().any(|p| after.starts_with(p)) {
                continue; // sdk_call_indirect: static in sdklift_gen.c
            }
            assert!(shim.contains(&format!("host.{}(", name)), "game_shim.c does not forward {}", name);
            assert!(host.split("GameHost h = {").nth(1).unwrap().contains(&name), "gamedll.c does not hand over {}", name);
            n += 1;
        }
        assert!(n >= 6, "{} calls found", n);
    }

    #[test]
    fn table_flags_unchanged() {
        let win = ["-O1", "-g", "-Wno-everything", "-fno-strict-aliasing", "-mcx16"];
        assert_eq!(table_flags(Target::Windows), win);
        let cpu = if cfg!(target_arch = "aarch64") { "-mno-outline-atomics" } else { "-mcx16" }; // Linux: this PC's own processor
        assert_eq!(table_flags(Target::Linux), [&win[..4], &[cpu, "-fPIC", "-D__declspec(x)="]].concat());
        assert_eq!(table_flags(Target::MacOS), [&win[..4], &["-fPIC", "-D__declspec(x)="]].concat());
    }

    #[test]
    fn listed_sources_ignore_leftovers() {
        let d = std::env::temp_dir().join(format!("ag_srchash_{}", std::process::id()));
        let _ = fs::remove_dir_all(&d);
        fs::create_dir_all(d.join("runtime/gen")).unwrap();
        fs::write(d.join("runtime/a.c"), "a").unwrap();
        fs::write(d.join("runtime/gen/x.c"), "x").unwrap();
        let list = source_files(&d);
        assert_eq!(list, [format!("games/{}/lifter/sdklift_install.txt", crate::game::NAME), "runtime/a.c".into()]);
        let h = files_hash(&d, &list);
        fs::write(d.join("runtime/old.c"), "left by an older release").unwrap();
        assert_ne!(sources_hash(&d), h);
        assert_eq!(files_hash(&d, &list), h);
        fs::write(d.join("runtime/a.c"), "edited").unwrap();
        assert_ne!(files_hash(&d, &list), h);
        fs::remove_dir_all(&d).unwrap();
    }

    /// a release whose prebuilt/ lost a file (an antivirus removed affogato-runtime.exe) says which one
    #[test]
    fn prebuilt_rejected_says_why() {
        let d = std::env::temp_dir().join(format!("ag_prebuilt_{}", std::process::id()));
        let _ = fs::remove_dir_all(&d);
        fs::create_dir_all(d.join("runtime")).unwrap();
        fs::write(d.join("runtime/a.c"), "a").unwrap();
        assert_eq!(prebuilt_rejected(&d), None); // a checkout: no prebuilt/
        fs::create_dir_all(d.join(PREBUILT)).unwrap();
        fs::write(d.join(PREBUILT).join("manifest.json"), "{").unwrap();
        assert_eq!(prebuilt_rejected(&d).unwrap(), "prebuilt/manifest.json cannot be read");
        let files = runtime_files(Target::host());
        let m = json!({"files": files, "sources": sources_hash(&d)});
        fs::write(d.join(PREBUILT).join("manifest.json"), m.to_string()).unwrap();
        for f in &files[1..] {
            fs::write(d.join(PREBUILT).join(f), "").unwrap();
        }
        assert_eq!(prebuilt_rejected(&d).unwrap(), format!("prebuilt/ is incomplete (no {}): the runtime is built here", files[0]));
        fs::write(d.join(PREBUILT).join(files[0]), "").unwrap();
        assert_eq!(prebuilt_rejected(&d), None);
        fs::write(d.join("runtime/a.c"), "edited").unwrap();
        assert!(prebuilt_rejected(&d).unwrap().contains("other runtime sources"));
        fs::remove_dir_all(&d).unwrap();
    }

    /// Hotel Luigi #265: no .exe in a Windows release's prebuilt/, and the program has its own name in build/
    #[test]
    fn prebuilt_program_is_no_exe() {
        let files = runtime_files(Target::Windows);
        assert!(files.iter().all(|f| !f.ends_with(".exe")), "{:?}", files);
        assert!(files.iter().any(|f| installed_name(f) == GAME_EXE));
        assert_eq!(installed_name("ag_glslang.dll"), "ag_glslang.dll");
    }

    /// #127: a program a process runs (a DLL it loaded is the same) cannot be renamed over on Windows; install moves it
    #[test]
    fn install_over_a_running_program() {
        if !cfg!(windows) {
            return; // Linux renames over it, the running process keeping its file
        }
        let d = std::env::temp_dir().join(format!("ag_install_{}", std::process::id()));
        let _ = fs::remove_dir_all(&d);
        fs::create_dir_all(&d).unwrap();
        let held = d.join("held.exe");
        fs::copy(Path::new(&std::env::var("SystemRoot").unwrap()).join("System32").join("cmd.exe"), &held).unwrap();
        // cmd waits for commands on the open pipe
        let mut child = Command::new(&held)
            .stdin(std::process::Stdio::piped())
            .stdout(std::process::Stdio::null())
            .spawn()
            .unwrap();
        let new = d.join("new.bin");
        fs::write(&new, b"new").unwrap();
        fs::copy(&new, d.join("plain.bin")).unwrap();
        let plain = fs::rename(d.join("plain.bin"), &held);
        let r = install(&new, &held);
        let _ = child.kill();
        let _ = child.wait();
        assert_eq!(plain.map_err(|e| e.kind()), Err(std::io::ErrorKind::PermissionDenied), "the failure of #127");
        assert!(r.unwrap(), "moved aside");
        assert_eq!(fs::read(&held).unwrap(), b"new");
        assert!(d.join("old").join("held.exe.0").is_file());
        let _ = fs::remove_dir_all(&d);
    }
}
