//! run_tests_rscycle: a dependency cycle the harness must refuse.

use hxtests::{check, hxtest};

#[hxtest(deps = ["second"])]
fn first() {
    check!(true);
}

#[hxtest(deps = ["first"])]
fn second() {
    check!(true);
}

hxtests::main!();
