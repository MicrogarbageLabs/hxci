#!/bin/sh
# build.sh - build hxci and its self-tests on Linux, macOS, BSD or Cygwin,
# and run them. The POSIX counterpart of build.ps1.
#
#   ./build.sh                 cc into build/posix
#   CC=clang OUT=/tmp/hx ./build.sh
#   ./build.sh --no-test       build only
#
# Exit code 0 when everything built and every self-test passed.
set -e

root=$(cd "$(dirname "$0")" && pwd)
CC=${CC:-cc}
OUT=${OUT:-$root/build/posix}
flags="-std=c99 -Wall -Wextra -Wpedantic -Werror -g -Iinclude"

mkdir -p "$OUT/runner/bad" "$OUT/runner/sched"
cd "$root"

build()
{
    name=$1
    shift
    $CC $flags -o "$OUT/$name" "$@"
}

echo "== $CC: $($CC --version | head -n 1)"
build hxci src/main.c src/config.c src/glob.c src/graph.c src/json.c \
    src/runs.c src/sched.c src/util.c src/cache.c src/impact.c src/sha256.c \
    src/manage.c \
    src/plat_posix.c -pthread
build fixture tests/harness/fixture_a.c tests/harness/fixture_b.c
build fixture_crash tests/harness/fixture_crash.c
build fixture_cycle tests/harness/fixture_cycle.c
build fixture_unknown tests/harness/fixture_unknown.c
build fixture_retries tests/harness/fixture_retries.c
build fixture_dup tests/harness/dup_a.c tests/harness/dup_b.c
build check tests/harness/check.c
build runner/run_tests_alpha tests/runner/r_alpha.c
build runner/run_tests_beta tests/runner/r_beta.c
build runner/bad/run_tests_bad tests/runner/r_bad.c
build runner/sched/run_tests_sched tests/runner/r_sched.c
build runner/check_runner tests/runner/check_runner.c

# The Rust harness and its fixtures, when cargo is here.
if command -v cargo > /dev/null 2>&1; then
    echo "== $(cargo --version)"
    cargo build --release --offline --manifest-path rust/Cargo.toml \
        --target-dir "$OUT/cargo"
    # The test binary's path comes from cargo itself: where it keeps test
    # executables differs between versions.
    libtest=$(cargo build --release --offline --manifest-path rust/Cargo.toml \
        --target-dir "$OUT/cargo" -p hxtests-fixtures --test libtest_demo \
        --message-format=json |
        grep '"reason":"compiler-artifact"' | grep '"name":"libtest_demo"' |
        sed -n 's/.*"executable":"\([^"]*\)".*/\1/p' | tail -n 1)
    if [ -z "$libtest" ]; then
        echo "cargo did not report the libtest_demo executable" >&2
        exit 1
    fi
    mkdir -p "$OUT/runner/rust/bad"
    for name in run_tests_rs run_tests_rscrash run_tests_rscycle; do
        dest="$OUT/runner/rust"
        [ "$name" = run_tests_rscycle ] && dest="$OUT/runner/rust/bad"
        for file in "$OUT/cargo/release/$name" "$OUT/cargo/release/$name.exe"; do
            [ -f "$file" ] && cp "$file" "$dest/"
        done
    done

    # A plain cargo test binary keeps cargo's "-<hash>" name: hxci strips it.
    rm -rf "$OUT/runner/libtest"
    mkdir -p "$OUT/runner/libtest"
    cp "$libtest" "$OUT/runner/libtest/"
else
    echo "== cargo: not found, Rust skipped"
fi

if [ "$1" = "--no-test" ]; then
    exit 0
fi

status=0
echo "== harness self-test"
(cd "$OUT" && ./check) || status=1
echo "== runner self-test"
(cd "$OUT/runner" && rm -rf hxci_temp cr_tmp cr_tmp_ff cr_cache cr_trim cr_rcache cr_m6 cr_m7 .git src deps deps3 deps4 rendezvous_*.txt && ./check_runner) || status=1
exit $status
