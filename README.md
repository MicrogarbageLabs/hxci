# hxci

[![ci](https://github.com/MicrogarbageLabs/hxci/actions/workflows/ci.yml/badge.svg)](https://github.com/MicrogarbageLabs/hxci/actions/workflows/ci.yml)

A test runner for C and Rust that knows how tests depend on each other.

Tests declare what they need (`deps`), and hxci runs every test binary in a
repository as one dependency graph: in parallel (`-j`), one process per test
with a timeout, dependencies first, and dependents of a failure reported as
blocked instead of run. Passes are cached by content hash, and
`hxci run --affected` runs only what changed files can reach.

The same test files run on their own too, in one process, so a single test can
be stepped through in a debugger with no runner involved.

```c
#define HXTESTS_IMPLEMENTATION
#include "hxtests.h"

HXTEST(net_init, .outputs = 1)
{
    HXREQUIRE(net_open(hxtests_dir()) == 0);
}

HXTEST(net_roundtrip, .deps = { "net_init" }, .timeout_ms = 5000)
{
    HXCHECK_EQ_INT(net_echo(hxtests_dep_dir("net_init"), 42), 42);
}

HXTESTS_MAIN()
```

```rust
use hxtests::{check_eq, hxtest, require};

#[hxtest(outputs)]
fn net_init() {
    require!(net::open(&hxtests::dir()).is_ok());
}

#[hxtest(deps = ["net_init"], timeout_ms = 5000)]
fn net_roundtrip() {
    check_eq!(net::echo(&hxtests::dep_dir("net_init"), 42), 42);
}

hxtests::main!();
```

## Parts

- `include/hxtests.h`: the C harness, one header, C99.
- `rust/hxtests`: the Rust harness (no dependencies). Plain `cargo test`
  binaries also run under hxci, unchanged (`kind = "libtest"`).
- `src/`: the `hxci` runner, C99 with a small Windows/POSIX layer.
- `docs/design.md`: how it all works, and what is still planned.

## Building

Windows (MSYS2 MinGW gcc and/or MSVC):

```powershell
.\build.ps1
```

Linux, macOS, BSD or Cygwin:

```sh
./build.sh
```

Both build hxci and run its self-tests; the Rust parts are built and tested
when `cargo` is found.

## Licence

CC0 1.0: public domain where possible. See `LICENSE`.
