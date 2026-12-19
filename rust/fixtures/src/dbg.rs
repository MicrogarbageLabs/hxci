//! One failing check, for tests/debugger/check_break.sh and
//! check_break.ps1. Run under a debugger with no --assert flag: break is
//! then the default, and the debugger must stop on the marked check.

use hxtests::{check_eq, hxtest};

#[hxtest]
fn stops_here() {
    let answer = 41;
    check_eq!(answer, 42); // BREAK_LINE
}

hxtests::main!();
