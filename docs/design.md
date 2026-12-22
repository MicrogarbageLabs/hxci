# hxci — design

Status: draft, 2026-12-17. Milestones 1 (C harness, `include/hxtests.h`)
and 2 (runner core, `src/`) built, with self-tests in `tests/harness/` and
`tests/runner/`; `build.ps1` (Windows) and `build.sh` (POSIX) build and
run them.

Runner source layout: `plat.h` is the only OS interface (threads,
processes, files, time), implemented by `plat_win32.c` and
`plat_posix.c`; `util`, `json`, `config` (hxci.toml), `glob`, `graph`
(discovery, linking, selection), `runs` (run directories, retention),
`sched` (scheduler) and `main` (command line) are plain C99.

Language baseline: **C99** (MSVC in its default C mode, 2015 or later). C11
`<threads.h>` is not used because not every C library has it (MSYS2 MinGW
does not). Platform differences live in small `#if defined(_WIN32)` blocks:
debugger detection, mkdir and a clock in the harness; threads and child
processes in the runner.

hxci runs unit tests for C and Rust as one dependency-aware graph. Each
test can name the tests it depends on. hxci runs any selection of tests
together with just the dependencies they need, runs independent tests in
parallel, and skips tests whose inputs have not changed since they last
passed. The same test sources still build and run on their own under a
debugger in an IDE, with no runner involved.

hxci is a test runner, not a CI server. A CI server (or a nightly script)
calls `hxci`; scheduling, commit batching, and nightly-vs-on-demand
policy are the caller's job.

---

## 1. Goals and non-goals

Goals:

- **Minimal hooks.** A test file includes one header (C) or uses one
  attribute (Rust). There is no generated code, and the build system
  needs no plugin.
- **Test dependencies.** A test declares the tests it depends on. Running
  one test runs its transitive dependencies first and nothing else.
- **Debugger-first.** A test binary runs standalone, in process, single
  threaded. A failed assert breaks into an attached debugger.
- **Parallel.** `-j N` workers fed by a ready queue (§7).
- **Isolation.** Under hxci each test runs as its own child process, so a
  crash or hang fails that test only.
