//! hxtests: the Rust test harness for hxci.
//!
//! A test binary is a `harness = false` target (or any binary) that marks
//! its tests with `#[hxtest]` and ends with `hxtests::main!()`:
//!
//! ```ignore
//! use hxtests::{check_eq, hxtest, require};
//!
//! #[hxtest(outputs)]
//! fn net_init() {
//!     require!(net::open(&hxtests::dir()).is_ok());
//! }
//!
//! #[hxtest(deps = ["net_init"], timeout_ms = 5000)]
//! fn net_roundtrip() {
//!     check_eq!(net::echo(&hxtests::dep_dir("net_init"), 42), 42);
//! }
//!
//! hxtests::main!();
//! ```
//!
//! The binary speaks the same protocol as the C harness (`hxtests.h`), so
//! hxci runs C and Rust tests as one graph and a Rust test may depend on a
//! C test ("suite/name"). Run on its own, the binary runs the named tests
//! (all by default) and their dependencies in one process, which is the
//! way to step through a test in a debugger.
//!
//! `check!` family: record a failure and carry on. `require!` family:
//! record a failure and end the test. A panic that escapes the test also
//! fails it; a panic the test catches itself does not. `skip!` ends a test
//! that cannot run here (no display, no device) as skipped, not passed.
//!
//! No dependencies. Tests are registered before `main` by a pointer in the
//! platform's constructor section (`.init_array`, `.CRT$XCU`, `.ctors` or
//! `__mod_init_func`).

use std::cell::RefCell;
use std::fmt;
use std::fs::{self, File, OpenOptions};
use std::io::Write;
use std::panic::{self, AssertUnwindSafe};
use std::path::PathBuf;
use std::process;
use std::ptr;
use std::sync::atomic::{AtomicPtr, AtomicUsize, Ordering};
use std::sync::Mutex;
use std::time::Instant;

pub use hxtests_macros::hxtest;

const PROTOCOL: u32 = 1;
const NAME_MAX: usize = 64;
const DEFAULT_TIMEOUT_MS: u64 = 60_000;
const MAX_RETRIES: u32 = 3;

/// The `main` of a test binary. `hxtests::main!(suite = "net")` sets the
/// suite; otherwise it is the executable's name without ".exe" and a
/// leading "run_tests_".
#[macro_export]
macro_rules! main {
    () => {
        fn main() {
            ::std::process::exit($crate::__private::run(::core::option::Option::None));
        }
    };
    (suite = $suite:expr $(,)?) => {
        fn main() {
            ::std::process::exit($crate::__private::run(::core::option::Option::Some($suite)));
        }
    };
}

/// Checks a condition; on failure records it and carries on. Returns
/// whether it held.
#[macro_export]
macro_rules! check {
    ($cond:expr $(,)?) => {
        $crate::__private::finish(
            false,
            $crate::__private::check(false, $cond, ::core::stringify!($cond),
                                     ::core::file!(), ::core::line!()),
        )
    };
}

/// Checks `a == b` (PartialEq + Debug); on failure shows both values.
#[macro_export]
macro_rules! check_eq {
    ($a:expr, $b:expr $(,)?) => {
        $crate::__private::finish(
            false,
            $crate::__private::check_eq(
                false, &$a, &$b, true,
                ::core::concat!(::core::stringify!($a), " == ", ::core::stringify!($b)),
                ::core::file!(), ::core::line!()),
        )
    };
}

/// Checks `a != b` (PartialEq + Debug).
#[macro_export]
macro_rules! check_ne {
    ($a:expr, $b:expr $(,)?) => {
        $crate::__private::finish(
            false,
            $crate::__private::check_eq(
                false, &$a, &$b, false,
                ::core::concat!(::core::stringify!($a), " != ", ::core::stringify!($b)),
                ::core::file!(), ::core::line!()),
        )
    };
}

/// Checks `|a - b| <= eps` as f64 (NaN fails).
#[macro_export]
macro_rules! check_near {
    ($a:expr, $b:expr, $eps:expr $(,)?) => {
        $crate::__private::finish(
            false,
            $crate::__private::check_near(
                false, ($a) as f64, ($b) as f64, ($eps) as f64,
                ::core::concat!(::core::stringify!($a), " ~= ", ::core::stringify!($b)),
                ::core::file!(), ::core::line!()),
        )
    };
}

/// Like `check!`, but a failure ends the test.
#[macro_export]
macro_rules! require {
    ($cond:expr $(,)?) => {
        $crate::__private::finish(
            true,
            $crate::__private::check(true, $cond, ::core::stringify!($cond),
                                     ::core::file!(), ::core::line!()),
        )
    };
}

/// Like `check_eq!`, but a failure ends the test.
#[macro_export]
macro_rules! require_eq {
    ($a:expr, $b:expr $(,)?) => {
        $crate::__private::finish(
            true,
            $crate::__private::check_eq(
                true, &$a, &$b, true,
                ::core::concat!(::core::stringify!($a), " == ", ::core::stringify!($b)),
                ::core::file!(), ::core::line!()),
        )
    };
}

/// Like `check_ne!`, but a failure ends the test.
#[macro_export]
macro_rules! require_ne {
    ($a:expr, $b:expr $(,)?) => {
        $crate::__private::finish(
            true,
            $crate::__private::check_eq(
                true, &$a, &$b, false,
                ::core::concat!(::core::stringify!($a), " != ", ::core::stringify!($b)),
                ::core::file!(), ::core::line!()),
        )
    };
}

