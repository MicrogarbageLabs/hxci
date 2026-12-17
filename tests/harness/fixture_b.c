/* Second file of the fixture binary: registration from another file. */
#include "hxtests.h"

#include <stdio.h>

HXTEST(b_one, .deps = { "pass_basic" })
{
    HXCHECK_EQ_INT(2 * 21, 42);
}

HXTEST(b_two, .deps = { "b_one", "fixture/writes_output" })
{
    char path[1024];
    FILE *pfile;

    snprintf(path, sizeof path, "%s/payload.txt",
             hxtests_dep_dir("writes_output"));
    pfile = fopen(path, "r");
    HXCHECK(pfile != NULL);
    if (pfile)
        fclose(pfile);
}
