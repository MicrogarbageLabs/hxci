//! run_tests_rscrash: a test that takes the process down.

use hxtests::{check, hxtest};

#[hxtest]
fn aborts() {
    check!(true);
    println!("about to abort");
    std::process::abort();
}

hxtests::main!();