/// Like `check_near!`, but a failure ends the test.
#[macro_export]
macro_rules! require_near {
    ($a:expr, $b:expr, $eps:expr $(,)?) => {
        $crate::__private::finish(
            true,
            $crate::__private::check_near(
                true, ($a) as f64, ($b) as f64, ($eps) as f64,
                ::core::concat!(::core::stringify!($a), " ~= ", ::core::stringify!($b)),
                ::core::file!(), ::core::line!()),
        )
    };
}

/// A free-form note, formatted like `format!`: an event under hxci, a
/// printed line otherwise.
#[macro_export]
macro_rules! note {
    ($($arg:tt)*) => {
        $crate::__private::note(::std::format!($($arg)*))
    };
}

/// Ends the test as skipped, formatted like `format!` for the reason: for a
/// test that cannot run on this machine, so it says so instead of passing
/// with nothing checked. Not a failure; the tests that depend on it are
/// skipped too. A check that failed before it still fails the test.
/// Panics outside a test.
#[macro_export]
macro_rules! skip {
    ($($arg:tt)*) => {
        $crate::__private::skip(::std::format!($($arg)*))
    };
}

/// This test's output directory: `HXCI_TEST_DIR` under hxci, otherwise
/// `hxci_temp/standalone/<suite>/<name>` (created, and reused between
/// standalone runs).
pub fn dir() -> PathBuf {
    let mut state = lock();
    let current = match state.current {
        Some(test) => test,
        None => panic!("hxtests::dir() called outside a test"),
    };
    if let Some(dir) = &state.dir {
        return dir.clone();
    }
    let env = if state.action == Action::HxciRun {
        std::env::var("HXCI_TEST_DIR").ok().filter(|v| !v.is_empty())
    } else {
        None
    };
    let dir = match env {
        Some(path) => PathBuf::from(path),
        None => {
            let path = PathBuf::from(format!(
                "hxci_temp/standalone/{}/{}",
                state.suite_of(current),
                current.name
            ));
            let _ = fs::create_dir_all(&path);
            path
        }
    };
    state.dir = Some(dir.clone());
    dir
}

/// The output directory of a declared dependency ("name" or "suite/name").
/// Asking for a test that is not a declared dependency fails the test.
pub fn dep_dir(dep: &str) -> PathBuf {
    let (want, current, hxci) = {
        let state = lock();
        let current = match state.current {
            Some(test) => test,
            None => panic!("hxtests::dep_dir() called outside a test"),
        };
        (
            qualify(state.suite_of(current), dep),
            current,
            state.action == Action::HxciRun,
        )
    };
    let declared = {
        let state = lock();
        current
            .deps
            .iter()
            .any(|d| qualify(state.suite_of(current), d) == want)
    };
    if !declared {
        let expr = format!("hxtests::dep_dir({:?}): not a declared dependency", dep);
        __private::finish(true, __private::check(true, false, &expr, current.file, current.line));
    }
    let (suite, name) = want.split_once('/').unwrap_or(("", &want));
    if hxci {
        if let Ok(path) = std::env::var(format!("HXCI_DEP_DIR_{}__{}", suite, name)) {
            if !path.is_empty() {
                return PathBuf::from(path);
            }
        }
    }
    PathBuf::from(format!("hxci_temp/standalone/{}", want))
}

// -- registry ---------------------------------------------------------------

/// What `#[hxtest]` records about a test. Zero means default.
#[doc(hidden)]
pub struct Test {
    pub name: &'static str,
    pub func: fn(),
    pub file: &'static str,
    pub line: u32,
    pub suite: Option<&'static str>,
    pub deps: &'static [&'static str],
    pub timeout_ms: u64,
    pub slots: u32,
    pub lock: Option<&'static str>,
    pub outputs: bool,
    pub inputs: &'static [&'static str],
    /// Extra attempts hxci may make after a failure, 0 to 3. Run on its
    /// own, a binary does not retry.
    pub retries: u32,
}

/// A registry entry: a test and the link to the next one. Registration
/// runs before `main`, so it allocates nothing and takes no locks.
#[doc(hidden)]
pub struct Node {
    test: Test,
    next: AtomicPtr<Node>,
}

impl Node {
    pub const fn new(test: Test) -> Self {
        Node {
            test,
            next: AtomicPtr::new(ptr::null_mut()),
        }
    }
}

static HEAD: AtomicPtr<Node> = AtomicPtr::new(ptr::null_mut());

fn register(node: &'static Node) {
    let me = node as *const Node as *mut Node;
    let mut head = HEAD.load(Ordering::Acquire);
    loop {
        node.next.store(head, Ordering::Relaxed);
        match HEAD.compare_exchange_weak(head, me, Ordering::AcqRel, Ordering::Acquire) {
            Ok(_) => return,
            Err(now) => head = now,
        }
    }
}

/// Every registered test, in source order (file, then line).
fn collect() -> Vec<&'static Test> {
    let mut tests = Vec::new();
    let mut node = HEAD.load(Ordering::Acquire);
    while !node.is_null() {
        // SAFETY: only `&'static Node`s are ever linked in.
        let node_ref: &'static Node = unsafe { &*node };
        tests.push(&node_ref.test);
        node = node_ref.next.load(Ordering::Acquire);
    }
    tests.sort_by(|a, b| (a.file, a.line, a.name).cmp(&(b.file, b.line, b.name)));
    tests
}

