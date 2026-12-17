/* A test that crashes: standalone runs must name it and stop there. */
#define HXTESTS_IMPLEMENTATION
#define HXTESTS_SUITE "crash"
#include "hxtests.h"

#include <signal.h>

HXTEST(before_crash)
{
    HXCHECK(1);
}

HXTEST(raises)
{
    raise(SIGSEGV);
}

HXTEST(after_crash)
{
    HXCHECK(1);
}

HXTESTS_MAIN()
