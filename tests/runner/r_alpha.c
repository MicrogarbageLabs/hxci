/*
 * run_tests_alpha: tests for the runner self-test. The suite name comes
 * from the executable name. check_runner.c knows what each test does.
 */
#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#define HXTESTS_IMPLEMENTATION
#include "hxtests.h"

#include <signal.h>
#include <stdio.h>

#if defined(_WIN32)
__declspec(dllimport) void __stdcall Sleep(unsigned long ms);

static void nap(long ms)
{
    Sleep((unsigned long)ms);
}
#else
#include <time.h>

static void nap(long ms)
{
    struct timespec span;

    span.tv_sec = ms / 1000;
    span.tv_nsec = (ms % 1000) * 1000000L;
    nanosleep(&span, NULL);
}
#endif

/*
 * Each slow test leaves a marker file, then waits up to a second for all
 * four markers. Only tests that run at the same time can all see four.
 */
static int rendezvous(const char *me)
{
    static const char *const names[4] = { "a", "b", "c", "d" };
    char path[64];
    FILE *pfile;
    int seen = 0;
    int waited;
    int i;

    snprintf(path, sizeof path, "rendezvous_%s.txt", me);
    pfile = fopen(path, "w");
    if (pfile)
    {
        fputs("here\n", pfile);
        fclose(pfile);
    }
    for (waited = 0; waited <= 1000; waited += 20)
    {
        seen = 0;
        for (i = 0; i < 4; i++)
        {
            snprintf(path, sizeof path, "rendezvous_%s.txt", names[i]);
            pfile = fopen(path, "r");
            if (pfile)
            {
                seen++;
                fclose(pfile);
            }
        }
        if (seen == 4)
            break;
        nap(20);
    }
    return seen;
}

HXTEST(slow_a)
{
    HXCHECK_EQ_INT(rendezvous("a"), 4);
}

HXTEST(slow_b)
{
    HXCHECK_EQ_INT(rendezvous("b"), 4);
}

HXTEST(slow_c)
{
    HXCHECK_EQ_INT(rendezvous("c"), 4);
}

HXTEST(slow_d)
{
    HXCHECK_EQ_INT(rendezvous("d"), 4);
}

HXTEST(fails)
{
    HXCHECK(1);
    HXCHECK_EQ_INT(1 + 1, 3);
    HXCHECK(2 > 1);
}

HXTEST(after_fail, .deps = { "fails" })
{
    HXCHECK(1);
}

HXTEST(setup, .outputs = 1)
{
    char path[1024];
    FILE *pfile;

    snprintf(path, sizeof path, "%s/payload.txt", hxtests_dir());
    pfile = hxtests_fopen(path, "w");
    HXREQUIRE(pfile != NULL);
    fputs("from alpha setup\n", pfile);
    fclose(pfile);
    printf("hello stdout from setup\n");
    fprintf(stderr, "hello stderr from setup\n");
}

HXTEST(uses_setup, .deps = { "setup" })
{
    char path[1024];
    char line[64] = "";
    FILE *pfile;

    snprintf(path, sizeof path, "%s/payload.txt", hxtests_dep_dir("setup"));
    pfile = hxtests_fopen(path, "r");
    HXREQUIRE(pfile != NULL);
    if (!fgets(line, sizeof line, pfile))
        line[0] = '\0';
    fclose(pfile);
    HXCHECK_EQ_STR(line, "from alpha setup\n");
}

HXTEST(crashes)
{
    printf("about to crash\n");
    fflush(stdout);
    raise(SIGSEGV);
}

HXTEST(hangs, .timeout_ms = 300)
{
    for (;;)
        nap(50);
}

HXTESTS_MAIN()