// -- state ------------------------------------------------------------------

#[derive(Clone, Copy, PartialEq, Eq)]
enum Mode {
    Unset,
    Break,
    Print,
    Log,
    Count,
}

#[derive(Clone, Copy, PartialEq, Eq)]
enum Action {
    Run,
    List,
    HxciList,
    HxciRun,
    Help,
}

struct State {
    suite: String,
    mode: Mode,
    action: Action,
    debugger: bool,
    events: Option<File>,
    current: Option<&'static Test>,
    checks: u32,
    failed: u32,
    skip: Option<String>,
    dir: Option<PathBuf>,
}

impl State {
    fn suite_of<'a>(&'a self, test: &'a Test) -> &'a str {
        test.suite.unwrap_or(&self.suite)
    }
}

static STATE: Mutex<State> = Mutex::new(State {
    suite: String::new(),
    mode: Mode::Unset,
    action: Action::Run,
    debugger: false,
    events: None,
    current: None,
    checks: 0,
    failed: 0,
    skip: None,
    dir: None,
});

fn lock() -> std::sync::MutexGuard<'static, State> {
    // A panic while the lock was held must not end the run.
    STATE.lock().unwrap_or_else(|e| e.into_inner())
}

/// The payload `require!` and `skip!` unwind with; not a panic of the
/// test's own.
struct Stop;

thread_local! {
    /// Where and why the last panic on this thread happened.
    static LAST_PANIC: RefCell<Option<(String, u32, String)>> = const { RefCell::new(None) };
}

fn fatal(message: impl fmt::Display) -> ! {
    let _ = std::io::stdout().flush();
    eprintln!("hxtests: error: {}", message);
    process::exit(2);
}

fn qualify(suite: &str, name: &str) -> String {
    if name.contains('/') {
        name.to_string()
    } else {
        format!("{}/{}", suite, name)
    }
}

fn json_str(out: &mut String, text: Option<&str>) {
    let text = match text {
        Some(t) => t,
        None => {
            out.push_str("null");
            return;
        }
    };
    out.push('"');
    for c in text.chars() {
        match c {
            '"' => out.push_str("\\\""),
            '\\' => out.push_str("\\\\"),
            '\n' => out.push_str("\\n"),
            '\r' => out.push_str("\\r"),
            '\t' => out.push_str("\\t"),
            c if (c as u32) < 0x20 => out.push_str(&format!("\\u{:04x}", c as u32)),
            c => out.push(c),
        }
    }
    out.push('"');
}

fn write_event(state: &mut State, line: &str) {
    if let Some(events) = state.events.as_mut() {
        let _ = events.write_all(line.as_bytes());
        let _ = events.flush();
    }
}

// -- platform ---------------------------------------------------------------

#[cfg(any(windows, target_os = "cygwin"))]
fn debugger_present() -> bool {
    #[link(name = "kernel32")]
    extern "system" {
        fn IsDebuggerPresent() -> i32;
    }
    // SAFETY: no arguments, no preconditions.
    unsafe { IsDebuggerPresent() != 0 }
}

#[cfg(any(target_os = "linux", target_os = "android"))]
fn debugger_present() -> bool {
    fs::read_to_string("/proc/self/status")
        .ok()
        .and_then(|s| {
            s.lines()
                .find_map(|l| l.strip_prefix("TracerPid:").map(|v| v.trim().to_string()))
        })
        .map(|pid| pid != "0")
        .unwrap_or(false)
}

#[cfg(target_vendor = "apple")]
fn debugger_present() -> bool {
    // sysctl(KERN_PROC_PID) fills a struct kinfo_proc: 648 bytes on every
    // 64-bit Apple target, with kp_proc.p_flag (an i32) at offset 32.
    const CTL_KERN: i32 = 1;
    const KERN_PROC: i32 = 14;
    const KERN_PROC_PID: i32 = 1;
    const P_TRACED: i32 = 0x800;
    const SIZE: usize = 648;
    const P_FLAG: usize = 32;
    extern "C" {
        fn sysctl(name: *mut i32, namelen: u32, oldp: *mut u8, oldlenp: *mut usize,
                  newp: *mut u8, newlen: usize) -> i32;
    }
    let mut mib = [CTL_KERN, KERN_PROC, KERN_PROC_PID, std::process::id() as i32];
    let mut info = [0u8; SIZE];
    let mut size = SIZE;
    // SAFETY: mib holds 4 ints; info and size describe a writable buffer
    // that sysctl fills up to size bytes; no new value is set.
    let rc = unsafe {
        sysctl(mib.as_mut_ptr(), 4, info.as_mut_ptr(), &mut size, std::ptr::null_mut(), 0)
    };
    if rc != 0 || size < P_FLAG + 4 {
        return false;
    }
    let flag = i32::from_ne_bytes([info[P_FLAG], info[P_FLAG + 1], info[P_FLAG + 2],
                                   info[P_FLAG + 3]]);
    flag & P_TRACED != 0
}

#[cfg(not(any(windows, target_os = "cygwin", target_os = "linux", target_os = "android",
              target_vendor = "apple")))]
