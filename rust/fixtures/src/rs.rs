//! run_tests_rs: Rust tests for hxci's self-test (tests/runner/check_runner.c
//! knows what each one does). The suite name, "rs", comes from the binary.

use hxtests::{check, check_eq, check_ne, check_near, hxtest, note, require, require_eq, skip};
use std::fs;

#[hxtest]
fn passes() {
    check!(1 + 1 == 2);
    check_eq!(String::from("a") + "b", "ab");
    check_ne!(1, 2);
    check_near!(0.1 + 0.2, 0.3, 1e-9);
}

#[hxtest]
fn fails() {
    check!(true);
    check_eq!(1 + 1, 3);
    check!(true);
}

#[hxtest(deps = ["fails"])]
fn after_fail() {
    check!(true);
}

/// A failed require! ends the test: the check after it never runs.
#[hxtest]
fn requires() {
    require_eq!(2, 3);
    check!(false);
}

/// A panic that escapes the test fails it, at the panic's own line.
#[hxtest]
fn panics() {
    let empty: Vec<i32> = Vec::new();
    check!(true);
    let index = empty.len() + 3;
    check!(empty[index] == 0);
}

/// A panic the test catches itself is the test's business.
#[hxtest]
fn caught_panic() {
    let result = std::panic::catch_unwind(|| panic!("expected"));
    check!(result.is_err());
}

#[hxtest(outputs)]
fn writes() {
    require!(fs::write(hxtests::dir().join("data.txt"), "from rust").is_ok());
}

#[hxtest(deps = ["writes"])]
fn reads() {
    let text = fs::read_to_string(hxtests::dep_dir("writes").join("data.txt"));
    require!(text.is_ok());
    check_eq!(text.unwrap(), "from rust");
}

/// Depends on a C test in another binary: blocked standalone, run under hxci.
/// The C side writes in text mode, so on Windows the line ends in "\r\n".
#[hxtest(deps = ["alpha/setup"], timeout_ms = 20000)]
fn uses_c_setup() {
    let text = fs::read_to_string(hxtests::dep_dir("alpha/setup").join("payload.txt"));
    require!(text.is_ok());
    check_eq!(text.unwrap().trim_end(), "from alpha setup");
}

#[hxtest(slots = 2, lock = "res", inputs = ["cr_input*.txt"], outputs = false)]
fn options() {
    check!(true);
}

#[hxtest]
fn notes() {
    note!("hello {}", 42);
    check!(true);
}

/// Under hxci, fails its first attempt (runs counted in a file that
/// check_runner deletes first) and passes the retry. On its own it passes.
#[hxtest(retries = 1)]
fn flaky_rs() {
    if std::env::var_os("HXCI_EVENTS").is_none() {
        check!(true);
        return;
    }
    let path = "cr_flaky_rs.txt";
    let count: u32 = fs::read_to_string(path)
        .ok()
        .and_then(|text| text.trim().parse().ok())
        .unwrap_or(0);
    let _ = fs::write(path, format!("{}\n", count + 1));
    check!(count >= 1);
}

#[hxtest]
fn undeclared_dep_dir() {
    let _ = hxtests::dep_dir("passes");
    check!(false);
}

/// skip! is not a failure; its dependents are skipped too.
#[hxtest]
fn skips() {
    check!(true);
    note!("looked for a display");
    skip!("no {} here", "display");
}

#[hxtest(deps = ["skips"])]
fn needs_skip() {
    check!(false);
}

/// A check that failed before the skip still fails the test.
#[hxtest]
fn skip_after_fail() {
    check!(false);
    skip!("too late");
}

hxtests::main!();
