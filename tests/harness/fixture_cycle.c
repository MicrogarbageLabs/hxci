/* Two tests that depend on each other: hxtests_init must refuse them. */
#define HXTESTS_IMPLEMENTATION
#define HXTESTS_SUITE "cycle"
#include "hxtests.h"

HXTEST(first, .deps = { "second" })
{
    HXCHECK(1);
}

HXTEST(second, .deps = { "first" })
{
    HXCHECK(1);
}

HXTESTS_MAIN()