fn debugger_present() -> bool {
    false
}

/// Stops in the debugger. One step out returns to the failing assert.
#[inline(always)]
fn debug_break() {
    #[cfg(any(target_arch = "x86", target_arch = "x86_64"))]
    // SAFETY: a breakpoint trap, only reached with a debugger attached.
    unsafe {
        // The nop keeps the program counter inside the caller's line.
        std::arch::asm!("int3", "nop");
    }
    #[cfg(target_arch = "aarch64")]
    // SAFETY: as above.
    unsafe {
        std::arch::asm!("brk #0xf000");
    }
}

// Crash reporting: a fatal signal prints "CRASH   <id> (signal N)" before
// the process dies of it, as the C harness does. The id is kept in a
// static buffer so the handler touches no locks.
static CRASH_ID: [AtomicUsize; 32] = [const { AtomicUsize::new(0) }; 32];
static CRASH_LEN: AtomicUsize = AtomicUsize::new(0);

fn set_crash_id(id: &str) {
    let bytes = id.as_bytes();
    // Ids are at most 129 bytes; the handler's buffer has room for 160.
    let len = bytes.len().min(160);
    let width = std::mem::size_of::<usize>();
    for (i, slot) in CRASH_ID.iter().enumerate() {
        let mut word = [0u8; 8];
        for k in 0..width {
            if let Some(b) = bytes.get(i * width + k) {
                word[k] = *b;
            }
        }
        slot.store(usize::from_le_bytes(word[..width].try_into().unwrap()), Ordering::Relaxed);
    }
    CRASH_LEN.store(len, Ordering::Release);
}

mod crash {
    use super::*;

    #[cfg(windows)]
    mod sys {
        pub const SIGNALS: [i32; 4] = [11, 4, 8, 22];
        extern "C" {
            #[link_name = "_write"]
            pub fn write(fd: i32, buf: *const u8, count: u32) -> i32;
        }
        pub type Count = u32;
    }

    #[cfg(not(windows))]
    mod sys {
        pub const SIGNALS: [i32; 4] = [11, 4, 8, 6];
        extern "C" {
            pub fn write(fd: i32, buf: *const u8, count: usize) -> isize;
        }
        pub type Count = usize;
    }

    extern "C" {
        fn signal(signum: i32, handler: usize) -> usize;
        fn raise(sig: i32) -> i32;
    }

    const SIG_DFL: usize = 0;

    fn put(bytes: &[u8]) {
        // SAFETY: writes a valid buffer to stdout; async-signal-safe.
        unsafe {
            sys::write(1, bytes.as_ptr(), bytes.len() as sys::Count);
        }
    }

    extern "C" fn on_signal(sig: i32) {
        let len = CRASH_LEN.load(Ordering::Acquire);
        if len > 0 {
            let width = std::mem::size_of::<usize>();
            let mut buf = [0u8; 256];
            let mut n = 0;
            for b in b"CRASH   " {
                buf[n] = *b;
                n += 1;
            }
            for i in 0..len {
                let word = CRASH_ID[i / width].load(Ordering::Relaxed).to_le_bytes();
                buf[n] = word[i % width];
                n += 1;
            }
            for b in b" (signal " {
                buf[n] = *b;
                n += 1;
            }
            let mut digits = [0u8; 4];
            let mut d = 0;
            let mut value = sig.unsigned_abs();
            loop {
                digits[d] = b'0' + (value % 10) as u8;
                d += 1;
                value /= 10;
                if value == 0 || d == digits.len() {
                    break;
                }
            }
            while d > 0 {
                d -= 1;
                buf[n] = digits[d];
                n += 1;
            }
            buf[n] = b')';
            buf[n + 1] = b'\n';
            put(&buf[..n + 2]);
        }
        // SAFETY: restore the default action and die of the same signal.
        unsafe {
            signal(sig, SIG_DFL);
            raise(sig);
        }
    }

    pub fn catch() {
        let _ = std::io::stdout().flush();
        for sig in sys::SIGNALS {
            // SAFETY: installs a handler that only does async-signal-safe
            // work before re-raising.
            unsafe {
                signal(sig, on_signal as extern "C" fn(i32) as usize);
            }
        }
    }
}

// -- asserts ----------------------------------------------------------------

#[doc(hidden)]
pub mod __private {
    use super::*;

    pub use super::{Node, Test};

    pub fn register(node: &'static Node) {
        super::register(node);
    }

    pub fn run(suite: Option<&str>) -> i32 {
        super::run(suite)
    }

    fn fail(require: bool, expr: &str, a: Option<&str>, b: Option<&str>, file: &str, line: u32) {
        let mut state = lock();
        state.failed += 1;
        match state.mode {
            Mode::Count => {}
            Mode::Log if state.events.is_some() => {
                let mut text = String::from("{\"ev\":\"assert\",\"kind\":");
                json_str(&mut text, Some(if require { "require" } else { "check" }));
                text.push_str(",\"file\":");
                json_str(&mut text, Some(file));
                text.push_str(&format!(",\"line\":{},\"expr\":", line));
                json_str(&mut text, Some(expr));
                text.push_str(",\"a\":");
                json_str(&mut text, a);
                text.push_str(",\"b\":");
                json_str(&mut text, b);
                text.push_str(",\"msg\":null}\n");
                write_event(&mut state, &text);
            }
            _ => {
                drop(state);
                let kind = if require { "require" } else { "check" };
                match a {
                    Some(a) => println!(
                        "{}:{}: {} failed: {} [{} vs {}]",
                        file,
                        line,
                        kind,
                        expr,
                        a,
                        b.unwrap_or("?")
                    ),
                    None => println!("{}:{}: {} failed: {}", file, line, kind, expr),
                }
                let _ = std::io::stdout().flush();
            }
        }
    }

