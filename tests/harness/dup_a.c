/*
 * The same test name in two files of one binary. GCC/Clang link it and
 * hxtests_init must report it; MSVC already refuses it at link time.
 */
#define HXTESTS_IMPLEMENTATION
#define HXTESTS_SUITE "dup"
#include "hxtests.h"

HXTEST(twin)
{
    HXCHECK(1);
}

HXTESTS_MAIN()
