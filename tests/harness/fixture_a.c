/*
 * Fixture for the harness self-test: a mix of passing, failing and blocked
 * tests. check.c runs this binary and checks what it reports.
 */
#define HXTESTS_IMPLEMENTATION
#define HXTESTS_SUITE "fixture"
#include "hxtests.h"

#include <stdio.h>
#include <string.h>

HXTEST(pass_basic)
{
    int values[3] = { 1, 2, 3 };

    HXCHECK(values[0] == 1);
    HXCHECK_EQ_INT(values[1] + values[2], 5);
    HXCHECK_NE_INT(values[0], values[2]);
    HXCHECK_EQ_UINT(sizeof values, 3 * sizeof(int));
    HXCHECK_EQ_STR("abc", "abc");
    HXCHECK_EQ_MEM(values, values, sizeof values);
    HXCHECK_NEAR(0.1 + 0.2, 0.3, 1e-9);
    HXREQUIRE(values[2] == 3);
}

HXTEST(writes_output, .outputs = 1)
{
    char path[1024];
    FILE *pfile;

    HXREQUIRE(hxtests_dir() != NULL);
    snprintf(path, sizeof path, "%s/payload.txt", hxtests_dir());
    pfile = fopen(path, "w");
    HXREQUIRE(pfile != NULL);
    fputs("hello from writes_output\n", pfile);
    fclose(pfile);
}

HXTEST(reads_output, .deps = { "writes_output" })
{
    char path[1024];
    char line[64] = "";
    FILE *pfile;

    snprintf(path, sizeof path, "%s/payload.txt",
             hxtests_dep_dir("writes_output"));
    pfile = fopen(path, "r");
    HXREQUIRE(pfile != NULL);
    if (!fgets(line, sizeof line, pfile))
        line[0] = '\0';
    fclose(pfile);
    HXCHECK_EQ_STR(line, "hello from writes_output\n");
}

HXTEST(fails_check)
{
    HXCHECK(1 == 1);
    HXCHECK_EQ_INT(1 + 1, 3);
    HXCHECK(2 > 1);
}

HXTEST(fails_typed)
{
    unsigned char left[4] = { 1, 2, 3, 4 };
    unsigned char right[4] = { 1, 2, 9, 4 };

    HXCHECK_EQ_STR("abc", "abd");
    HXCHECK_EQ_UINT(7u, 8u);
    HXCHECK_EQ_MEM(left, right, sizeof left);
    HXCHECK_NEAR(1.0, 1.5, 0.1);
    HXCHECK_NE_INT(4, 4);
    HXCHECK_EQ_STR(NULL, "x");
}

HXTEST(fails_require)
{
    HXREQUIRE(0 == 1);
    hxtests_note("after require");
}

HXTEST(blocked_by_fail, .deps = { "fails_check" })
{
    HXCHECK(1);
}

HXTEST(blocked_chain, .deps = { "blocked_by_fail" })
{
    HXCHECK(1);
}

HXTEST(cross_suite, .deps = { "other/thing" })
{
    HXCHECK(1);
}

HXTEST(configured, .timeout_ms = 5000, .slots = 2, .lock = "fxpak",
       .inputs = { "data/*.bin" })
{
    HXCHECK(1);
}

HXTEST(notes)
{
    hxtests_note("hello %d", 42);
    HXCHECK(1);
}

HXTEST(bad_dep_dir)
{
    hxtests_dep_dir("pass_basic");
    hxtests_note("after bad dep dir");
}

HXTESTS_MAIN()