    /// Counts a check; on failure records it. Returns whether it held.
    pub fn check(require: bool, ok: bool, expr: &str, file: &str, line: u32) -> bool {
        lock().checks += 1;
        if !ok {
            fail(require, expr, None, None, file, line);
        }
        ok
    }

    pub fn check_eq<A, B>(require: bool, a: &A, b: &B, equal: bool, expr: &str, file: &str,
                          line: u32) -> bool
    where
        A: PartialEq<B> + fmt::Debug + ?Sized,
        B: fmt::Debug + ?Sized,
    {
        let ok = (*a == *b) == equal;
        lock().checks += 1;
        if !ok {
            let text_a = shorten(format!("{:?}", a));
            let text_b = shorten(format!("{:?}", b));
            fail(require, expr, Some(&text_a), Some(&text_b), file, line);
        }
        ok
    }

    pub fn check_near(require: bool, a: f64, b: f64, eps: f64, expr: &str, file: &str,
                      line: u32) -> bool {
        // Written so that NaN fails.
        let ok = (a - b).abs() <= eps;
        lock().checks += 1;
        if !ok {
            fail(require, expr, Some(&format!("{:?}", a)),
                 Some(&format!("{:?} (eps {:?})", b, eps)), file, line);
        }
        ok
    }

    /// After a check: break into a debugger if wanted, and for a failed
    /// `require!`, end the test.
    #[inline(always)]
    pub fn finish(require: bool, ok: bool) -> bool {
        if !ok {
            if break_wanted() {
                debug_break();
            }
            if require {
                stop();
            }
        }
        ok
    }

    pub fn break_wanted() -> bool {
        let state = lock();
        state.mode == Mode::Break && state.debugger
    }

    /// Ends the current test (or, outside one, the process).
    pub fn stop() -> ! {
        if lock().current.is_some() {
            // resume_unwind skips the panic hook: this is not a panic.
            panic::resume_unwind(Box::new(Stop));
        }
        process::exit(1);
    }

    pub fn skip(reason: String) -> ! {
        let mut state = lock();
        if state.current.is_none() {
            drop(state);
            panic!("hxtests::skip! called outside a test");
        }
        state.skip = Some(reason);
        drop(state);
        panic::resume_unwind(Box::new(Stop));
    }

    pub fn note(message: String) {
        let mut state = lock();
        if state.mode == Mode::Log && state.events.is_some() {
            let mut text = String::from("{\"ev\":\"note\",\"msg\":");
            json_str(&mut text, Some(&message));
            text.push_str("}\n");
            write_event(&mut state, &text);
            return;
        }
        drop(state);
        println!("note: {}", message);
        let _ = std::io::stdout().flush();
    }

    fn shorten(text: String) -> String {
        if text.chars().count() > 200 {
            let cut: String = text.chars().take(200).collect();
            format!("{}...", cut)
        } else {
            text
        }
    }
}

// -- running ----------------------------------------------------------------

fn valid_name(name: &str) -> bool {
    !name.is_empty()
        && name.len() <= NAME_MAX
        && name
            .bytes()
            .all(|c| c.is_ascii_alphanumeric() || c == b'_' || c == b'.' || c == b'-')
}

fn valid_dep(dep: &str) -> bool {
    match dep.split_once('/') {
        Some((suite, name)) => valid_name(suite) && valid_name(name),
        None => valid_name(dep),
    }
}

fn suite_from_program(program: &str) -> String {
    let base = program.rsplit(|c| c == '/' || c == '\\').next().unwrap_or("");
    let base = if base.len() > 4 && base[base.len() - 4..].eq_ignore_ascii_case(".exe") {
        &base[..base.len() - 4]
    } else {
        base
    };
    let base = match base.strip_prefix("run_tests_") {
        Some(rest) if !rest.is_empty() => rest,
        _ => base,
    };
    let suite: String = base
        .chars()
        .take(NAME_MAX)
        .map(|c| if c.is_ascii_alphanumeric() || c == '_' || c == '.' || c == '-' { c } else { '_' })
        .collect();
    if suite.is_empty() {
        "tests".to_string()
    } else {
        suite
    }
}

fn parse_mode(text: &str) -> Mode {
    match text {
        "break" => Mode::Break,
        "print" => Mode::Print,
        "log" => Mode::Log,
        "count" => Mode::Count,
        _ => fatal(format!("unknown assert mode '{}' (break, print, log, count)", text)),
    }
}

struct Registry {
    tests: Vec<&'static Test>,
    suite: String,
}

impl Registry {
    fn suite_of<'a>(&'a self, test: &'a Test) -> &'a str {
        test.suite.unwrap_or(&self.suite)
    }

    fn id(&self, test: &Test) -> String {
        format!("{}/{}", self.suite_of(test), test.name)
    }

