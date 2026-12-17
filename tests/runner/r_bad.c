/*
 * run_tests_bad: depends on a test that does not exist in another suite.
 * The harness cannot tell; hxci must refuse the graph.
 */
#define HXTESTS_IMPLEMENTATION
#include "hxtests.h"

HXTEST(broken, .deps = { "alpha/nope" })
{
    HXCHECK(1);
}

HXTESTS_MAIN()