- **Incremental.** Impact analysis ("which tests does this change
  affect?") and a result cache ("this test already passed with these
  exact inputs").
- **One protocol, any language.** hxci talks to test binaries through a
  small command-line and JSON-lines protocol (§5). C and Rust each
  implement it in their harness, and others can too.
- **Build-system agnostic.** hxci reads the compiler's own dependency
  files and a small config file. It never drives the build.

Non-goals:

- Building code. The caller builds the test binaries, then runs hxci.
- Scheduling, commit batching, notifications, dashboards (CI server).
- Mocking and fixtures beyond test dependencies and output directories.
- Benchmarks (§14).
- Sharing a live cache between machines (§14).

---

## 2. Terms

| Term | Meaning |
|---|---|
| test binary | An executable that contains registered tests and speaks the protocol. Conventionally `run_tests` (or `run_tests_<suite>`). |
| suite | A namespace for test names, by default one per binary. |
| test id | `suite/name`, unique across everything hxci runs. |
| test graph | The tests plus their declared dependencies. Must be acyclic. |
| impact graph | Source files → test binaries, built from compiler dependency files. |
| run | One `hxci run` invocation; owns one run directory. |
| blocked | A test that did not run because one of its dependencies failed, was blocked, or timed out. |
| skipped | A test that ended itself with `hxtests_skip` because it cannot run here (no display, no device), or one that depends on a skipped test. Not a failure. |
| not run | A test that never started because the run stopped first (`--fail-fast`, Ctrl+C). |

---

## 3. Architecture

```
  test sources ──build (yours)──▶ run_tests binaries ◀──protocol──▶ hxci
                                         ▲                            │
  compiler .d files ─────────────────────┼────────── impact graph ◀───┤
                                         │                            │
                                   hxci_temp/ ◀── runs, logs, cache ──┘
```

Three parts:

1. **Harness libraries**: `hxtests.h` (C, header-only) and the `hxtests`
   crate (Rust). They register tests, implement the asserts, and speak
   the protocol.
2. **The protocol** (§5): how hxci lists tests and runs one, and how the
   test reports back.
3. **The `hxci` runner**: discovers binaries, builds both graphs,
   schedules, isolates, caches, and reports.

---

## 4. Declaring tests

### 4.1 C

```c
#include "hxtests.h"

HXTEST(net_init)
{
    HXREQUIRE(net_open(hxtests_dir()) == 0);
}

HXTEST(net_roundtrip, .deps = { "net_init" }, .timeout_ms = 5000)
{
    const char *state = hxtests_dep_dir("net_init");

    HXCHECK_EQ_INT(net_echo(state, 42), 42);
}

HXTEST(mixer_stress, .slots = 4, .lock = "audio")
{
    ...
}

HXTESTS_MAIN()
```

`HXTEST(name, ...)` defines the test function and a static
`hxtests_def` record, plus a function that runs before `main` and adds the
record to a list. Tests register themselves without a central list:

- GCC/Clang (any target, including MinGW): `__attribute__((constructor))`.
- MSVC / clang-cl: a function pointer in `.CRT$XCU`, the section the CRT
  walks for initializers, kept alive under `/OPT:REF` by a
  `/include:` linker directive. Because that pointer is an external
  symbol, two tests with the same name in one binary fail at link time
  on MSVC; GCC/Clang builds catch the same mistake in `hxtests_init`.

(Linker sections with `__start_`/`__stop_` symbols were the first plan.
Constructors need no per-object-format code and do the same job.)

Tests run in source order: sorted by file, then line.

`#define HXTESTS_IMPLEMENTATION` in exactly one file of each binary pulls
in the implementation; `HXTESTS_SUITE` there sets the suite, otherwise it
is the executable name without `.exe` and a leading `run_tests_`.

Asserts: `HXCHECK`, `HXCHECK_EQ_INT`, `_NE_INT`, `_EQ_UINT`, `_EQ_STR`,
`_EQ_MEM`, `_NEAR`, and the same set as `HXREQUIRE*`. `hxtests_note(fmt,
...)` reports free-form text. `hxtests_skip(fmt, ...)` ends the test as
skipped, with the formatted text as the reason: for a test that cannot
run on this machine, so that it says so instead of passing with nothing
checked. A check that failed before it still fails the test. Rust:
`skip!`.

Record fields (all optional except name and function):

| Field | Default | Meaning |
|---|---|---|
| `.deps` | none | Test ids this test depends on. A bare name means the same suite. |
| `.timeout_ms` | 60000 | Killed and marked `timeout` after this long. |
| `.slots` | 1 | Number of `-j` workers this test takes (for multithreaded tests). |
| `.lock` | none | Named exclusive resource; at most one holder runs at a time. |
| `.outputs` | false | Other tests read this test's output directory; the result cache keeps it (§10). |
| `.inputs` | none | Extra data files (globs, relative to the `hxci.toml` directory) that feed the result cache key and `affected`. |
| `.retries` | 0 | Extra attempts under hxci after a failure, crash or timeout (0 to 3); a pass on a retry is `FLAKY` (§14). |
| `.suite` | binary's | Overrides the suite name. |

`HXTESTS_MAIN()` expands to a `main` that calls the two public entry
points. A project with its own `main` calls them directly:

```c
int main(int argc, char **argv)
{
    hxtests_init(argc, argv);
    return hxtests_run();
}
```

`hxtests_init` parses the protocol options (§5) and checks the registry:
duplicate names, unknown dependencies, and cycles are reported here so a
broken graph fails fast even without hxci. `hxtests_run` runs what
was asked: one test under hxci, or (standalone) the requested tests and
their dependencies, in dependency order, in process.

### 4.2 Rust

The `hxtests` crate (`rust/hxtests`, with its attribute in
`rust/hxtests-macros`). A test binary is any binary target (a
`harness = false` test target, or a `[[bin]]`) that marks its tests and
ends with `hxtests::main!()`:

```rust
use hxtests::{check_eq, hxtest, require};

#[hxtest(outputs)]
fn net_init() { require!(net::open(&hxtests::dir()).is_ok()); }

#[hxtest(deps = ["net_init", "cfixtures/setup"], timeout_ms = 5000)]
fn net_roundtrip() {
    check_eq!(net::echo(&hxtests::dep_dir("net_init"), 42), 42);
}

hxtests::main!();                  // or hxtests::main!(suite = "net");
```

Options are those of the C table: `deps = [..]`, `timeout_ms`, `slots`,
`lock = ".."`, `outputs` (or `outputs = true/false`), `inputs = [..]`,
`suite = ".."`, `retries`. A test is a plain `fn name()`; async, generic or
argument-taking functions are compile errors. Asserts: `check!`,
`check_eq!`, `check_ne!`, `check_near!` record and carry on; the
`require*` forms end the test. `check_eq!` takes anything `PartialEq +
Debug` and shows both values. `note!` works like `format!`, and so does
`skip!`, which ends the test as skipped with that reason (as
`hxtests_skip` does in C). `hxtests::dir()` and `hxtests::dep_dir()` return `PathBuf`s.

Panics: a panic that escapes the test fails it, reported at the panic's
own location as `file:line: panicked: <message>` (event kind `panic`);
a panic the test catches itself does not. The usual panic message still
goes to stderr. `require!` and `skip!` end a test by unwinding with their
own payload through `resume_unwind`, which bypasses the panic hook.

No dependencies (the design first named `linkme`; fetching crates is a
download, and a harness's dependencies land on every user). The
attribute is written against `proc_macro` alone, and registration works
like the C header's: each test gets a static node and a pointer to a
function that links it into a lock-free list, placed in the section the
platform runs before `main` (`.init_array` on Linux and the BSDs,
`.CRT$XCU` on Windows, `.ctors` on Cygwin, `__mod_init_func` on Apple).
The attribute emits `#[unsafe(link_section)]`, so the minimum Rust is
1.82.

Crashes: as in C, a fatal signal prints `CRASH   <id> (signal N)` from
an async-signal-safe handler and the process dies of the signal
(`std::process::abort` counts on POSIX; on Windows it is a fail-fast
exit that hxci still reports as `CRASH`).

Existing `#[test]` code needs no changes at all: a `[[binaries]]` table
with `kind = "libtest"` runs plain cargo test binaries (§4.4).

### 4.4 Plain cargo test binaries

```toml
[[binaries]]
glob = "target/debug/deps/mycrate-*.exe"
kind = "libtest"
```

hxci lists such a binary with `--list --format terse` (and again with
`--ignored`, to leave ignored tests out as cargo test does), and turns
the result into an hxtests listing, so the graph cache and parser treat
both kinds alike. The suite is the file name without `.exe`, cargo's
`-<16 hex>` hash and a leading `run_tests_`. A test `net::tcp::connect`
gets the id `suite/net.tcp.connect`; hxci passes the original name.

Each test runs alone as `<binary> <name> --exact --test-threads=1
--nocapture`, so it gets process isolation, timeouts, `-j`, the result
cache and `affected` like any other. Exit 0 is a pass only if the log
says one test passed (otherwise the name matched nothing: ERROR, "no
test ran: renamed, or ignored?"); exit 101 is FAIL ("test failed", with
the panic in the log tail); anything else is CRASH. Such tests have no
dependencies, but hxtests tests may depend on them. `--inproc` passes
the names and `--exact` to the binary; `--assert` does not apply.

### 4.3 Dependencies across binaries and languages

Because hxci owns the graph, a dependency may name a test in another
binary, for example a Rust test that depends on a C fixture:
`deps = ["cfixtures/net_init"]`. Standalone, a binary can only run
dependencies it contains itself. A dependency it doesn't contain is
reported as `missing dependency (run under hxci)` and the test is
blocked.

---

## 5. Test binary protocol

Every test binary accepts:

| Invocation | Behaviour |
|---|---|
| `run_tests --hxci-list` | Print the registry as one JSON document to stdout and exit 0. Runs no tests. |
| `run_tests --hxci-run <id>` | Run exactly one test, no dependencies, and exit. Used by hxci. |
| `run_tests [id ...]` | Standalone: run the named tests (all if none) plus their in-binary dependencies, in process, in order. |
| `run_tests --list` | Human-readable list. |
| `--assert=<mode>` | Assert mode (§6). |

`--hxci-list` output:

```json
{"hxtests":1,"suite":"net","lang":"c","tests":[
  {"name":"net_init","file":"tests/net.c","line":3,"deps":[],
   "timeout_ms":60000,"slots":1,"lock":null,"outputs":true,"inputs":[]},
  {"name":"net_roundtrip","file":"tests/net.c","line":8,
   "deps":["net/net_init"],"timeout_ms":5000,"slots":1,"lock":null,
   "outputs":false,"inputs":[]}]}
```

Under `--hxci-run`, hxci sets these environment variables:

| Variable | Meaning |
|---|---|
| `HXCI_TEST_DIR` | This test's output directory, created empty. |
| `HXCI_DEP_DIR_<suite>__<name>` | One per dependency: that test's output directory (read-only by convention). |
| `HXCI_EVENTS` | Path of the events file the harness appends to. |
| `HXCI_ASSERT` | Assert mode. |

Test stdout and stderr are the test's own output; hxci captures them to
`log.txt`. Structured reporting goes to the events file as JSON lines,
so `printf` from the code under test can never corrupt it:

```json
{"ev":"assert","kind":"check","file":"tests/net.c","line":11,"expr":"net_echo(state, 42) == 42","a":"41","b":"42","msg":null}
{"ev":"note","msg":"retrying with IPv4"}
{"ev":"end","status":"fail","checks":3,"failed":1}
```

`status` is `pass`, `fail` or `skip`; a skip adds `"reason"` and exits 0.

Standalone output (one line per test, failures printed above their line):

```
tests/net.c:11: check failed: net_echo(state, 42) == 42 [41 vs 42]
FAIL    net/net_roundtrip (1 of 3 checks failed, 2 ms)
BLOCKED net/net_reconnect (net/net_roundtrip failed)
BLOCKED net/uses_fixture (cfixtures/net_init is in another binary: run under hxci)
hxtests: 4 passed, 1 failed, 2 blocked
```

A skip prints `SKIP    net/on_device (no device here)`, and the last line
gains `, N skipped` when there were any.

Test code opens files in `hxtests_dir()` and `hxtests_dep_dir()` with
`hxtests_fopen(path, mode)` and makes folders there with
`hxtests_mkdir(path)`. On Windows those paths are UTF-8 and can pass 260
characters, which plain `fopen` and `_mkdir` cannot handle; elsewhere the
two are plain `fopen` and `mkdir`. Rust tests use `std::fs`, which
handles both itself.

Standalone, `hxtests_dir()` is `hxci_temp/standalone/<suite>/<name>`
relative to the working directory. It is created if missing and reused,
not emptied, between standalone runs. `hxtests_dep_dir` points at the
dependency's standalone directory. A crash prints
`CRASH   <id> (signal N)` and the process dies with the signal.

Exit codes: `0` pass, `1` fail, `2` harness/usage error. A missing `end`
event, any other exit code, or death by signal / exception is reported
as `crash` with the code or signal recorded. hxci kills the process tree
on timeout (POSIX: process group; Windows: job object).

---

## 6. Asserts

Two families:

- `HXCHECK*`: records the failure and continues; the test fails at the
  end.
- `HXREQUIRE*`: records the failure and stops the test (C: `longjmp`
  out of the test body in process, `exit(1)` under `--hxci-run`; Rust:
  panic).

Typed forms (`HXCHECK_EQ_INT`, `_EQ_STR`, `_EQ_MEM`, `_NEAR`, ...)
record both values. The expression is always evaluated; asserts are
never compiled out.

What a failure *does* is set by the mode:

| Mode | On failure |
|---|---|
| `break` | Print, then trap (`__debugbreak()`, `int3`, `brk`) if a debugger is attached, so it stops on the assert's own line; otherwise act as `print`. |
| `print` | Print `file:line: expr (a vs b)` to stderr. |
| `log` | Append an event to `HXCI_EVENTS`. |
| `count` | Record silently; only the totals are reported. |

Default: `log` under hxci, `break` when running standalone with a
debugger attached, `print` otherwise.

A debugger is detected with `IsDebuggerPresent` on Windows and Cygwin,
`TracerPid` in `/proc/self/status` on Linux, and `P_TRACED` from
`sysctl` on macOS; on other systems break mode acts as `print`. On x86
the trap is `int3` followed by a `nop`, so the stopped program counter
is still inside the assert's line rather than on the next one. CI checks
this under gdb (Linux, Cygwin), lldb (macOS) and cdb (Windows), for C
and Rust (§12).

---

## 7. Scheduling

The scheduler is Kahn's algorithm with a pool of `-j N` worker
threads. Each worker launches one child process and waits for it.

1. Select the target tests (all, by id, by glob, or `--affected`) and
   take their transitive dependency closure.
2. Give each test a count of unfinished dependencies. Tests with a
   count of zero go on the ready queue.
3. A free worker takes the highest-priority ready test whose `slots` fit
   in the free workers and whose `lock` is free.
4. On **pass**: decrement each dependent's count; any that reach zero
   become ready.
   On **fail / crash / timeout**: mark all transitive dependents
   **blocked**; they never run.
   On **skip**: mark all transitive dependents **skipped**, naming the
   test that skipped.
5. Repeat until the queue and the workers are empty.

Workers keep one mutex and condition variable: a worker takes a ready
test under the lock, runs it unlocked, then records the result, prints
its line and releases dependents under the lock. Console output is
therefore never interleaved.

Tests run with the directory holding `hxci.toml` as working directory.
On Windows each test runs in a job object, and on POSIX in its own
process group, so a timeout kills the whole tree. Ctrl+C (SIGINT /
SIGTERM) kills the running tests, marks them `interrupted`, starts
nothing new and exits 130.

Priority is the **critical path**: the test's expected duration plus
the longest such path among the selected tests that depend on it,
computed once per run in reverse topological order. Expected durations
come from `hxci_temp/durations.json` (one second for tests never seen).
Ties go to the test with more selected dependents, then to the lower
test id, so a run with no history is still deterministic.

`durations.json` is rewritten at the end of every run: a test that
passed, failed or timed out stores the mean of its old and new duration
(so one slow run moves it only halfway); other tests keep their old
value. It is written to a temporary file and renamed, so a concurrent
run never reads half a file. Separate `--temp` paths keep separate
histories.

No phases or levels are needed. A narrow root runs alone while the other
workers wait; when it passes, the fan-out fills the pool.

Picking: a free worker walks the ready list from the highest priority
down and skips tests whose lock is held. The first remaining test
starts if its slots fit in the free workers. If they do not, nothing
starts: the free workers are kept for it until enough are free. That is
what stops a many-slot test from starving behind a stream of 1-slot
tests. A lock-blocked test reserves nothing.

Slots: a test with `.slots = k` takes k of the N workers (k clamped to
1..N, so `.slots = 8` under `-j 2` takes 2). `summary.json` shows the
clamped value.

Locks: a lock is a name. Tests holding the same lock never overlap. Use
it for hardware (`fxpak`), fixed ports, GPU contexts, shared files.

When nothing runs, every slot is free and no lock is held, so the best
ready test can always start: picking never deadlocks.

`hxci run --inproc <selector...>` hands the selection to its binary's
own standalone runner, in one process with the console attached, for
debugging. The harness runs the dependencies that live in the same
binary. A selection spanning two binaries is an error.

---

## 8. Temp directories and runs

```
<--temp, default: cwd>/hxci_temp/
  last_run.txt                  name of the latest run directory
  runs/
    20261217-143022-517-a3f1/   one per run: date, time, ms, random
      running.lock              present while the run is going
      summary.json              results; written at the end
      junit.xml                 the same results as JUnit XML
      net/net_init/
        out/                    HXCI_TEST_DIR
        log.txt                 captured stdout + stderr
        events.jsonl            HXCI_EVENTS
      net/net_roundtrip/ ...
  durations.json                expected test durations (§7)
  cache/                        see §10
  tmp/                          scratch (binary listings during discovery)
  pinned.txt                    pinned run names, one per line
```

Run names sort by time, so "newest" means "last by name".

Retention:

- `--keep-runs N` (default 5) runs are kept. Old runs are deleted at the
  start of a run, *after* the new run directory exists, counting it.
- A run with `running.lock` is never deleted: either it is still going,
  or it crashed and is worth looking at. `hxci clean` (or `--stale`)
  removes those whose process is gone (the lock holds the process id;
  a shared temp folder seen from another machine would need care).
- `hxci pin <run>` / `unpin`: pinned runs are kept and do not count
  toward N.
- `--keep-runs 0` keeps everything (cleanup is the caller's problem).
- Within a run, the `out/` directories of passed tests are deleted at
  the end unless `--keep-outputs`; logs and events always stay. Failed
  and blocked tests keep everything.

Separating nightly from on-demand runs is the caller's choice. Point
them at different `--temp` paths and each keeps its own N runs.

When hxci creates `hxci_temp/`, it asks `git check-ignore -q` about it
(from the `hxci.toml` directory) and warns if it is in a git work tree
and not ignored. Only then, so the warning comes once; quiet when git is
missing or there is no work tree.

`hxci runs` lists the kept runs, newest first, with state (`running`,
`stale`, `pinned`) and results. `hxci pin [run]` (default: the latest)
and `hxci unpin <run>` take a run's name or a unique prefix of it.
`hxci clean --cache` empties `cache/`; `hxci clean --all` removes every
run that is neither pinned nor running, the cache, `durations.json` and
scratch files. Pinned and running runs always stay.

Test names are restricted to `[A-Za-z0-9_.-]`, at most 64 characters,
so they are safe as directory names everywhere.

**Long paths on Windows.** Run files sit several folders deep under
`--temp`, so they easily pass Windows' old 260-character limit
(`MAX_PATH`). Every file call in hxci goes through `plat_win32.c`, which
turns the path into an absolute wide path with the `\\?\` prefix
(`\\?\UNC\` for shares; devices such as `NUL` are left alone) and uses
the wide (`W`) API. hxci's own `fopen`/`remove` calls go through
`plat_fopen`/`plat_remove` for the same reason. This needs no registry
setting or manifest. `hxtests.h` does the same for its events file and
for test code through `hxtests_fopen` / `hxtests_mkdir` (§5), and Rust's
standard library handles long paths itself. Not covered: a test binary
itself stored past the limit (`CreateProcess`), and hxci started from
such a folder.

**Text on Windows is UTF-8.** hxci reads its command line, environment
and working folder through the wide API and keeps everything as UTF-8,
which is also what git (`-z`), `hxci.toml` and MSVC's dependency JSON
use. It passes the environment to tests as wide text, and the C harness
reads it back as UTF-8, so a `--temp` or test folder named in any
script works whatever the ANSI code page. Text that is not valid UTF-8
(a depfile written in the ANSI code page, say) is read in the ANSI code
page instead. The console is switched to UTF-8 while hxci runs.

---

## 9. Configuration and the impact graph

`hxci.toml` at the repo root (found by walking up from cwd, or
`--config`):

```toml
temp = "build"                  # optional default for --temp
keep_runs = 5
jobs = 8                        # optional default for -j
cache = true                    # result cache on (default)
cache_max_mb = 2048             # result cache size limit (default)
cache_days = 30                 # drop entries unused this long (default)

[[binaries]]
glob = "build/tests/run_tests*"     # test binaries to discover
depfiles = "build/obj/**/*.d"       # dependency files for those binaries

[[binaries]]
glob = "target/debug/hxtests-*"
depfiles = "target/debug/deps/*.d"  # rustc dep-info
```

Supported TOML: comments, top-level keys, `[[binaries]]` tables, basic
and literal strings, integers, booleans. Unknown keys are errors, to
catch typos. A glob match counts as a binary only if it is executable
(on Windows: ends in `.exe`). Relative paths in the file are relative to
the file; `--config` and `--temp` on the command line are relative to
where hxci was started.

**Discovery and graph cache** (`cache/graph.json`, milestone 4). For
each binary, hxci records size, mtime (nanoseconds where the system has
them), SHA-256 and its `--hxci-list` output. A binary whose size and
mtime are unchanged is neither hashed nor listed again; one whose size
or mtime changed is re-hashed, and re-listed only if the hash differs.
As in git, a binary whose mtime is within 2 s of when `graph.json` was
written is "racily clean" and is re-hashed anyway, so a rebuild inside
one timestamp tick is not missed. The merged test graph is validated
(unique ids, known dependencies, no cycles) on every run; this is
cheap. The graph cache is used even with `cache = false`. `graph.json`
records the hxci version that wrote it, and a file from any other
version is ignored, so every binary is listed again after an upgrade.

**Impact graph** (milestone 4). Only `affected` and `run --affected`
look at depfiles; a plain `run` or `list` never does. The depfiles of
each `[[binaries]]` table are understood in two forms:

- Make syntax as gcc/clang `-MD` and rustc `--emit=dep-info` write it:
  `targets: prerequisites`, backslash-newline continuations, `\ ` for a
  space, `$$`, `#` comments. A word ending in `:` ends the targets, so
  `C:/x.c` stays one name; other backslashes are kept (Windows paths).
- MSVC `/sourceDependencies` JSON (a file starting with `{`): `Source`
  and `Includes`.

A rule whose target is one of the binaries (the same path, with or
without `.exe`) counts for that binary only. Any other rule (an object
file, an MSVC JSON file) counts for every binary of its table, so one
table per binary gives precise results. Relative paths in depfiles are
relative to the `hxci.toml` directory, and on Windows comparison
ignores case.

A test is affected when an input of its binary changed, the binary
itself is among the changed files, or one of its `.inputs` patterns
matches a changed file. Everything that depends on an affected test is
affected too, across binaries. A binary no depfile speaks for has
unknown inputs, so all its tests count as affected (hxci prints a note
saying so); missing data never hides a test.

**Depfile cache** (`cache/impact.txt`). Parsed depfiles are kept in a
line-based file (not JSON, so loading it is cheap): a table of every
path, each stored once, then each depfile's size, mtime and rules as
path numbers. A depfile whose size and mtime match its entry is not
read; a new or changed one is parsed, a removed one is dropped, and the
file is rewritten only when one of those happened. The 2 s rule of
`graph.json` applies, so a depfile rewritten inside one timestamp tick
is read again. A damaged cache is ignored. Sizes and times come from
one `stat` per depfile rather than the directory listing, because NTFS
directory entries can lag behind the file.

Measured on a synthetic tree of 2000 depfiles (31 MB, 300 of 3000
headers each): `affected` took about 920 ms reading every depfile on
Windows (15 s with a cold disk cache) and about 150 ms from the cache,
of which about 85 ms is the 2000 timestamp checks. On Linux (WSL,
ext4): about 740 ms parsing, 35 ms from the cache, 66 ms with one
depfile changed.

Changed files come from `--changed FILE` (one path a line, relative to
the `hxci.toml` directory, for CI systems that know their own diff) or
from git, run in the `hxci.toml` directory: `git diff --name-only
--relative -z <rev> --` (default `HEAD`: uncommitted changes) plus `git
ls-files --others --exclude-standard -z` (new files that are not
ignored). Besides these and the one-time `git check-ignore` (§8), hxci
calls no git command.

---

## 10. Result cache

Built in milestone 4. A test is not run but reported `cached` when its
key matches an earlier pass. A skip is never stored: whether a test can
run depends on the machine, which the key does not cover. The key is the SHA-256 of these lines:

```
hxci-key 1
binary <SHA-256 of the test binary>
test <id>
assert <--assert mode, or "default">
input <path relative to hxci.toml> <SHA-256>   (per .inputs match, sorted;
                                               "<pattern> none" if none)
dep <key of each dependency, in declared order>
```

Including the dependencies' keys means any change upstream invalidates
everything downstream. Keys are computed in topological order at the
start of a run.

`cache/results/<key>.json` stores id, duration, whether outputs were
kept, and the run it came from. For tests with `.outputs = true`,
`cache/outputs/<key>/` stores a copy of the `out/` directory, written
before the result (and renamed into place) so a result never points at
outputs that are not there. When such a test is skipped, its stored
copy is copied into the new run, so dependents still find
`HXCI_DEP_DIR_*`. If the stored copy is missing, the test runs again.

A hit rewrites the result file, so its time records when it was last
used. At the end of each run the cache is trimmed: entries unused for
`cache_days` go, then the least recently used until the whole cache is
at most `cache_max_mb`. Output directories with no result that are more
than an hour old (left by an interrupted store) go too. Trimming is
independent of run retention.

`cache = false` in `hxci.toml` turns the result cache off. `--no-cache`
runs every test but still stores passes, so the next run benefits.
`hxci clean --cache` (milestone 6) empties it.

Failures are never cached. A cached test does not update
`durations.json`.

---

## 11. Command line

Everything below is built (milestone 6).

```
hxci list [selector...]           tests and their deps
hxci graph [selector...] [--dot]  dependency closure in run order, with
                                  depth; --dot: Graphviz, one cluster
                                  per suite, coloured by the last run
hxci run [selector...]            run selection + dependencies
    -j N                          workers (default: logical CPUs)
    --affected                    select tests affected by changes
    --since <rev>                 changes: git diff <rev> + untracked
    --changed <file>              changes: listed in a file
    --temp <path>                 parent of hxci_temp (default: cwd)
    --keep-runs N                 default 5
    --keep-outputs                keep out/ of passed tests
    --no-cache                    run everything (passes still stored)
    --inproc                      selection in one process (one binary)
    --assert <mode>               override assert mode
    --junit <file>                also write JUnit XML
    --json                        summary JSON to stdout, lines to stderr
    --events <file>               progress as JSON lines while the run goes
    --fail-fast                   stop scheduling after first failure
    --strict                      a FLAKY test fails the run
hxci affected [--since <rev> | --changed <file>] [selector...]
                                  affected ids on stdout, run nothing
hxci runs                         kept runs, state, results
hxci pin [run] | unpin <run>      name, unique prefix, or "last"
hxci clean [--stale] [--cache] [--all]
```

Selectors: a test id (`net/net_roundtrip`), a bare name (in any suite),
a suite (`net/`), or a glob (`net/*trip*`, matched against the id). A
selector that matches nothing is an error.

Exit codes: `0` all selected tests passed, were cached, were flaky or
were skipped; `1` any test failed, crashed, timed out, could not run, was
blocked or not run, or was flaky under `--strict`; `2`
configuration, graph, or internal error, or the `--junit` file could not
be written; `130` interrupted.

`summary.json` (also what `--json` prints): `hxci` version, `run` name,
`dir`, `jobs`, `ms`, `exit`, `counts` per status, and `tests`, one
object a line, in discovery order: `id`, `status`, `ms`, `start_ms` and
`end_ms` (from the start of the run; null when it never ran), `detail`,
`suite`, `name`, `file`, `line`, `binary`, `attempts`, `slots`, `lock`,
`key` and `report`
(the lines printed under a result that is not a pass).

Events (`--events FILE`, for a CI server or dashboard that shows a run
while it goes): one JSON object a line, each flushed as it is written, so
the file can be followed from another process. Every line has `ev` and
`t`, milliseconds since the run started:

```json
{"ev":"run","t":0,"hxci":"0.8","run":"20261221-...","dir":"...","jobs":2,"tests":["alpha/fails","alpha/after_fail","beta/plain"]}
{"ev":"start","t":0,"id":"alpha/fails","slots":1}
{"ev":"retry","t":40,"id":"sched/flaky_ok","attempt":2,"of":2,"status":"fail","detail":"1 of 1 checks failed"}
{"ev":"end","t":6,"id":"alpha/fails","status":"fail","ms":6,...}
{"ev":"done","t":6,"ms":6,"exit":1,"counts":{"pass":1,...}}
```

- `run` comes first and names every selected test, in `summary.json`'s
  order.
- `start`: a worker took the test. A cached test starts too, and ends
  `cached` at once.
- `retry`: an attempt failed (`status`, `detail`) and the test runs again
  as attempt `attempt` of `of`.
- `end`: every selected test gets exactly one, with the same fields as its
  entry in `summary.json`. Blocked, skipped-by-dependency and not-run
  tests end without starting.
- `done` comes last, with the exit code and counts of `summary.json`. A
  `run --affected` that finds nothing to run writes only `done`.

The file is opened (and emptied) before anything runs, so a path that
cannot be written is exit 2 with no run started. `--events` goes with
`run`, not with `--inproc`.

JUnit: one `<testsuite>` per suite. FAIL is `<failure>`; CRASH, TIMEOUT,
ERROR and STOPPED are `<error type="crash|timeout|error|interrupted">`;
BLOCKED, SKIP and not-run tests are `<skipped>` (a skip's message is
its reason); FLAKY is a passing
`<testcase>` holding `<flakyFailure type="fail|crash|timeout">` with the
first failure. The report lines (asserts,
notes, log tail) are the element's text. Characters XML 1.0 cannot hold
are dropped.

Console output: one line per finished test (`PASS`, `CACHED`, `FLAKY`,
`SKIP`, `FAIL`, `CRASH`, `TIMEOUT`, `ERROR`, `BLOCKED`, `STOPPED`) with
duration; `SKIP    gpu/h264 (no display)` gives the test's reason, and
its notes follow; `CACHED  net/net_init (passed in run <name>, 14 ms)` names the
run whose pass it reused, and `FLAKY   net/roundtrip (passed on attempt
2 of 3, 85 ms)` is followed by how attempt 1 failed. A test that failed
every attempt says so: `(1 of 3 checks failed; failed all 3 attempts)`.
Failures print their assert events and notes, then the last 20 lines of
`log.txt`. Then a summary and the run directory:

```
FAIL    alpha/fails (1 of 3 checks failed, 14 ms)
        tests/runner/r_alpha.c:98: check failed: 1 + 1 == 3 [2 vs 3]
BLOCKED alpha/after_fail (alpha/fails failed)
CRASH   alpha/crashes (signal 11, 6 ms)
        output:
        | about to crash
TIMEOUT alpha/hangs (killed after 300 ms)
hxci: 8 passed, 1 failed, 1 crashed, 1 timed out, 2 blocked (0.4 s, 4 jobs)
run: /repo/hxci_temp/runs/20261217-104156-985-7f8b
```

How a test's end is classified: exit 0 with an `end` pass event is
PASS; exit 1 with an `end` fail event is FAIL; exit 2 is ERROR (harness
error); exit 0 or 1 without an `end` event is ERROR (not an hxtests
binary?); anything else (a signal, a Windows exception code, another
exit code) is CRASH.

---

## 12. CI integration

A CI server, nightly script, or git hook needs only:

1. Build the test binaries.
2. `hxci run --junit results.xml --temp <job-specific path>` (or with
   `--affected --since <base>` for pre-merge).
   Add `--events <file>` to follow the run while it goes.
3. Use the exit code and JUnit file; archive the run directory on
   failure.

Commit batching ("wait a few minutes and test the tip of several
commits"), nightly scheduling, and notifications stay in the CI server.

### hxci's own CI

`.github/workflows/ci.yml` runs `build.sh` on Linux (gcc and clang),
macOS (clang) and Cygwin (Cygwin's own gcc and Rust, the
`x86_64-pc-cygwin` target), and `build.ps1` on Windows (MinGW gcc and
MSVC builds of hxci, Rust from the runner: the MSVC target), on every
push and pull request. Every job has Rust and git, so the Rust, libtest,
`--since` and `.gitignore` checks run too: 85 harness and 385 runner
checks in every job (83 harness checks for the MSVC build).

Each job also runs `tests/debugger/`: a C and a Rust test with one
failing check, run under a real debugger with no `--assert` flag (gdb on
Linux and Cygwin, lldb on macOS, cdb on Windows with an MSVC build). It
passes only when the debugger stopped with the failing check's own line
on the stack.

macOS note: `hxtests.h` detects a debugger with `sysctl`, which needs
BSD types that `_POSIX_C_SOURCE` / `_XOPEN_SOURCE` hide. In a file
that defines either without `_DARWIN_C_SOURCE`, the check is left out
and break mode behaves like print.

---

## 13. Milestones

1. **C harness** (DONE 2026-12-17): `hxtests.h` registration
   (GCC/Clang/MSVC), asserts and modes, standalone in-process runner,
   `--hxci-list` / `--hxci-run` protocol. Self-tests pass on MinGW gcc 16
   (`-std=c99 -Wpedantic -Werror`) and MSVC 14.50 (default C mode, `/W4
   /WX /O2 /Gw /OPT:REF`). Since milestone 2 also on Linux (Ubuntu gcc
   15, via WSL) and Cygwin gcc 13. macOS (clang) since the CI of 2026-12-19.
2. **Runner core** (DONE 2026-12-17): config, discovery, graph
   validation, ready-queue scheduler with `-j`, child processes with
   timeouts and crash capture, temp layout and retention, console output,
   `summary.json`, exit codes, `--fail-fast`, `--inproc`, Ctrl+C. Self-
   tests (`tests/runner/check_runner.c`, 74 checks) pass with MinGW gcc
   16, MSVC 14.50, Linux gcc 15 and Cygwin gcc 13; 15 repeated `-j 16`
   runs gave identical results on Windows and Linux. Deferred: the
   graph cache (milestone 4), `\\?\` long paths on Windows, the
   `.gitignore` warning (milestone 6).
3. **Slots, locks, critical-path priority**, JUnit and JSON output (DONE
   2026-12-17). Recorded durations in `durations.json`; start and end
   times per test in `summary.json`. `tests/runner/r_sched.c` checks
   locks, slot reservation, slot clamping, the critical path and
   learned durations from those times; each check was confirmed to fail
   against a scheduler with that feature removed. `check_runner` (115
   checks) passes with MinGW gcc 16, MSVC 14.50, Linux gcc 15 and Cygwin
   gcc 13, and 10 of 10 repeated runs passed on Windows and on Linux.
4. **Impact graph and result cache** (DONE 2026-12-17): SHA-256
   (`src/sha256.c`, checked against the FIPS test vectors), discovery
   cache, depfile parsing (Make and MSVC JSON), `affected` / `run
   --affected` with `--since` and `--changed`, result cache with stored
   outputs, LRU and age trimming, `cache` / `cache_max_mb` / `cache_days`
   settings, depfile cache. `check_runner` grew to 223 checks, including git `--since`
   checks in a scratch repository; each new cache and impact check was
   confirmed to fail against a build with that feature removed. Passes
   with MinGW gcc 16, MSVC 14.50, Linux gcc 15 and Cygwin gcc 13, and
   on reruns with no cleanup in between.
5. **Rust crate** (built 2026-12-17): `hxtests` + `hxtests-macros`,
   no dependencies; attribute, constructor-section registry, asserts,
   panics, protocol, standalone runner, crash line. Fixtures in
   `rust/fixtures` (`run_tests_rs` with a test that depends on a C test
   and reads its output, `run_tests_rscrash`, `run_tests_rscycle`);
   `check_runner` runs 43 Rust checks when cargo is found, 266 in all.
   Verified with Rust 1.95 from MSYS2 UCRT64 (`x86_64-pc-windows-gnu`,
   registration through `.CRT$XCU`; run by both the gcc and MSVC builds
   of hxci) and Rust 1.91 on Cygwin (`x86_64-pc-cygwin`, `.ctors`). Not
   yet verified then: the MSVC, Linux and Apple targets; all three pass
   in CI since 2026-12-19 (`.CRT$XCU`, `.init_array`,
   `__mod_init_func`). On Windows,
   `std::process::abort` is a fail-fast exit, not a signal: standalone
   prints no `CRASH` line, and hxci reports `CRASH` from the exit code.
   The C-to-Rust test caught a real difference worth knowing: C files
   written in text mode end lines in `\r\n` on Windows, which Rust
   reads as is.
6. **Polish** (DONE 2026-12-19): `graph` / `graph --dot`, `runs`,
   `pin` / `unpin`, `clean`, the `.gitignore` warning, and plain cargo
   test binaries (`kind = "libtest"`, §4.4). `check_runner`: 325 checks
   with Rust (Windows gcc and MSVC hxci, Cygwin), 262 without (Linux).
   Long paths on Windows (§8) followed on 2026-12-19: `check_runner`
   runs C and Rust tests, the cache and `clean` under a `--temp` whose
   files are well past 260 characters (failed before the change);
   340 checks on Windows and Cygwin, 274 on Linux.
   UTF-8 paths on Windows and `hxtests_fopen` / `hxtests_mkdir` followed
   the same day: C and Rust tests run with their run folder named in
   Greek and Chinese, and the C fixtures open files in deep folders; 380
   checks. The checks fail against builds of hxci or the harness that
   convert in the ANSI code page.

7. **Retries** (DONE 2026-12-19, §14): `.retries` (C) / `retries`
   (Rust), the `FLAKY` status, `--strict`, attempts in `summary.json`,
   `<flakyFailure>` in JUnit, `log.N.txt` / `events.N.jsonl` per attempt;
   standalone runs do not retry. `check_runner` 367 checks (299 without
   Rust); the retry, no-cache-for-flaky and `--strict` checks each fail
   against a build with that rule removed.

8. **Skips** (DONE 2026-12-20): `hxtests_skip(fmt, ...)` in the C
   harness and `skip!` in Rust, the `skip` end status, `SKIP` (not a failure, dependents
   skipped too, never cached, does not stop `--fail-fast`); the old
   "skipped" for tests a stopped run never started is now `not run`
   (`notrun` in `summary.json`). `check_runner` 412 checks.

9. **Progress events** (DONE 2026-12-21): `--events FILE` (§11): `run`,
   `start`, `retry`, `end` and `done` lines as they happen, for a CI
   server's live view; `end` shares `summary.json`'s fields through one
   writer. `check_runner` 438 checks.

The runner itself is written in C (it must build wherever the C harness
does, with no extra toolchain).

---

## 14. Settled questions

Decided 2026-12-19. They were open questions until then.

**Impact granularity: per binary, for good.** A change to any input of
a binary affects all its tests. Per-test impact would need each test's
own call graph, which no compiler writes out, and a wrong guess there
silently skips a test that should have run: the one mistake `affected`
must never make. The cheap fix for a large binary is to split it (one
test file per binary costs nothing with hxci), and data files already
narrow things per test through `.inputs`.

**Nondeterministic tests: opt-in retries, never silent.** A flaky test
is a bug, but blocking every merge on it until it is fixed is not
realistic. So retries exist, with three rules:

- A test only retries if it says so itself: `.retries = n` (C),
  `retries = n` (Rust), at most 3. There is no command-line or
  `hxci.toml` switch to retry everything; whether a test may be retried
  is a property of the test, visible next to it and in code review.
  Plain cargo test binaries cannot declare it, so never retry.
- A test that fails (or crashes, or times out) and then passes on a
  retry is `FLAKY`, not `PASS`. It counts as passed for its dependents
  and the exit code, but it is printed and counted on its own (`FLAKY
  net/roundtrip (passed on attempt 2 of 3)`, with the first failure's
  asserts and log), listed in `summary.json` with its attempts, and
  written to JUnit as a passing `<testcase>` with a `<flakyFailure>`
  element, which Jenkins and Surefire-style tools read. `--strict`
  turns `FLAKY` into a failure (exit 1) for release builds.
- A flaky pass is never cached, so the next run tries again, and
  `durations.json` records the attempt that passed. Each attempt gets a
  fresh `out/` and its own `log.txt` (`log.2.txt` and so on). A harness
  error (`ERROR`) is never retried.

Built in milestone 7. Run on its own (standalone), a test binary does
not retry: a second attempt in the same process would reuse its state
and hide the failure being debugged.

**Benchmarks: out of scope.** A benchmark wants a quiet machine,
repeated runs, statistics and a baseline to compare against: the
opposite of hxci's parallel, cached, pass/fail model (the cache would
even skip it). Use a benchmark tool for that (Criterion for Rust, a
benchmark harness for C). What hxci does offer: a test may check a
timing threshold, take every worker with `.slots = N` and a `.lock` so
nothing runs beside it, and its duration lands in `summary.json` and
`durations.json`.

**Shared cache: not between live machines.** A cache key starts with
the binary's hash, and two machines only produce the same binary with
bit-identical builds (same paths, compiler, flags, no embedded times),
so sharing mostly misses. Trimming and stale-run detection also assume
one machine: `clean --stale` asks the local system whether a process
id is alive. What does work, because keys are content hashes and a
mismatch is only a miss: saving `hxci_temp/cache/` at the end of a CI
job and restoring it at the start of the next one on the same kind of
runner (with the CI system's own cache step). One `hxci_temp` per
machine; never point two machines at the same `--temp`.