    fn dep_id(&self, test: &Test, dep: &str) -> String {
        qualify(self.suite_of(test), dep)
    }

    fn index_of(&self, id: &str) -> Option<usize> {
        self.tests.iter().position(|t| self.id(t) == id)
    }

    fn validate(&self) {
        for (i, test) in self.tests.iter().enumerate() {
            let suite = self.suite_of(test);
            if !valid_name(test.name) {
                fatal(format!(
                    "{}:{}: invalid test name '{}' (A-Z a-z 0-9 _ . -, at most {} characters)",
                    test.file, test.line, test.name, NAME_MAX
                ));
            }
            if !valid_name(suite) {
                fatal(format!("{}:{}: invalid suite name '{}'", test.file, test.line, suite));
            }
            let id = self.id(test);
            if test.retries > MAX_RETRIES {
                fatal(format!(
                    "{}:{}: {}: retries must be 0 to {}",
                    test.file, test.line, id, MAX_RETRIES
                ));
            }
            for other in &self.tests[..i] {
                if self.id(other) == id {
                    fatal(format!(
                        "duplicate test id '{}' ({}:{} and {}:{})",
                        id, other.file, other.line, test.file, test.line
                    ));
                }
            }
            for dep in test.deps {
                if !valid_dep(dep) {
                    fatal(format!("{}:{}: {}: invalid dependency '{}'", test.file, test.line, id, dep));
                }
                let dep_id = self.dep_id(test, dep);
                // Another suite may live in another binary; this one may not.
                if dep_id.starts_with(&format!("{}/", suite)) && self.index_of(&dep_id).is_none() {
                    fatal(format!("{}:{}: {}: unknown dependency '{}'", test.file, test.line, id, dep_id));
                }
            }
        }
        let mut color = vec![0u8; self.tests.len()];
        for i in 0..self.tests.len() {
            if color[i] == 0 {
                self.visit_cycle(i, &mut color);
            }
        }
    }

    fn visit_cycle(&self, index: usize, color: &mut [u8]) {
        let test = self.tests[index];
        color[index] = 1;
        for dep in test.deps {
            let other = match self.index_of(&self.dep_id(test, dep)) {
                Some(other) => other,
                None => continue,
            };
            if color[other] == 1 {
                fatal(format!(
                    "{}:{}: dependency cycle: {} depends on {}, which leads back to it",
                    test.file, test.line, self.id(test), dep
                ));
            }
            if color[other] == 0 {
                self.visit_cycle(other, color);
            }
        }
        color[index] = 2;
    }

    fn list(&self) {
        for test in &self.tests {
            let mut line = format!("{:<40} {}:{}", self.id(test), test.file, test.line);
            for (k, dep) in test.deps.iter().enumerate() {
                line.push_str(if k == 0 { "  needs " } else { ", " });
                line.push_str(&self.dep_id(test, dep));
            }
            println!("{}", line);
        }
    }

    fn list_json(&self) {
        let mut out = format!("{{\"hxtests\":{},\"suite\":", PROTOCOL);
        json_str(&mut out, Some(&self.suite));
        out.push_str(",\"lang\":\"rust\",\"tests\":[");
        for (i, test) in self.tests.iter().enumerate() {
            out.push_str(if i == 0 { "\n{\"name\":" } else { ",\n{\"name\":" });
            json_str(&mut out, Some(test.name));
            out.push_str(",\"suite\":");
            json_str(&mut out, Some(self.suite_of(test)));
            out.push_str(",\"file\":");
            json_str(&mut out, Some(test.file));
            out.push_str(&format!(",\"line\":{},\"deps\":[", test.line));
            for (k, dep) in test.deps.iter().enumerate() {
                if k > 0 {
                    out.push(',');
                }
                json_str(&mut out, Some(&self.dep_id(test, dep)));
            }
            out.push_str(&format!(
                "],\"timeout_ms\":{},\"slots\":{},\"lock\":",
                if test.timeout_ms > 0 { test.timeout_ms } else { DEFAULT_TIMEOUT_MS },
                if test.slots > 0 { test.slots } else { 1 }
            ));
            json_str(&mut out, test.lock);
            out.push_str(&format!(",\"outputs\":{},\"inputs\":[", test.outputs));
            for (k, input) in test.inputs.iter().enumerate() {
                if k > 0 {
                    out.push(',');
                }
                json_str(&mut out, Some(input));
            }
            out.push_str(&format!("],\"retries\":{}}}", test.retries));
        }
        out.push_str("]}\n");
        print!("{}", out);
    }
}

/// How a test ended.
struct Outcome {
    status: Status,
    checks: u32,
    failed: u32,
    ms: u128,
    /// Why it skipped.
    reason: String,
}

