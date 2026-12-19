/* run_tests_beta: depends on tests in run_tests_alpha. */
#define HXTESTS_IMPLEMENTATION
#include "hxtests.h"

#include <stdio.h>

HXTEST(needs_alpha, .deps = { "alpha/setup" })
{
    char path[1024];
    char line[64] = "";
    FILE *pfile;

    snprintf(path, sizeof path, "%s/payload.txt",
             hxtests_dep_dir("alpha/setup"));
    pfile = hxtests_fopen(path, "r");
    HXREQUIRE(pfile != NULL);
    if (!fgets(line, sizeof line, pfile))
        line[0] = '\0';
    fclose(pfile);
    HXCHECK_EQ_STR(line, "from alpha setup\n");
}

HXTEST(needs_fail, .deps = { "alpha/fails" })
{
    HXCHECK(1);
}

HXTEST(plain)
{
    HXCHECK(1);
}

HXTESTS_MAIN()
