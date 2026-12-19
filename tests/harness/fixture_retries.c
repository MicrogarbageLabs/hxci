/* More retries than the harness allows. */
#define HXTESTS_IMPLEMENTATION
#define HXTESTS_SUITE "retries"
#include "hxtests.h"

HXTEST(greedy, .retries = 4)
{
    HXCHECK(1);
}

HXTESTS_MAIN()