/// Runs one test. A `require!` failure, a `skip!` or an escaping panic
/// ends it; a check that failed before a skip wins over it.
fn run_one(registry: &Registry, test: &'static Test) -> Outcome {
    {
        let mut state = lock();
        state.current = Some(test);
        state.checks = 0;
        state.failed = 0;
        state.skip = None;
        state.dir = None;
    }
    set_crash_id(&registry.id(test));
    LAST_PANIC.with(|p| *p.borrow_mut() = None);
    let start = Instant::now();
    let result = panic::catch_unwind(AssertUnwindSafe(test.func));
    if let Err(payload) = result {
        if !payload.is::<Stop>() {
            let (file, line, message) = LAST_PANIC
                .with(|p| p.borrow_mut().take())
                .unwrap_or_else(|| (test.file.to_string(), test.line, "panic".to_string()));
            let expr = format!("panicked: {}", message);
            lock().checks += 1;
            __private::finish(false, false);
            // Recorded like a failed check, at the panic's location.
            record_panic(&expr, &file, line);
        }
    }
    let ms = start.elapsed().as_millis();
    let mut state = lock();
    let reason = state.skip.take();
    let status = if state.failed > 0 {
        Status::Fail
    } else if reason.is_some() {
        Status::Skip
    } else {
        Status::Pass
    };
    Outcome {
        status,
        checks: state.checks,
        failed: state.failed,
        ms,
        reason: reason.unwrap_or_default(),
    }
}

fn record_panic(expr: &str, file: &str, line: u32) {
    let mut state = lock();
    state.failed += 1;
    match state.mode {
        Mode::Count => {}
        Mode::Log if state.events.is_some() => {
            let mut text = String::from("{\"ev\":\"assert\",\"kind\":\"panic\",\"file\":");
            json_str(&mut text, Some(file));
            text.push_str(&format!(",\"line\":{},\"expr\":", line));
            json_str(&mut text, Some(expr));
            text.push_str(",\"a\":null,\"b\":null,\"msg\":null}\n");
            write_event(&mut state, &text);
        }
        _ => {
            drop(state);
            println!("{}:{}: {}", file, line, expr);
            let _ = std::io::stdout().flush();
        }
    }
}

/// Keeps where and why a panic happened for the runner; prints it as
/// usual. `require!` unwinds without coming here.
fn install_panic_hook() {
    let previous = panic::take_hook();
    panic::set_hook(Box::new(move |info| {
        let message = if let Some(s) = info.payload().downcast_ref::<&str>() {
            s.to_string()
        } else if let Some(s) = info.payload().downcast_ref::<String>() {
            s.clone()
        } else {
            "panic".to_string()
        };
        let (file, line) = info
            .location()
            .map(|l| (l.file().to_string(), l.line()))
            .unwrap_or_else(|| ("?".to_string(), 0));
        LAST_PANIC.with(|p| *p.borrow_mut() = Some((file, line, message)));
        previous(info);
    }));
}

fn open_events() {
    let path = std::env::var("HXCI_EVENTS").ok().filter(|v| !v.is_empty());
    let mut state = lock();
    if let Some(path) = path {
        match OpenOptions::new().create(true).append(true).open(&path) {
            Ok(file) => state.events = Some(file),
            Err(e) => {
                drop(state);
                fatal(format!("cannot open events file '{}': {}", path, e));
            }
        }
    }
    if state.mode == Mode::Log && state.events.is_none() {
        state.mode = Mode::Print;
    }
}

fn run_hxci(registry: &Registry, run_id: &str) -> i32 {
    let id = qualify(&registry.suite, run_id);
    let index = match registry.index_of(&id) {
        Some(index) => index,
        None => fatal(format!("unknown test '{}'", run_id)),
    };
    {
        let mut state = lock();
        if state.mode == Mode::Unset {
            state.mode = Mode::Log;
        }
    }
    open_events();
    crash::catch();
    let out = run_one(registry, registry.tests[index]);
    let mut state = lock();
    let mut line = format!(
        "{{\"ev\":\"end\",\"status\":\"{}\",\"checks\":{},\"failed\":{},\"ms\":{}",
        match out.status {
            Status::Pass => "pass",
            Status::Skip => "skip",
            _ => "fail",
        },
        out.checks,
        out.failed,
        out.ms
    );
    if out.status == Status::Skip {
        line.push_str(",\"reason\":");
        json_str(&mut line, Some(&out.reason));
    }
    line.push_str("}\n");
    if state.events.is_some() {
        write_event(&mut state, &line);
    } else if out.status == Status::Skip {
        println!("skipped: {}", out.reason);
    }
    state.events = None;
    let _ = std::io::stdout().flush();
    if out.status == Status::Fail {
        1
    } else {
        0
    }
}

fn order(registry: &Registry, index: usize, mark: &mut [bool], out: &mut Vec<usize>) {
    if mark[index] {
        return;
    }
    mark[index] = true;
    let test = registry.tests[index];
    for dep in test.deps {
        if let Some(other) = registry.index_of(&registry.dep_id(test, dep)) {
            order(registry, other, mark, out);
        }
    }
    out.push(index);
}

#[derive(Clone, Copy, PartialEq)]
enum Status {
    Pending,
    Pass,
    Fail,
    Blocked,
    Skip,
}

