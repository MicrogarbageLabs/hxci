/* A dependency on a test of the same suite that does not exist. */
#define HXTESTS_IMPLEMENTATION
#define HXTESTS_SUITE "unknown"
#include "hxtests.h"

HXTEST(lonely, .deps = { "missing" })
{
    HXCHECK(1);
}

HXTESTS_MAIN()
