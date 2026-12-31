#!/usr/bin/env bash
# Builds and runs the standalone C tests in parallel (no dump, no GPU). CI: .github/workflows/agbuild.yml.
# Usage: tests/run.sh [test_name...]      CC=<clang> and JOBS=<n> are taken from the environment
set -euo pipefail
cd "$(dirname "$0")/.."

CC="${CC:-clang}"
JOBS="${JOBS:-$(nproc 2>/dev/null || sysctl -n hw.ncpu 2>/dev/null || echo 4)}"
TMP="$(mktemp -d "${RUNNER_TEMP:-${TMPDIR:-/tmp}}/ag-tests.XXXXXX")"
trap 'rm -rf "$TMP"' EXIT
FILTERS=("$@")
names=() pids=() skipped=()

want() {
    [ "${#FILTERS[@]}" -eq 0 ] && return 0
    local f
    for f in "${FILTERS[@]}"; do [ "${f%_test}" = "$1" ] && return 0; done
    return 1
}
# t <name> [clang arguments]: builds tests/<name>_test.c (or tests/<name>.c) with the arguments and runs it. run='..' before
# it replaces the way it is run ($B the program, $D an empty folder of its own; the working folder is the repository's)
t() {
    local name="$1" B="$TMP/$1" D="$TMP/$1.d" how="${run:-\"\$B\"}" src=()
    shift
    want "$name" || return 0
    for f in "tests/${name}_test.c" "tests/$name.c"; do if [ -f "$f" ]; then src=("$f"); fi; done
    while [ "$(jobs -rp | wc -l)" -ge "$JOBS" ]; do sleep 0.05; done
    mkdir "$D"
    ( "$CC" -O2 -Wall -I runtime -I games/standin/runtime ${src[@]+"${src[@]}"} "$@" -o "$B" && eval "$how" ) >"$TMP/$name.log" 2>&1 &
    names+=("$name") pids+=("$!")
}
skip() { if want "$1"; then skipped+=("$1 ($2)"); fi; }

POSIX=(-D_GNU_SOURCE "-D__declspec(x)=" -I runtime/posix)      # for what includes windows.h: with runtime/plat_posix.c and LIBS
LIBS=(-lm -ldl -lpthread)

# ---- the tests, one line each (the slow ones first)
if printf 'static const unsigned char b[] = {\n#embed "tests/run.sh" limit(1)\n};\n' | "$CC" -Wno-c23-extensions -fsyntax-only -x c - 2>/dev/null; then
    run='"$B" "$D"' t pcmenu_selftest "${POSIX[@]}" -Wno-c23-extensions -Wno-unused -I runtime/gen runtime/gfx_options.c runtime/plat_posix.c "${LIBS[@]}"
else
    skip pcmenu_selftest "this compiler has no #embed: clang 19 or later"
fi
run='"$B" && "$B" old' t mx_loop_guard runtime/mx_translate.c
t mx_prev runtime/mx_translate.c
t mx_quad runtime/mx_translate.c
t mx_nan runtime/mx_translate.c -ldl -lm
t ib_rewrite
t tex_layout runtime/tex_decode.c -lm
t bc7_encode runtime/tex_decode.c -lm
t bc3_encode runtime/tex_decode.c -lm
run='cd "$D" && "$B"' t tex_pack runtime/tex_pack.c
t plat_selftest "${POSIX[@]}" runtime/plat_posix.c "${LIBS[@]}"
t plat_ww "${POSIX[@]}" runtime/plat_posix.c "${LIBS[@]}"
t plat_hash -lcrypto
if [ "$(uname -m)" = x86_64 ]; then t soft_fmaf -O1 -DSOFT_FMAF_TEST -x c runtime/soft_fmaf.h; else skip soft_fmaf "x86-64 only"; fi
t mv_match
t rs_pyramid
t fsr_dither
t language_pick -Werror
t language_pick_short -Werror -DSHORT_LIST tests/language_pick_test.c
t mouse_spin -Wextra -Werror -lm
t aspect_shape -D_GNU_SOURCE -Wextra -Werror -lm
t mash_assist -Wextra -Werror
t mods_ini
t mp_net -Wextra -Werror "${POSIX[@]}" -DMP_NET_STANDALONE -DGAME_MULTIPLAYER=1 runtime/mp_net.c runtime/plat_posix.c "${LIBS[@]}"
t mp_off -Wextra -Werror "${POSIX[@]}" -DMP_NET_STANDALONE -DGAME_MULTIPLAYER=0 tests/mp_net_test.c runtime/mp_net.c runtime/plat_posix.c "${LIBS[@]}"
run='timeout 20 "$B"' t nnnet "${POSIX[@]}" -Wno-unused -DMP_NET_STANDALONE runtime/mp_net.c runtime/plat_posix.c "${LIBS[@]}"
t nnaudio "${POSIX[@]}" -I runtime/split runtime/plat_posix.c -lm -lpthread
if printf '#include <SDL3/SDL.h>\n' | "$CC" -fsyntax-only -x c - 2>/dev/null; then
    t kb_rebind "${POSIX[@]}" runtime/nnpad_sdl.c runtime/nnpad_renhdrum.c runtime/plat_audio_sdl.c runtime/plat_posix.c -lSDL3 "${LIBS[@]}"
    t renhdrum "${POSIX[@]}" runtime/nnpad_renhdrum.c runtime/plat_audio_sdl.c runtime/plat_posix.c -lSDL3 "${LIBS[@]}"
else
    skip kb_rebind "no SDL3 headers"; skip renhdrum "no SDL3 headers"
fi
run='"$B" "$D"' t game_defaults "${POSIX[@]}" -Wno-unused runtime/plat_posix.c "${LIBS[@]}"
run='sh tests/apprun_test.sh' t apprun -c -x c /dev/null
t neon_more -lm
t mx_patch_attr runtime/mx_translate.c
t mx_infer_int_tex runtime/mx_translate.c
t project_env
t scene_step
t step_whole
t fps_counters -lm
t fps_counters_pf -DFPS_COUNTERS_PER_FIELD=1 tests/fps_counters_test.c -lm -lpthread
t pool_hist "${POSIX[@]}" runtime/plat_posix.c "${LIBS[@]}"
t cmd_unpack "${POSIX[@]}" runtime/plat_posix.c "${LIBS[@]}"

failed=0
for i in ${names[@]+"${!names[@]}"}; do
    if wait "${pids[$i]}"; then
        echo "ok   ${names[$i]}"
    else
        failed=$((failed + 1))
        echo "FAIL ${names[$i]}:"
        cat "$TMP/${names[$i]}.log"
    fi
    grep -H --label="${names[$i]}" "warning:" "$TMP/${names[$i]}.log" || true
done
for s in ${skipped[@]+"${skipped[@]}"}; do echo "SKIP $s"; done
echo "C tests: $((${#names[@]} - failed)) passed, $failed failed, ${#skipped[@]} skipped"
[ "$failed" -eq 0 ] && [ $((${#names[@]} + ${#skipped[@]})) -gt 0 ]