fn run_standalone(registry: &Registry, ids: &[String]) -> i32 {
    let wanted: Vec<String> = ids.iter().map(|i| qualify(&registry.suite, i)).collect();
    for (given, id) in ids.iter().zip(&wanted) {
        if registry.index_of(id).is_none() {
            fatal(format!("unknown test '{}' (try --list)", given));
        }
    }
    let mut mark = vec![false; registry.tests.len()];
    let mut sequence = Vec::new();
    for (i, test) in registry.tests.iter().enumerate() {
        if wanted.is_empty() || wanted.contains(&registry.id(test)) {
            order(registry, i, &mut mark, &mut sequence);
        }
    }
    {
        let mut state = lock();
        if state.mode == Mode::Unset {
            state.mode = if state.debugger { Mode::Break } else { Mode::Print };
        }
    }
    open_events();
    crash::catch();
    let mut status = vec![Status::Pending; registry.tests.len()];
    let (mut passed, mut failed, mut blocked, mut skipped) = (0, 0, 0, 0);
    for index in sequence {
        let test = registry.tests[index];
        let id = registry.id(test);
        let mut reason = None;
        let mut skip = false;
        for dep in test.deps {
            let dep_id = registry.dep_id(test, dep);
            reason = match registry.index_of(&dep_id) {
                None => Some(format!("{} is in another binary: run under hxci", dep_id)),
                Some(other) if status[other] == Status::Fail => Some(format!("{} failed", dep_id)),
                Some(other) if status[other] == Status::Blocked => {
                    Some(format!("{} blocked", dep_id))
                }
                Some(other) if status[other] == Status::Skip => {
                    skip = true;
                    Some(format!("{} skipped", dep_id))
                }
                _ => None,
            };
            if reason.is_some() {
                break;
            }
        }
        if let (true, Some(reason)) = (skip, &reason) {
            status[index] = Status::Skip;
            skipped += 1;
            println!("SKIP    {} ({})", id, reason);
            let _ = std::io::stdout().flush();
            continue;
        }
        if let Some(reason) = reason {
            status[index] = Status::Blocked;
            blocked += 1;
            println!("BLOCKED {} ({})", id, reason);
            let _ = std::io::stdout().flush();
            continue;
        }
        let out = run_one(registry, test);
        status[index] = out.status;
        match out.status {
            Status::Pass => {
                passed += 1;
                println!(
                    "PASS    {} ({} check{}, {} ms)",
                    id,
                    out.checks,
                    if out.checks == 1 { "" } else { "s" },
                    out.ms
                );
            }
            Status::Skip => {
                skipped += 1;
                println!("SKIP    {} ({})", id, out.reason);
            }
            _ => {
                failed += 1;
                println!(
                    "FAIL    {} ({} of {} checks failed, {} ms)",
                    id, out.failed, out.checks, out.ms
                );
            }
        }
        let _ = std::io::stdout().flush();
    }
    lock().current = None;
    if skipped > 0 {
        println!(
            "hxtests: {} passed, {} failed, {} blocked, {} skipped",
            passed, failed, blocked, skipped
        );
    } else {
        println!("hxtests: {} passed, {} failed, {} blocked", passed, failed, blocked);
    }
    let _ = std::io::stdout().flush();
    if failed > 0 || blocked > 0 {
        1
    } else {
        0
    }
}

fn usage(program: &str, suite: &str) {
    println!(
        "usage: {} [options] [test ...]\n\
         \n\
         \x20 (no tests)       run every test, dependencies first\n\
         \x20 test ...         run these tests and the dependencies they need\n\
         \x20 --list           list tests and their dependencies\n\
         \x20 --assert=MODE    on failure: break, print, log or count\n\
         \x20 --hxci-list      list tests as JSON (hxci protocol)\n\
         \x20 --hxci-run ID    run one test, no dependencies (hxci protocol)\n\
         \n\
         suite: {}",
        program, suite
    );
}

fn run(suite: Option<&str>) -> i32 {
    let args: Vec<String> = std::env::args().collect();
    let program = args.first().cloned().unwrap_or_else(|| "run_tests".to_string());
    let suite = match suite {
        Some(s) => s.to_string(),
        None => suite_from_program(&program),
    };
    let mut action = Action::Run;
    let mut mode = Mode::Unset;
    let mut run_id = None;
    let mut ids = Vec::new();
    let mut i = 1;
    while i < args.len() {
        let arg = &args[i];
        if arg == "--hxci-list" {
            action = Action::HxciList;
        } else if arg == "--hxci-run" {
            i += 1;
            match args.get(i) {
                Some(id) => run_id = Some(id.clone()),
                None => fatal("--hxci-run needs a test id"),
            }
            action = Action::HxciRun;
        } else if arg == "--list" {
            action = Action::List;
        } else if let Some(text) = arg.strip_prefix("--assert=") {
            mode = parse_mode(text);
        } else if arg == "--help" || arg == "-h" {
            action = Action::Help;
        } else if arg.starts_with('-') {
            fatal(format!("unknown option '{}' (try --help)", arg));
        } else {
            ids.push(arg.clone());
        }
        i += 1;
    }
    if mode == Mode::Unset {
        if let Ok(text) = std::env::var("HXCI_ASSERT") {
            if !text.is_empty() {
                mode = parse_mode(&text);
            }
        }
    }
    let registry = Registry {
        tests: collect(),
        suite: suite.clone(),
    };
    registry.validate();
    {
        let mut state = lock();
        state.suite = suite.clone();
        state.mode = mode;
        state.action = action;
        state.debugger = debugger_present();
    }
    install_panic_hook();
    match action {
        Action::Help => {
            usage(&program, &suite);
            0
        }
        Action::List => {
            registry.list();
            0
        }
        Action::HxciList => {
            registry.list_json();
            0
        }
        Action::HxciRun => run_hxci(&registry, run_id.as_deref().unwrap_or("")),
        Action::Run => run_standalone(&registry, &ids),
    }
}
