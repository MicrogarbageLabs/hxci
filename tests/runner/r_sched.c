/*
 * run_tests_sched: tests for the scheduler's locks, slots and priority.
 * They mostly sleep; check_runner.c reads when each one started and ended
 * from summary.json. Built into runner/sched/ and used through sched.toml.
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

/* Locks: the lock_* tests never overlap; free_x runs beside them. */
HXTEST(lock_a, .lock = "res")
{
    nap(150);
    HXCHECK(1);
}

HXTEST(lock_b, .lock = "res")
{
    nap(150);
    HXCHECK(1);
}

HXTEST(lock_c, .lock = "res")
{
    nap(150);
    HXCHECK(1);
}

HXTEST(free_x)
{
    nap(150);
    HXCHECK(1);
}

/*
 * Slots, with -j 3: gate starts first (longest path), beside s_1 and s_2.
 * When it passes, big is the best ready test but needs all three workers,
 * so s_3 must not take the one that is free.
 */
HXTEST(gate)
{
    nap(10);
    HXCHECK(1);
}

HXTEST(big, .deps = { "gate" }, .slots = 3)
{
    nap(200);
    HXCHECK(1);
}

HXTEST(s_1)
{
    nap(200);
    HXCHECK(1);
}

HXTEST(s_2)
{
    nap(200);
    HXCHECK(1);
}

HXTEST(s_3)
{
    nap(200);
    HXCHECK(1);
}

HXTEST(s_4)
{
    nap(200);
    HXCHECK(1);
}

/*
 * Priority, with -j 1. p_a leads p_b (path 2 s by default) and wins on its
 * id and its dependents, but p_c1 and p_c2 (paths 4 s and 3 s) go first.
 */
HXTEST(p_a)
{
    nap(10);
    HXCHECK(1);
}

HXTEST(p_b, .deps = { "p_a" })
{
    nap(10);
    HXCHECK(1);
}

HXTEST(p_c1)
{
    nap(10);
    HXCHECK(1);
}

HXTEST(p_c2, .deps = { "p_c1" })
{
    nap(10);
    HXCHECK(1);
}

HXTEST(p_c3, .deps = { "p_c2" })
{
    nap(10);
    HXCHECK(1);
}

HXTEST(p_c4, .deps = { "p_c3" })
{
    nap(10);
    HXCHECK(1);
}

/* Durations: unknown at first (d_fast wins on its id), then d_slow leads. */
HXTEST(d_fast)
{
    nap(10);
    HXCHECK(1);
}

HXTEST(d_slow)
{
    nap(300);
    HXCHECK(1);
}

/* The result cache key covers the files .inputs names. */
HXTEST(uses_input, .inputs = { "cr_input*.txt" })
{
    FILE *pfile = fopen("cr_input.txt", "r");

    HXREQUIRE(pfile != NULL);
    fclose(pfile);
}

/*
 * Retries. Each flaky test counts its runs in a file in the working
 * directory (check_runner deletes them first) and passes only once the
 * count is high enough, so the attempt that passes is known.
 */
static int bump(const char *path)
{
    FILE *pfile = fopen(path, "r");
    int count = 0;

    if (pfile)
    {
        if (fscanf(pfile, "%d", &count) != 1)
            count = 0;
        fclose(pfile);
    }
    pfile = fopen(path, "w");
    if (pfile)
    {
        fprintf(pfile, "%d\n", count + 1);
        fclose(pfile);
    }
    return count;
}

HXTEST(flaky_ok, .retries = 1)
{
    HXCHECK(bump("cr_flaky_ok.txt") >= 1);
}

HXTEST(flaky_twice, .retries = 2)
{
    HXCHECK(bump("cr_flaky_twice.txt") >= 2);
}

HXTEST(always_fails, .retries = 2)
{
    HXCHECK(0);
}

HXTEST(needs_flaky, .deps = { "flaky_ok" })
{
    HXCHECK(1);
}

HXTEST(crash_once, .retries = 1)
{
    if (bump("cr_crash_once.txt") == 0)
    {
        puts("crashing on the first attempt");
        fflush(stdout);
        raise(SIGSEGV);
    }
    HXCHECK(1);
}

/* hxtests_skip: not a failure; its dependents are skipped too. */
HXTEST(skip_me)
{
    HXCHECK(1);
    hxtests_note("looked for a display");
    hxtests_skip("no %s here", "display");
    HXCHECK(0); /* not reached */
}

HXTEST(needs_skip, .deps = { "skip_me" })
{
    HXCHECK(0);
}

/* A check that failed before the skip still fails the test. */
HXTEST(skip_after_fail)
{
    HXCHECK(0);
    hxtests_skip("too late");
}

/* JUnit escaping. */
HXTEST(xml_fail)
{
    hxtests_note("a<b & c>d \"q\"");
    HXCHECK(0);
}

HXTESTS_MAIN()
