/*
 * dbg_break.c - one failing check, for check_break.sh / check_break.ps1.
 * Run under a debugger with no --assert flag: break is then the default,
 * and the debugger must stop on the line of the marked check below.
 */
#define HXTESTS_IMPLEMENTATION
#include "hxtests.h"

HXTEST(stops_here)
{
    int answer = 41;

    HXCHECK_EQ_INT(answer, 42); /* BREAK_LINE */
}

HXTESTS_MAIN()
