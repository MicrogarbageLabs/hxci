#!/bin/sh
# check_break.sh - break mode under a real debugger.
#
#   tests/debugger/check_break.sh gdb|lldb BINARY SOURCE
#
# Runs BINARY (built with debug info from SOURCE, whose failing check is
# marked with a BREAK_LINE comment) under the debugger with no --assert
# flag: with a debugger attached, break is the default mode. Passes when the debugger
# stopped with SOURCE:line in the backtrace, the failing assert's own line.
set -e

dbg=$1
bin=$2
src=$3
line=$(grep -n -E '(/\*|//) BREAK_LINE' "$src" | head -n 1 | cut -d: -f1)
file=$(basename "$src")

case $dbg in
gdb)
    out=$(gdb -q -batch -ex run -ex bt --args "$bin" < /dev/null 2>&1 || true)
    ;;
lldb)
    # -k runs when the process stops on a signal or trap in batch mode.
    out=$(lldb -b -o run -k bt -k "process kill" -k quit -- "$bin" \
          < /dev/null 2>&1 || true)
    ;;
*)
    echo "check_break: unknown debugger '$dbg' (gdb, lldb)" >&2
    exit 2
    ;;
esac

if printf '%s\n' "$out" | grep -q "$file:$line"; then
    echo "break: $(basename "$bin") stopped at $file:$line under $dbg"
    exit 0
fi
printf '%s\n' "$out"
echo "break: $(basename "$bin") did not stop at $file:$line under $dbg" >&2
exit 1
