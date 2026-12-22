/*
 * check_runner.c - drives hxci against the runner fixtures.
 *
 * Run it from the directory holding run_tests_alpha, run_tests_beta,
 * bad/run_tests_bad and sched/run_tests_sched, with hxci one directory up.
 * It writes hxci.toml, bad.toml and sched.toml there itself. Exit 0 if all
 * is well.
 */
#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/stat.h>
#include <sys/types.h>

#if defined(_WIN32)
#include <direct.h>
#define CR_HXCI "..\\hxci.exe"
#define CR_EXE ".exe"
#define CR_RS "rust\\run_tests_rs.exe"
#define CR_SCHED "sched\\run_tests_sched.exe"
#define CR_RSCYCLE "rust\\bad\\run_tests_rscycle.exe"
#else
#include <sys/stat.h>
#include <sys/wait.h>
#define CR_HXCI "../hxci"
#define CR_EXE ""
#define CR_RS "rust/run_tests_rs"
#define CR_SCHED "sched/run_tests_sched"
#define CR_RSCYCLE "rust/bad/run_tests_rscycle"
#endif

static int cr_count;
static int cr_failures;

static void cr_clear_flaky(void);

/* When main wrote the depfiles (for the 2 s rule of the depfile cache). */
static time_t cr_depfiles_time;

static void cr_mkdir(const char *path)
{
#if defined(_WIN32)
    _mkdir(path);
#else
    mkdir(path, 0777);
#endif
}

static void cr_rmtree(const char *path)
{
    char line[600];
    char native[256];
    char *pscan;

    snprintf(native, sizeof native, "%s", path);
#if defined(_WIN32)
    for (pscan = native; *pscan; pscan++)
    {
        if (*pscan == '/')
            *pscan = '\\';
    }
    snprintf(line, sizeof line, "if exist \"%s\" rmdir /s /q \"%s\"", native,
             native);
#else
    (void)pscan;
    snprintf(line, sizeof line, "rm -rf '%s'", native);
#endif
    if (system(line) != 0)
        printf("note: could not remove %s\n", path);
}

#if defined(_WIN32)
__declspec(dllimport) void __stdcall Sleep(unsigned long ms);
#endif

static void cr_sleep_ms(long ms)
{
#if defined(_WIN32)
    Sleep((unsigned long)ms);
#else
    struct timespec span;

    span.tv_sec = ms / 1000;
    span.tv_nsec = (ms % 1000) * 1000000L;
    nanosleep(&span, NULL);
#endif
}

/* Runs hxci; stdout to output, stderr to errors (NULL: also to output). */
static int cr_run2(const char *args, const char *output, const char *errors)
{
    char line[1024];
    int status;

    if (errors)
        snprintf(line, sizeof line, CR_HXCI " %s > %s 2> %s", args, output,
                 errors);
    else
        snprintf(line, sizeof line, CR_HXCI " %s > %s 2>&1", args, output);
    fflush(stdout);
    status = system(line);
#if defined(_WIN32)
    return status;
#else
    if (status == -1 || !WIFEXITED(status))
        return -1;
    return WEXITSTATUS(status);
#endif
}

static int cr_run(const char *args, const char *output)
{
    return cr_run2(args, output, NULL);
}

/* Runs a program other than hxci; stdout and stderr to output. */
static int cr_sh(const char *command, const char *output)
{
    char line[1024];
    int status;

    snprintf(line, sizeof line, "%s > %s 2>&1", command, output);
    fflush(stdout);
    status = system(line);
#if defined(_WIN32)
    return status;
#else
    if (status == -1 || !WIFEXITED(status))
        return -1;
    return WEXITSTATUS(status);
#endif
}

static char *cr_slurp(const char *path)
{
    FILE *pfile = fopen(path, "rb");
    char *ptext;
    long size;

    if (!pfile)
        return (char *)calloc(1, 1);
    fseek(pfile, 0, SEEK_END);
    size = ftell(pfile);
    fseek(pfile, 0, SEEK_SET);
    ptext = (char *)calloc((size_t)size + 1, 1);
    if (ptext && size > 0 &&
        fread(ptext, 1, (size_t)size, pfile) != (size_t)size)
        ptext[0] = '\0';
    fclose(pfile);
    return ptext;
}

static void cr_write(const char *path, const char *text)
{
    FILE *pfile = fopen(path, "w");

    if (pfile)
    {
        fputs(text, pfile);
        fclose(pfile);
    }
}

static void cr_write_bin(const char *path, const char *text)
{
    FILE *pfile = fopen(path, "wb");

    if (pfile)
    {
        fputs(text, pfile);
        fclose(pfile);
    }
}

/* Appends bytes to a binary: it still runs, but its hash changes. */
static void cr_touch_binary(const char *path)
{
    FILE *pfile = fopen(path, "ab");

    if (pfile)
    {
        fputs("hxci-check", pfile);
        fclose(pfile);
    }
}

/* Replaces the first old with new (same length) in a file. */
static int cr_patch(const char *path, const char *old, const char *new_text)
{
    char *ptext = cr_slurp(path);
    char *pfound = strstr(ptext, old);

    if (pfound)
    {
        memcpy(pfound, new_text, strlen(new_text));
        cr_write_bin(path, ptext);
    }
    free(ptext);
    return pfound != NULL;
}

static int cr_exists(const char *path)
{
    FILE *pfile = fopen(path, "rb");

    if (!pfile)
        return 0;
    fclose(pfile);
    return 1;
}

static void cr_that(int ok, const char *what, const char *text)
{
    cr_count++;
    if (ok)
        return;
    cr_failures++;
    printf("FAILED: %s\n", what);
    if (text)
        printf("---- output ----\n%s\n----------------\n", text);
}

static void cr_exit(int got, int want, const char *what)
{
    char line[256];

    snprintf(line, sizeof line, "%s: exit %d, wanted %d", what, got, want);
    cr_that(got == want, line, NULL);
}

static void cr_has(const char *text, const char *needle)
{
    char line[512];

    snprintf(line, sizeof line, "output has '%s'", needle);
    cr_that(strstr(text, needle) != NULL, line, text);
}

static void cr_lacks(const char *text, const char *needle)
{
    char line[512];

    snprintf(line, sizeof line, "output lacks '%s'", needle);
    cr_that(strstr(text, needle) == NULL, line, text);
}

static void cr_file(const char *path, int want)
{
    char line[512];

    snprintf(line, sizeof line, "%s %s", path,
             want ? "exists" : "is gone");
    cr_that(cr_exists(path) == want, line, NULL);
}

/* Name of the latest run under <temp>/hxci_temp. */
static void cr_last_run_in(const char *temp, char *out, size_t size)
{
    char path[512];
    char *ptext;
    size_t len;

    snprintf(path, sizeof path, "%s/hxci_temp/last_run.txt", temp);
    ptext = cr_slurp(path);
    len = strcspn(ptext, "\r\n");
    if (len >= size)
        len = size - 1;
    memcpy(out, ptext, len);
    out[len] = '\0';
    free(ptext);
}

/* Name of the latest run, from hxci_temp/last_run.txt. */
static void cr_last_run(char *out, size_t size)
{
    char *ptext = cr_slurp("hxci_temp/last_run.txt");
    size_t len = strcspn(ptext, "\r\n");

    if (len >= size)
        len = size - 1;
    memcpy(out, ptext, len);
    out[len] = '\0';
    free(ptext);
}

/* summary.json of the latest run under <temp>/hxci_temp. */
static char *cr_summary_in(const char *temp)
{
    char path[512];
    char *prun;
    size_t len;

    snprintf(path, sizeof path, "%s/hxci_temp/last_run.txt", temp);
    prun = cr_slurp(path);
    len = strcspn(prun, "\r\n");
    prun[len] = '\0';
    snprintf(path, sizeof path, "%s/hxci_temp/runs/%s/summary.json", temp,
             prun);
    free(prun);
    return cr_slurp(path);
}

static char *cr_summary(void)
{
    return cr_summary_in(".");
}

/* A test's cache key from a summary; "" if it has none. */
static const char *cr_key(const char *text, const char *id)
{
    static char key[65];
    char needle[128];
    const char *pline;
    const char *pfound;

    key[0] = '\0';
    snprintf(needle, sizeof needle, "{\"id\":\"%s\"", id);
    pline = strstr(text, needle);
    pfound = pline ? strstr(pline, "\"key\":\"") : NULL;
    if (pfound)
    {
        memcpy(key, pfound + 7, 64);
        key[64] = '\0';
    }
    return key;
}

/* A number from a test's line in summary.json; -1 if it is not there. */
static long cr_field(const char *text, const char *id, const char *field)
{
    char key[128];
    const char *pline;
    const char *pend;
    const char *pfound;

    snprintf(key, sizeof key, "{\"id\":\"%s\"", id);
    pline = strstr(text, key);
    if (!pline)
        return -1;
    pend = strchr(pline, '\n');
    snprintf(key, sizeof key, "\"%s\":", field);
    pfound = strstr(pline, key);
    if (!pfound || (pend && pfound > pend))
        return -1;
    return strtol(pfound + strlen(key), NULL, 10);
}

/* Whether two tests of the summary ran at the same time. */
static int cr_overlap(const char *text, const char *a, const char *b)
{
    return cr_field(text, a, "start_ms") < cr_field(text, b, "end_ms") &&
           cr_field(text, b, "start_ms") < cr_field(text, a, "end_ms");
}

/* Whether a ended before b started. */
static int cr_before(const char *text, const char *a, const char *b)
{
    long end = cr_field(text, a, "end_ms");
    long start = cr_field(text, b, "start_ms");

    return end >= 0 && start >= 0 && end <= start;
}

static void cr_clear_rendezvous(void)
{
    remove("rendezvous_a.txt");
    remove("rendezvous_b.txt");
    remove("rendezvous_c.txt");
    remove("rendezvous_d.txt");
}

static void cr_full_run(void)
{
    char run[128];
    char path[512];
    char *ptext;

    cr_clear_rendezvous();
    cr_exit(cr_run("run -j 4 --junit cr_junit.xml", "cr_full.txt"), 1,
            "full run");
    ptext = cr_slurp("cr_full.txt");
    cr_has(ptext, "PASS    alpha/slow_a");
    cr_has(ptext, "PASS    alpha/slow_d");
    cr_has(ptext, "PASS    alpha/setup");
    cr_has(ptext, "PASS    alpha/uses_setup");
    cr_has(ptext, "FAIL    alpha/fails (1 of 3 checks failed");
    cr_has(ptext, "check failed: 1 + 1 == 3 [2 vs 3]");
    cr_has(ptext, "BLOCKED alpha/after_fail (alpha/fails failed)");
    cr_has(ptext, "CRASH   alpha/crashes (");
    cr_has(ptext, "| about to crash");
    cr_has(ptext, "TIMEOUT alpha/hangs (killed after 300 ms)");
    cr_has(ptext, "PASS    beta/needs_alpha");
    cr_has(ptext, "BLOCKED beta/needs_fail (alpha/fails failed)");
    cr_has(ptext, "PASS    beta/plain");
    cr_has(ptext, "hxci: 8 passed, 1 failed, 1 crashed, 1 timed out, "
                  "2 blocked (");
    cr_has(ptext, "4 jobs)");
    cr_lacks(ptext, "readme");
    free(ptext);

    cr_last_run(run, sizeof run);
    snprintf(path, sizeof path, "hxci_temp/runs/%s/summary.json", run);
    ptext = cr_slurp(path);
    cr_has(ptext, "{\"id\":\"alpha/fails\",\"status\":\"fail\"");
    cr_has(ptext, "{\"id\":\"alpha/hangs\",\"status\":\"timeout\"");
    cr_has(ptext, "{\"id\":\"beta/needs_fail\",\"status\":\"blocked\"");
    free(ptext);
    snprintf(path, sizeof path, "hxci_temp/runs/%s/alpha/setup/log.txt",
             run);
    ptext = cr_slurp(path);
    cr_has(ptext, "hello stdout from setup");
    cr_has(ptext, "hello stderr from setup");
    free(ptext);
    snprintf(path, sizeof path, "hxci_temp/runs/%s/alpha/fails/events.jsonl",
             run);
    ptext = cr_slurp(path);
    cr_has(ptext, "{\"ev\":\"end\",\"status\":\"fail\"");
    free(ptext);
    snprintf(path, sizeof path,
             "hxci_temp/runs/%s/alpha/setup/out/payload.txt", run);
    cr_file(path, 0);
    snprintf(path, sizeof path, "hxci_temp/runs/%s/running.lock", run);
    cr_file(path, 0);
    snprintf(path, sizeof path, "hxci_temp/runs/%s/junit.xml", run);
    cr_file(path, 1);
    cr_file("hxci_temp/durations.json", 1);

    ptext = cr_slurp("cr_junit.xml");
    cr_has(ptext, "<testsuites name=\"hxci\" tests=\"13\" failures=\"1\" "
                  "errors=\"2\" skipped=\"2\"");
    cr_has(ptext, "<testsuite name=\"beta\" tests=\"3\" failures=\"0\" "
                  "errors=\"0\" skipped=\"1\"");
    cr_has(ptext, "<testcase name=\"fails\" classname=\"alpha\"");
    cr_has(ptext, "<failure type=\"fail\" message=\"1 of 3 checks failed\">");
    cr_has(ptext, "check failed: 1 + 1 == 3 [2 vs 3]");
    cr_has(ptext, "<error type=\"crash\" message=\"");
    cr_has(ptext, "<error type=\"timeout\" message=\"killed after 300 ms\">");
    cr_has(ptext, "<skipped message=\"alpha/fails failed\"/>");
    free(ptext);
}

static void cr_selection(void)
{
    char run[128];
    char path[512];
    char *ptext;

    cr_exit(cr_run("list", "cr_list.txt"), 0, "list");
    ptext = cr_slurp("cr_list.txt");
    cr_has(ptext, "beta/needs_alpha");
    cr_has(ptext, "needs alpha/setup");
    cr_has(ptext, "hxci: 13 of 13 tests, 2 binaries");
    free(ptext);

    cr_exit(cr_run("run beta/needs_alpha", "cr_sel.txt"), 0,
            "run beta/needs_alpha");
    ptext = cr_slurp("cr_sel.txt");
    cr_has(ptext, "PASS    alpha/setup");
    cr_has(ptext, "hxci: 2 passed (");
    cr_lacks(ptext, "alpha/fails");
    free(ptext);

    cr_exit(cr_run("run beta/", "cr_suite.txt"), 1, "run beta/");
    ptext = cr_slurp("cr_suite.txt");
    cr_has(ptext, "hxci: 3 passed, 1 failed, 1 blocked (");
    free(ptext);

    cr_clear_rendezvous();
    cr_exit(cr_run("run -j 1 \"alpha/slow_*\"", "cr_j1.txt"), 1,
            "slow tests with -j 1");
    ptext = cr_slurp("cr_j1.txt");
    cr_has(ptext, "hxci: 1 passed, 3 failed (");
    cr_has(ptext, "1 job)");
    free(ptext);

    cr_clear_rendezvous();
    cr_exit(cr_run("-j4 run \"alpha/slow_*\"", "cr_j4.txt"), 0,
            "slow tests with -j4");
    ptext = cr_slurp("cr_j4.txt");
    cr_has(ptext, "hxci: 4 passed (");
    free(ptext);

    cr_exit(cr_run("run --keep-outputs alpha/setup", "cr_keep.txt"), 0,
            "--keep-outputs");
    cr_last_run(run, sizeof run);
    snprintf(path, sizeof path,
             "hxci_temp/runs/%s/alpha/setup/out/payload.txt", run);
    cr_file(path, 1);

    /* A fresh --temp: no recorded durations, so the order is by id. */
    cr_exit(cr_run("run --temp cr_tmp_ff --fail-fast -j 1 beta/plain "
                   "alpha/setup alpha/fails",
                   "cr_ff.txt"),
            1, "--fail-fast");
    ptext = cr_slurp("cr_ff.txt");
    cr_has(ptext, "hxci: 0 passed, 1 failed, 2 not run (");
    free(ptext);

    cr_exit(cr_run("run --inproc alpha/uses_setup", "cr_inproc.txt"), 0,
            "--inproc");
    ptext = cr_slurp("cr_inproc.txt");
    cr_has(ptext, "PASS    alpha/setup");
    cr_has(ptext, "PASS    alpha/uses_setup");
    cr_has(ptext, "hxtests: 2 passed, 0 failed, 0 blocked");
    free(ptext);

    cr_exit(cr_run("run --inproc alpha/setup beta/plain", "cr_inproc2.txt"),
            2, "--inproc across binaries");
    ptext = cr_slurp("cr_inproc2.txt");
    cr_has(ptext, "--inproc runs one binary");
    free(ptext);

    cr_exit(cr_run("run --temp cr_tmp beta/plain", "cr_temp.txt"), 0,
            "--temp");
    cr_file("cr_tmp/hxci_temp/last_run.txt", 1);
}

static void cr_errors(void)
{
    char *ptext;

    cr_exit(cr_run("run nope/none", "cr_e1.txt"), 2, "unknown selector");
    ptext = cr_slurp("cr_e1.txt");
    cr_has(ptext, "'nope/none' matches no test");
    free(ptext);

    cr_exit(cr_run("--config bad.toml list", "cr_e2.txt"), 2,
            "bad dependency");
    ptext = cr_slurp("cr_e2.txt");
    cr_has(ptext, "bad/broken");
    cr_has(ptext, "unknown dependency 'alpha/nope'");
    free(ptext);

    cr_exit(cr_run("--config missing.toml list", "cr_e3.txt"), 2,
            "missing config");
    cr_exit(cr_run("frobnicate", "cr_e4.txt"), 2, "unknown command");
    cr_exit(cr_run("run -j 0", "cr_e5.txt"), 2, "-j 0");
    cr_exit(cr_run("run --bogus", "cr_e6.txt"), 2, "unknown option");
    cr_exit(cr_run("--help", "cr_e7.txt"), 0, "--help");
    ptext = cr_slurp("cr_e7.txt");
    cr_has(ptext, "usage: hxci");
    free(ptext);
}

static void cr_reports(void)
{
    char *ptext;

    cr_exit(cr_run2("run --json beta/plain", "cr_json.txt", "cr_json_err.txt"),
            0, "--json");
    ptext = cr_slurp("cr_json.txt");
    cr_that(strncmp(ptext, "{\"hxci\":\"", 9) == 0, "--json stdout is JSON",
            ptext);
    cr_has(ptext, "\"exit\":0,\"counts\":{\"pass\":1,\"cached\":0,"
                  "\"flaky\":0,\"fail\":0");
    cr_has(ptext, "{\"id\":\"beta/plain\",\"status\":\"pass\"");
    cr_lacks(ptext, "PASS    beta/plain");
    free(ptext);
    ptext = cr_slurp("cr_json_err.txt");
    cr_has(ptext, "PASS    beta/plain");
    cr_has(ptext, "hxci: 1 passed (");
    free(ptext);

    cr_exit(cr_run("run --junit no_such_dir/x.xml beta/plain", "cr_jbad.txt"),
            2, "--junit into a missing directory");
    ptext = cr_slurp("cr_jbad.txt");
    cr_has(ptext, "cannot write");
    free(ptext);

    cr_exit(cr_run("--config sched.toml run --junit cr_xml.xml sched/xml_fail",
                   "cr_xml.txt"),
            1, "xml_fail");
    ptext = cr_slurp("cr_xml.xml");
    cr_has(ptext, "note: a&lt;b &amp; c&gt;d &quot;q&quot;");
    free(ptext);
}

static void cr_scheduling(void)
{
    char *ptext;

    cr_exit(cr_run("--config sched.toml run -j 4 \"sched/lock_*\" sched/free_x",
                   "cr_lock.txt"),
            0, "locks");
    ptext = cr_summary();
    cr_that(!cr_overlap(ptext, "sched/lock_a", "sched/lock_b") &&
                !cr_overlap(ptext, "sched/lock_a", "sched/lock_c") &&
                !cr_overlap(ptext, "sched/lock_b", "sched/lock_c"),
            "tests holding one lock never overlap", ptext);
    cr_that(cr_overlap(ptext, "sched/free_x", "sched/lock_a"),
            "a test without the lock runs beside it", ptext);
    cr_has(ptext, "\"slots\":1,\"lock\":\"res\"");
    free(ptext);

    cr_exit(cr_run("--config sched.toml run -j 3 sched/big \"sched/s_*\"",
                   "cr_slots.txt"),
            0, "slots");
    ptext = cr_summary();
    cr_that(cr_before(ptext, "sched/gate", "sched/big") &&
                cr_before(ptext, "sched/s_1", "sched/big") &&
                cr_before(ptext, "sched/s_2", "sched/big"),
            "big waits until all three workers are free", ptext);
    cr_that(cr_before(ptext, "sched/big", "sched/s_3") &&
                cr_before(ptext, "sched/big", "sched/s_4"),
            "nothing takes the workers big waits for", ptext);
    cr_that(cr_overlap(ptext, "sched/s_3", "sched/s_4"),
            "small tests share the workers", ptext);
    cr_has(ptext, "{\"id\":\"sched/big\",\"status\":\"pass\"");
    cr_has(ptext, "\"slots\":3,");
    free(ptext);

    cr_exit(cr_run("--config sched.toml run -j 2 sched/big", "cr_clamp.txt"),
            0, "slots clamped to -j");
    ptext = cr_summary();
    cr_has(ptext, "\"slots\":2,");
    free(ptext);

    cr_exit(cr_run("--config sched.toml run -j 1 \"sched/p_*\"", "cr_prio.txt"),
            0, "critical path");
    ptext = cr_summary();
    cr_that(cr_before(ptext, "sched/p_c1", "sched/p_c2") &&
                cr_before(ptext, "sched/p_c2", "sched/p_a"),
            "the longest chain runs first", ptext);
    free(ptext);

    cr_exit(cr_run("--config sched.toml run -j 1 \"sched/d_*\"", "cr_d1.txt"),
            0, "durations, first run");
    ptext = cr_summary();
    cr_that(cr_before(ptext, "sched/d_fast", "sched/d_slow"),
            "unknown durations: order by id", ptext);
    free(ptext);
    cr_exit(cr_run("--config sched.toml run -j 1 \"sched/d_*\"", "cr_d2.txt"),
            0, "durations, second run");
    ptext = cr_summary();
    cr_that(cr_before(ptext, "sched/d_slow", "sched/d_fast"),
            "recorded durations: the slow test first", ptext);
    free(ptext);
    ptext = cr_slurp("hxci_temp/durations.json");
    cr_has(ptext, "\"sched/d_slow\":");
    cr_has(ptext, "\"alpha/setup\":");
    free(ptext);
}

#define CR_CACHE "--config cache.toml --temp cr_cache "

static void cr_cache(void)
{
    char path[256];
    char moved[256];
    char *ptext;
    char *pfound;

    cr_exit(cr_run(CR_CACHE "run beta/needs_alpha", "cr_c1.txt"), 0,
            "cache: first run");
    ptext = cr_slurp("cr_c1.txt");
    cr_has(ptext, "PASS    alpha/setup");
    cr_has(ptext, "PASS    beta/needs_alpha");
    free(ptext);

    cr_exit(cr_run(CR_CACHE "run beta/needs_alpha", "cr_c2.txt"), 0,
            "cache: second run");
    ptext = cr_slurp("cr_c2.txt");
    cr_has(ptext, "CACHED  alpha/setup (passed in run ");
    cr_has(ptext, "CACHED  beta/needs_alpha (passed in run ");
    cr_has(ptext, "hxci: 0 passed, 2 cached (");
    free(ptext);

    cr_exit(cr_run(CR_CACHE "run --no-cache beta/needs_alpha", "cr_c3.txt"),
            0, "cache: --no-cache");
    ptext = cr_slurp("cr_c3.txt");
    cr_has(ptext, "hxci: 2 passed (");
    free(ptext);

    cr_run(CR_CACHE "run alpha/fails", "cr_c4.txt");
    cr_exit(cr_run(CR_CACHE "run alpha/fails", "cr_c4.txt"), 1,
            "cache: failures are not stored");
    ptext = cr_slurp("cr_c4.txt");
    cr_has(ptext, "FAIL    alpha/fails");
    free(ptext);

    /* A changed beta: setup's stored out/ must reach needs_alpha. */
    cr_touch_binary("run_tests_beta" CR_EXE);
    cr_exit(cr_run(CR_CACHE "run beta/needs_alpha", "cr_c5.txt"), 0,
            "cache: changed dependent");
    ptext = cr_slurp("cr_c5.txt");
    cr_has(ptext, "CACHED  alpha/setup");
    cr_has(ptext, "PASS    beta/needs_alpha");
    free(ptext);

    /* A changed alpha changes setup's key and so needs_alpha's. */
    cr_touch_binary("run_tests_alpha" CR_EXE);
    cr_exit(cr_run(CR_CACHE "run beta/needs_alpha", "cr_c6.txt"), 0,
            "cache: changed dependency");
    ptext = cr_slurp("cr_c6.txt");
    cr_has(ptext, "PASS    alpha/setup");
    cr_has(ptext, "PASS    beta/needs_alpha");
    free(ptext);

    /* Stored outputs gone: the test runs again; its dependent stays. */
    ptext = cr_summary_in("cr_cache");
    snprintf(path, sizeof path,
             "cr_cache/hxci_temp/cache/outputs/%.64s/payload.txt",
             cr_key(ptext, "alpha/setup"));
    cr_file(path, 1);
    snprintf(path, sizeof path, "cr_cache/hxci_temp/cache/outputs/%.64s",
             cr_key(ptext, "alpha/setup"));
    snprintf(moved, sizeof moved, "cr_cache/hxci_temp/moved-%.64s",
             cr_key(ptext, "alpha/setup"));
    free(ptext);
    cr_that(rename(path, moved) == 0, "stored outputs moved away", NULL);
    cr_exit(cr_run(CR_CACHE "run beta/needs_alpha", "cr_c7.txt"), 0,
            "cache: outputs missing");
    ptext = cr_slurp("cr_c7.txt");
    cr_has(ptext, "PASS    alpha/setup");
    cr_has(ptext, "CACHED  beta/needs_alpha");
    free(ptext);

    /* Discovery: an unchanged binary is not listed again. */
    cr_that(cr_patch("cr_cache/hxci_temp/cache/graph.json",
                     "\\\"name\\\":\\\"plain\\\"",
                     "\\\"name\\\":\\\"pla1n\\\""),
            "graph.json holds the beta listing", NULL);
    cr_exit(cr_run(CR_CACHE "list", "cr_c8.txt"), 0, "cache: list");
    ptext = cr_slurp("cr_c8.txt");
    cr_has(ptext, "beta/pla1n");
    free(ptext);
    cr_touch_binary("run_tests_beta" CR_EXE);
    cr_exit(cr_run(CR_CACHE "list", "cr_c9.txt"), 0, "cache: list again");
    ptext = cr_slurp("cr_c9.txt");
    cr_has(ptext, "beta/plain");
    cr_lacks(ptext, "pla1n");
    free(ptext);

    /* Discovery: graph.json from another hxci version is not used. */
    cr_that(cr_patch("cr_cache/hxci_temp/cache/graph.json",
                     "\\\"name\\\":\\\"plain\\\"",
                     "\\\"name\\\":\\\"pla1n\\\""),
            "graph.json holds the beta listing again", NULL);
    ptext = cr_slurp("cr_cache/hxci_temp/cache/graph.json");
    pfound = strstr(ptext, "\"hxci\":\"");
    cr_that(pfound != NULL, "graph.json records the hxci version", NULL);
    if (pfound)
    {
        pfound[8] = 'x';
        cr_write_bin("cr_cache/hxci_temp/cache/graph.json", ptext);
    }
    free(ptext);
    cr_exit(cr_run(CR_CACHE "list", "cr_c10.txt"), 0,
            "cache: list after a version change");
    ptext = cr_slurp("cr_c10.txt");
    cr_has(ptext, "beta/plain");
    cr_lacks(ptext, "pla1n");
    free(ptext);

    /* .inputs files are part of the key. */
    cr_write("cr_input.txt", "one\n");
    remove("cr_input2.txt");
    cr_run("--config sched_cache.toml --temp cr_cache run sched/uses_input",
           "cr_i1.txt");
    cr_exit(cr_run("--config sched_cache.toml --temp cr_cache run "
                   "sched/uses_input",
                   "cr_i2.txt"),
            0, "inputs: unchanged");
    ptext = cr_slurp("cr_i2.txt");
    cr_has(ptext, "CACHED  sched/uses_input");
    free(ptext);
    cr_write("cr_input.txt", "two\n");
    cr_exit(cr_run("--config sched_cache.toml --temp cr_cache run "
                   "sched/uses_input",
                   "cr_i3.txt"),
            0, "inputs: changed");
    ptext = cr_slurp("cr_i3.txt");
    cr_has(ptext, "PASS    sched/uses_input");
    free(ptext);
    cr_write("cr_input2.txt", "new\n");
    cr_exit(cr_run("--config sched_cache.toml --temp cr_cache run "
                   "sched/uses_input",
                   "cr_i4.txt"),
            0, "inputs: added");
    ptext = cr_slurp("cr_i4.txt");
    cr_has(ptext, "PASS    sched/uses_input");
    free(ptext);
}

/* cache_max_mb = 1: a big entry that was not used lately goes. */
static void cr_cache_trim(void)
{
    static const char *const fake =
        "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
    char path[256];
    char *pbig;
    FILE *pfile;

    cr_exit(cr_run("--config trim.toml --temp cr_trim run beta/plain",
                   "cr_t1.txt"),
            0, "trim: first run");
    cr_mkdir("cr_trim/hxci_temp/cache/outputs");
    snprintf(path, sizeof path, "cr_trim/hxci_temp/cache/outputs/%s", fake);
    cr_mkdir(path);
    snprintf(path, sizeof path, "cr_trim/hxci_temp/cache/outputs/%s/big.bin",
             fake);
    pbig = (char *)calloc(1, 2 * 1024 * 1024);
    pfile = fopen(path, "wb");
    if (pfile && pbig)
        fwrite(pbig, 1, 2 * 1024 * 1024, pfile);
    if (pfile)
        fclose(pfile);
    free(pbig);
    snprintf(path, sizeof path, "cr_trim/hxci_temp/cache/results/%s.json",
             fake);
    cr_write(path, "{\"id\":\"x/y\",\"ms\":1,\"outputs\":true,"
                   "\"run\":\"r\"}\n");

    /* Later than the fake entry's time, so beta/plain is the newer one. */
    cr_sleep_ms(1100);
    cr_exit(cr_run("--config trim.toml --temp cr_trim run beta/plain",
                   "cr_t2.txt"),
            0, "trim: second run");
    cr_file(path, 0);
    snprintf(path, sizeof path, "cr_trim/hxci_temp/cache/outputs/%s/big.bin",
             fake);
    cr_file(path, 0);
    cr_exit(cr_run("--config trim.toml --temp cr_trim run beta/plain",
                   "cr_t3.txt"),
            0, "trim: third run");
    pbig = cr_slurp("cr_t3.txt");
    cr_has(pbig, "CACHED  beta/plain");
    free(pbig);
}

/* Affected tests from depfiles and --changed. */
static void cr_affected_one(const char *config, const char *changed,
                            const char *want_summary, const char *has,
                            const char *lacks)
{
    char args[512];
    char *pout;
    char *perr;

    cr_write("cr_changed.txt", changed);
    snprintf(args, sizeof args, "--config %s affected --changed cr_changed.txt",
             config);
    cr_exit(cr_run2(args, "cr_aff.txt", "cr_aff_err.txt"), 0, args);
    pout = cr_slurp("cr_aff.txt");
    perr = cr_slurp("cr_aff_err.txt");
    cr_has(perr, want_summary);
    if (has)
        cr_has(pout, has);
    if (lacks)
        cr_lacks(pout, lacks);
    free(pout);
    free(perr);
}

static void cr_affected(void)
{
    char *ptext;

    cr_affected_one("impact.toml", "src/alpha.c\n",
                    "hxci: 12 tests affected by 1 changed file",
                    "beta/needs_alpha", "beta/plain");
    cr_affected_one("impact.toml", "src/with space.h\n",
                    "hxci: 12 tests affected by 1 changed file", "alpha/setup",
                    NULL);
    cr_affected_one("impact.toml", "src/beta.c\n",
                    "hxci: 3 tests affected by 1 changed file", "beta/plain",
                    "alpha/");
    cr_affected_one("impact.toml", "src/shared.h\nsrc/other.c\n",
                    "hxci: 13 tests affected by 2 changed files", NULL, NULL);
    cr_affected_one("impact.toml", "src/other.c\n",
                    "hxci: 0 tests affected by 1 changed file", NULL,
                    "alpha/");
    cr_affected_one("impact.toml", "src/shared.h\n",
                    "hxci: 13 tests affected", NULL, NULL);
    cr_affected_one("impact2.toml", "src/other.c\n",
                    "no depfile names the inputs of", NULL, NULL);
    cr_affected_one("impact2.toml", "src/other.c\n",
                    "hxci: 13 tests affected", NULL, NULL);
    cr_affected_one("impact3.toml", "src/b3.c\n",
                    "hxci: 3 tests affected", "beta/plain", "alpha/");
    cr_affected_one("impact3.toml", "src/common3.c\n",
                    "hxci: 13 tests affected", NULL, NULL);
    cr_affected_one("impact4.toml", "cr_input.txt\n",
                    "hxci: 1 test affected", "sched/uses_input", "sched/big");

    cr_write("cr_changed.txt", "src/alpha.c\n");
    cr_exit(cr_run2("--config impact.toml affected --changed cr_changed.txt "
                    "beta/",
                    "cr_aff.txt", "cr_aff_err.txt"),
            0, "affected with a selector");
    ptext = cr_slurp("cr_aff_err.txt");
    cr_has(ptext, "hxci: 2 tests affected");
    free(ptext);

    cr_write("cr_changed.txt", "src/beta.c\n");
    cr_exit(cr_run("--config impact.toml run --affected --changed "
                   "cr_changed.txt",
                   "cr_aff_run.txt"),
            1, "run --affected");
    ptext = cr_slurp("cr_aff_run.txt");
    cr_has(ptext, "hxci: 3 passed, 1 failed, 1 blocked (");
    cr_lacks(ptext, "alpha/crashes");
    free(ptext);

    cr_write("cr_changed.txt", "src/other.c\n");
    cr_exit(cr_run("--config impact.toml run --affected --changed "
                   "cr_changed.txt",
                   "cr_aff_none.txt"),
            0, "run --affected, nothing affected");
    ptext = cr_slurp("cr_aff_none.txt");
    cr_has(ptext, "hxci: no tests affected by 1 changed file");
    free(ptext);

    cr_exit(cr_run("run --since HEAD", "cr_aff_bad.txt"), 2,
            "--since without --affected");
}

/* --since asks git; runs only where git is installed. */
static void cr_affected_git(void)
{
    char *ptext;

    if (system("git --version > cr_git.txt 2>&1") != 0)
    {
        printf("skipped: git checks (no git)\n");
        return;
    }
    remove("src/with space.h");
    cr_write(".gitignore", "/*\n!/src/\n!/deps/\n!/.gitignore\n");
    if (system("git init -q && git add -A src deps .gitignore && "
               "git -c user.name=hxci -c user.email=hxci@example.invalid "
               "commit -q --allow-empty -m base > cr_git.txt 2>&1") != 0)
    {
        cr_that(0, "git repository for the --since checks", NULL);
        return;
    }
    cr_write("src/beta.c", "int beta_changed;\n");
    cr_exit(cr_run2("--config impact.toml affected --since HEAD",
                    "cr_git_out.txt", "cr_git_err.txt"),
            0, "affected --since HEAD");
    ptext = cr_slurp("cr_git_err.txt");
    cr_has(ptext, "hxci: 3 tests affected by 1 changed file");
    free(ptext);

    cr_write("src/beta.c", "int beta;\n");
    cr_write("src/with space.h", "/* untracked */\n");
    cr_exit(cr_run2("--config impact.toml affected", "cr_git_out.txt",
                    "cr_git_err.txt"),
            0, "affected, untracked file");
    ptext = cr_slurp("cr_git_err.txt");
    cr_has(ptext, "hxci: 12 tests affected by 1 changed file");
    free(ptext);

    cr_exit(cr_run("--config impact.toml affected --since no-such-rev",
                   "cr_git_bad.txt"),
            2, "affected --since a bad revision");
    ptext = cr_slurp("cr_git_bad.txt");
    cr_has(ptext, "git diff failed");
    free(ptext);
}

/*
 * The depfile cache: unchanged depfiles come from hxci_temp/cache/impact.txt
 * (shown by editing the cache), changed and removed ones do not.
 */
static void cr_impact_cache(void)
{
    char *ptext;

    /* Depfiles changed within 2 s of a cache write are read anyway. */
    while (time(NULL) - cr_depfiles_time < 3)
        cr_sleep_ms(200);
    cr_affected_one("impact.toml", "src/beta.c\n",
                    "hxci: 3 tests affected by 1 changed file", NULL, NULL);
    cr_file("hxci_temp/cache/impact.txt", 1);
    ptext = cr_slurp("hxci_temp/cache/impact.txt");
    cr_has(ptext, "hxci-impact 1\n");
    free(ptext);

    cr_that(cr_patch("hxci_temp/cache/impact.txt", "/src/beta.c\n",
                     "/src/bxta.c\n"),
            "impact.txt holds src/beta.c", NULL);
    cr_affected_one("impact.toml", "src/beta.c\n",
                    "hxci: 0 tests affected by 1 changed file", NULL,
                    "beta/plain");

    /* A changed depfile is read again. */
    cr_write("deps/beta/b.json",
             "{\"Version\":\"1.2\",\"Data\":{\"Source\":\"src\\\\beta.c\","
             "\"Includes\":[\"src\\\\shared.h\",\"src\\\\extra.h\"]}}\n");
    cr_affected_one("impact.toml", "src/extra.h\n",
                    "hxci: 3 tests affected by 1 changed file", "beta/plain",
                    "alpha/");
    cr_affected_one("impact.toml", "src/beta.c\n",
                    "hxci: 3 tests affected by 1 changed file", "beta/plain",
                    NULL);

    /* A removed depfile's rules go with it. */
    cr_affected_one("impact3.toml", "src/b3.c\n", "hxci: 3 tests affected",
                    NULL, NULL);
    remove("deps3/beta.d");
    cr_affected_one("impact3.toml", "src/b3.c\n",
                    "hxci: 0 tests affected by 1 changed file", NULL,
                    "beta/plain");
    cr_write("deps3/beta.d", "run_tests_beta: src/b3.c\n");

    /* A damaged cache is ignored. */
    cr_write("hxci_temp/cache/impact.txt", "hxci-impact 1\nwritten_ms x\n");
    cr_affected_one("impact.toml", "src/beta.c\n",
                    "hxci: 3 tests affected by 1 changed file", NULL, NULL);
}

/*
 * The Rust harness (rust/hxtests): the binaries on their own, then under
 * hxci next to the C binaries. Skipped when cargo was not found.
 */
static void cr_rust(void)
{
    char *ptext;

    if (!cr_exists(CR_RS))
    {
        printf("skipped: rust checks (no cargo)\n");
        return;
    }
    cr_exit(cr_sh(CR_RS " --hxci-list", "cr_rs_list.txt"), 0,
            "rust --hxci-list");
    ptext = cr_slurp("cr_rs_list.txt");
    cr_has(ptext, "{\"hxtests\":1,\"suite\":\"rs\",\"lang\":\"rust\"");
    cr_has(ptext, "\"deps\":[\"alpha/setup\"],\"timeout_ms\":20000,");
    cr_has(ptext, "\"slots\":2,\"lock\":\"res\",\"outputs\":false,"
                  "\"inputs\":[\"cr_input*.txt\"]");
    cr_has(ptext, "{\"name\":\"writes\",\"suite\":\"rs\"");
    cr_has(ptext, "\"inputs\":[],\"retries\":1}");
    cr_has(ptext, "\"lock\":null,\"outputs\":true,");
    free(ptext);

    cr_exit(cr_sh(CR_RS, "cr_rs_all.txt"), 1, "rust standalone");
    ptext = cr_slurp("cr_rs_all.txt");
    cr_has(ptext, "hxtests: 7 passed, 5 failed, 2 blocked, 2 skipped");
    cr_has(ptext, "SKIP    rs/skips (no display here)");
    cr_has(ptext, "SKIP    rs/needs_skip (rs/skips skipped)");
    cr_has(ptext, "FAIL    rs/skip_after_fail (1 of 1 checks failed");
    cr_has(ptext, "rs.rs:18: check failed: 1 + 1 == 3 [2 vs 3]");
    cr_has(ptext, "FAIL    rs/fails (1 of 3 checks failed");
    cr_has(ptext, "require failed: 2 == 3 [2 vs 3]");
    cr_has(ptext, "FAIL    rs/requires (1 of 1 checks failed");
    cr_has(ptext, "rs.rs:40: panicked: index out of bounds");
    cr_has(ptext, "PASS    rs/caught_panic (1 check");
    cr_has(ptext, "BLOCKED rs/uses_c_setup (alpha/setup is in another binary: "
                  "run under hxci)");
    cr_has(ptext, "BLOCKED rs/after_fail (rs/fails failed)");
    cr_has(ptext, "note: hello 42");
    cr_has(ptext, "not a declared dependency");
    free(ptext);

    cr_exit(cr_sh(CR_RS " rs/reads", "cr_rs_one.txt"), 0,
            "rust standalone, one test");
    ptext = cr_slurp("cr_rs_one.txt");
    cr_has(ptext, "PASS    rs/writes");
    cr_has(ptext, "hxtests: 2 passed, 0 failed, 0 blocked");
    free(ptext);

    cr_exit(cr_sh(CR_RS " --assert=count fails", "cr_rs_count.txt"), 1,
            "rust --assert=count");
    ptext = cr_slurp("cr_rs_count.txt");
    cr_has(ptext, "FAIL    rs/fails (1 of 3 checks failed");
    cr_lacks(ptext, "check failed");
    free(ptext);

    cr_exit(cr_sh(CR_RSCYCLE " --hxci-list", "cr_rs_cycle.txt"), 2,
            "rust dependency cycle");
    ptext = cr_slurp("cr_rs_cycle.txt");
    cr_has(ptext, "dependency cycle");
    free(ptext);

    /* Under hxci: rs/uses_c_setup reads the C test's output. */
    cr_exit(cr_run("--config rust.toml run rs/", "cr_rs_hxci.txt"), 1,
            "hxci with C and Rust");
    ptext = cr_slurp("cr_rs_hxci.txt");
    cr_has(ptext, "PASS    alpha/setup");
    cr_has(ptext, "PASS    rs/uses_c_setup");
    cr_has(ptext, "PASS    rs/reads");
    cr_has(ptext, "FAIL    rs/fails (1 of 3 checks failed");
    cr_has(ptext, "rs.rs:18: check failed: 1 + 1 == 3 [2 vs 3]");
    cr_has(ptext, "rs.rs:40: panicked: index out of bounds");
    cr_has(ptext, "BLOCKED rs/after_fail (rs/fails failed)");
    cr_has(ptext, "note: hello 42");
    cr_has(ptext, "FLAKY   rs/flaky_rs (passed on attempt 2 of 2");
    cr_has(ptext, "SKIP    rs/skips (no display here)");
    cr_has(ptext, "note: looked for a display");
    cr_has(ptext, "SKIP    rs/needs_skip (rs/skips skipped)");
    cr_has(ptext, "FAIL    rs/skip_after_fail (1 of 1 checks failed");
    cr_has(ptext, "hxci: 8 passed, 1 flaky, 5 failed, 1 blocked, 2 skipped (");
    free(ptext);

    cr_exit(cr_run("--config rust.toml run rscrash/", "cr_rs_crash.txt"), 1,
            "hxci, Rust test that aborts");
    ptext = cr_slurp("cr_rs_crash.txt");
    cr_has(ptext, "CRASH   rscrash/aborts (");
    cr_has(ptext, "| about to abort");
    free(ptext);

    /* A Rust test's stored outputs reach its dependent from the cache. */
    cr_run("--config rust_cache.toml --temp cr_rcache run rs/reads",
           "cr_rs_c1.txt");
    cr_exit(cr_run("--config rust_cache.toml --temp cr_rcache run --no-cache "
                   "rs/writes",
                   "cr_rs_c2.txt"),
            0, "rust cache: store");
    cr_exit(cr_run("--config rust_cache.toml --temp cr_rcache run rs/reads",
                   "cr_rs_c3.txt"),
            0, "rust cache: reuse");
    ptext = cr_slurp("cr_rs_c3.txt");
    cr_has(ptext, "CACHED  rs/writes");
    cr_has(ptext, "CACHED  rs/reads");
    free(ptext);

    /* A Rust skip alone under hxci does not fail the run. */
    cr_exit(cr_run("--config rust.toml run rs/skips rs/needs_skip",
                   "cr_rs_skip.txt"),
            0, "hxci, Rust skips");
    ptext = cr_summary();
    cr_has(ptext, "{\"id\":\"rs/skips\",\"status\":\"skipped\"");
    free(ptext);
}

/* Is there a file in dir whose name starts with prefix? */
static int cr_dir_has(const char *dir, const char *prefix)
{
    char line[512];
    char *ptext;
    int found;

#if defined(_WIN32)
    snprintf(line, sizeof line, "dir /b \"%s\" > cr_dir.txt 2>&1", dir);
#else
    snprintf(line, sizeof line, "ls '%s' > cr_dir.txt 2>&1", dir);
#endif
    if (system(line) != 0)
        return 0;
    ptext = cr_slurp("cr_dir.txt");
    found = strstr(ptext, prefix) != NULL;
    free(ptext);
    return found;
}

/* Plain cargo test binaries (kind = "libtest"). */
static void cr_libtest(void)
{
    char *ptext;

    if (!cr_dir_has("libtest", "libtest_demo-"))
    {
        printf("skipped: libtest checks (no cargo)\n");
        return;
    }
    cr_exit(cr_run("--config libtest.toml list", "cr_lt_list.txt"), 0,
            "libtest list");
    ptext = cr_slurp("cr_lt_list.txt");
    cr_has(ptext, "libtest_demo/adds");
    cr_has(ptext, "libtest_demo/nested.works");
    cr_has(ptext, "libtest_demo/should_panic");
    cr_lacks(ptext, "ignored");
    cr_lacks(ptext, "?:0");
    free(ptext);

    cr_exit(cr_run("--config libtest.toml --temp cr_m6 run libtest_demo/",
                   "cr_lt_run.txt"),
            1, "libtest run");
    ptext = cr_slurp("cr_lt_run.txt");
    cr_has(ptext, "PASS    libtest_demo/adds");
    cr_has(ptext, "PASS    libtest_demo/should_panic");
    cr_has(ptext, "FAIL    libtest_demo/nested.fails (test failed");
    cr_has(ptext, "one is not two");
    cr_has(ptext, "hxci: 3 passed, 1 failed (");
    free(ptext);

    cr_exit(cr_run("--config libtest.toml --temp cr_m6 run libtest_demo/",
                   "cr_lt_run2.txt"),
            1, "libtest run, cached");
    ptext = cr_slurp("cr_lt_run2.txt");
    cr_has(ptext, "hxci: 0 passed, 3 cached, 1 failed (");
    free(ptext);

    /* A name the binary no longer has: exit 0, but no test ran. */
    cr_that(cr_patch("cr_m6/hxci_temp/cache/graph.json",
                     "\\\"run\\\":\\\"adds\\\"",
                     "\\\"run\\\":\\\"addz\\\""),
            "graph.json holds the libtest listing", NULL);
    cr_exit(cr_run("--config libtest.toml --temp cr_m6 run --no-cache "
                   "libtest_demo/adds",
                   "cr_lt_gone.txt"),
            1, "libtest, no test ran");
    ptext = cr_slurp("cr_lt_gone.txt");
    cr_has(ptext, "ERROR   libtest_demo/adds (no test ran: renamed, or ignored?");
    free(ptext);

    cr_exit(cr_run("--config libtest.toml run --inproc libtest_demo/nested.works",
                   "cr_lt_inproc.txt"),
            0, "libtest --inproc");
    ptext = cr_slurp("cr_lt_inproc.txt");
    cr_has(ptext, "test nested::works ... ok");
    cr_has(ptext, "test result: ok. 1 passed");
    free(ptext);
}

/* graph and graph --dot, coloured by the last run. */
static void cr_graph(void)
{
    char *ptext;

    cr_exit(cr_run("graph beta/", "cr_graph.txt"), 0, "graph");
    ptext = cr_slurp("cr_graph.txt");
    cr_has(ptext, "0     alpha/setup");
    cr_has(ptext, "1     beta/needs_alpha");
    cr_has(ptext, " alpha/setup");
    cr_has(ptext, "hxci: 5 tests, longest chain 2");
    free(ptext);

    cr_run("--temp cr_m6 run beta/", "cr_graph_run.txt");
    cr_exit(cr_run("--temp cr_m6 graph --dot beta/", "cr_graph_dot.txt"), 0,
            "graph --dot");
    ptext = cr_slurp("cr_graph_dot.txt");
    cr_has(ptext, "digraph hxci {");
    cr_has(ptext, "subgraph \"cluster_beta\"");
    cr_has(ptext, "\"alpha/setup\" -> \"beta/needs_alpha\";");
    cr_has(ptext, "\"beta/plain\" [label=\"plain\", fillcolor=\"#b7e4b0\"]");
    cr_has(ptext, "\"alpha/fails\" [label=\"fails\", fillcolor=\"#f4a6a0\"]");
    cr_has(ptext, "\"beta/needs_fail\" [label=\"needs_fail\", "
                  "fillcolor=\"#dddddd\"]");
    free(ptext);
    cr_exit(cr_run("list --dot", "cr_graph_bad.txt"), 2, "--dot without graph");
}

/* runs, pin, unpin and clean, in their own temp folder. */
static void cr_manage(void)
{
    char first[128];
    char last[128];
    char path[512];
    char *ptext;

    cr_run("--temp cr_m6/m run beta/plain", "cr_m_run.txt");
    cr_last_run_in("cr_m6/m", first, sizeof first);
    cr_run("--temp cr_m6/m run beta/plain", "cr_m_run.txt");
    cr_last_run_in("cr_m6/m", last, sizeof last);

    cr_exit(cr_run("--temp cr_m6/m runs", "cr_m_runs.txt"), 0, "runs");
    ptext = cr_slurp("cr_m_runs.txt");
    cr_has(ptext, "hxci: 2 runs, 0 pinned");
    cr_has(ptext, "1 passed  (last)");
    free(ptext);

    cr_exit(cr_run("--temp cr_m6/m pin", "cr_m_pin.txt"), 0, "pin");
    ptext = cr_slurp("cr_m_pin.txt");
    cr_has(ptext, "hxci: pinned ");
    cr_has(ptext, last);
    free(ptext);
    cr_exit(cr_run("--temp cr_m6/m pin no-such-run", "cr_m_pin2.txt"), 2,
            "pin an unknown run");
    cr_exit(cr_run("--temp cr_m6/m runs", "cr_m_runs.txt"), 0, "runs again");
    ptext = cr_slurp("cr_m_runs.txt");
    cr_has(ptext, "hxci: 2 runs, 1 pinned");
    free(ptext);

    /* A run left behind by a process that is gone. */
    cr_mkdir("cr_m6/m/hxci_temp/runs/00000000-000000-000-dead");
    cr_write("cr_m6/m/hxci_temp/runs/00000000-000000-000-dead/running.lock",
             "0\n");
    cr_exit(cr_run("--temp cr_m6/m runs", "cr_m_runs.txt"), 0, "runs, stale");
    ptext = cr_slurp("cr_m_runs.txt");
    cr_has(ptext, "stale");
    free(ptext);
    cr_exit(cr_run("--temp cr_m6/m clean", "cr_m_clean.txt"), 0, "clean");
    ptext = cr_slurp("cr_m_clean.txt");
    cr_has(ptext, "hxci: removed 1 run; kept 1 pinned or running");
    free(ptext);
    cr_file("cr_m6/m/hxci_temp/runs/00000000-000000-000-dead/running.lock", 0);
    snprintf(path, sizeof path, "cr_m6/m/hxci_temp/runs/%s/summary.json",
             first);
    cr_file(path, 1);

    cr_exit(cr_run("--temp cr_m6/m clean --all", "cr_m_clean.txt"), 0,
            "clean --all");
    ptext = cr_slurp("cr_m_clean.txt");
    cr_has(ptext, "hxci: removed 1 run, the cache, durations; kept 1 pinned");
    free(ptext);
    cr_file(path, 0);
    snprintf(path, sizeof path, "cr_m6/m/hxci_temp/runs/%s/summary.json", last);
    cr_file(path, 1);

    cr_exit(cr_run2("--temp cr_m6/m unpin last", "cr_m_unpin.txt", NULL), 0,
            "unpin");
    ptext = cr_slurp("cr_m_unpin.txt");
    cr_has(ptext, "hxci: unpinned ");
    free(ptext);
    cr_exit(cr_run("--temp cr_m6/m unpin", "cr_m_unpin2.txt"), 2,
            "unpin needs a run");
    cr_exit(cr_run("--temp cr_m6/m clean --dot", "cr_m_bad.txt"), 2,
            "clean --dot");
}

/* The warning about a hxci_temp that git does not ignore. */
static void cr_git_warning(void)
{
    char *ptext;

    if (system("git --version > cr_git.txt 2>&1") != 0 ||
        !cr_exists(".git/HEAD"))
    {
        printf("skipped: git warning checks (no git)\n");
        return;
    }
    /* runner/.gitignore ignores everything but src/ and deps/. */
    cr_rmtree("src/gw");
    cr_run("--temp src/gw list", "cr_gw1.txt");
    ptext = cr_slurp("cr_gw1.txt");
    cr_has(ptext, "is in a git work tree but not ignored; add hxci_temp/ to "
                  ".gitignore");
    free(ptext);
    cr_run("--temp src/gw list", "cr_gw2.txt");
    ptext = cr_slurp("cr_gw2.txt");
    cr_lacks(ptext, "warning");
    free(ptext);
    cr_run("--temp cr_m6/gw list", "cr_gw3.txt");
    ptext = cr_slurp("cr_gw3.txt");
    cr_lacks(ptext, "warning");
    free(ptext);
    cr_rmtree("src/gw");
}

/*
 * A --temp deep enough that every file of a run is past Windows' old
 * 260-character limit (MAX_PATH). Five 40-character folders under
 * cr_long, then hxci_temp/runs/<run>/<suite>/<test>/events.jsonl.
 */
#define CR_LONG_SEG "long_path_segment_0123456789abcdefghijkl"
#define CR_LONG                                                       \
    "cr_long/" CR_LONG_SEG "/" CR_LONG_SEG "/" CR_LONG_SEG "/" CR_LONG_SEG \
    "/" CR_LONG_SEG

static void cr_long_paths(void)
{
    char *ptext;

    cr_rmtree("cr_long");
    /* alpha/setup and its dependents use hxtests_fopen in deep folders. */
    cr_exit(cr_run("--config cache.toml --temp " CR_LONG
                   " run beta/plain alpha/fails alpha/uses_setup"
                   " beta/needs_alpha",
                   "cr_long1.txt"),
            1, "long paths: run");
    ptext = cr_slurp("cr_long1.txt");
    cr_has(ptext, "PASS    beta/plain");
    cr_has(ptext, "PASS    alpha/setup");
    cr_has(ptext, "PASS    alpha/uses_setup");
    cr_has(ptext, "PASS    beta/needs_alpha");
    cr_has(ptext, "FAIL    alpha/fails (1 of 3 checks failed");
    cr_has(ptext, "check failed: 1 + 1 == 3 [2 vs 3]");
    cr_has(ptext, "hxci: 4 passed, 1 failed (");
    free(ptext);

    cr_exit(cr_run("--config cache.toml --temp " CR_LONG " run beta/plain",
                   "cr_long2.txt"),
            0, "long paths: cached");
    ptext = cr_slurp("cr_long2.txt");
    cr_has(ptext, "CACHED  beta/plain");
    free(ptext);

    if (cr_exists(CR_RS))
    {
        cr_exit(cr_run("--config rust_cache.toml --temp " CR_LONG
                       " run rs/passes rs/fails rs/uses_c_setup",
                       "cr_long3.txt"),
                1, "long paths: Rust");
        ptext = cr_slurp("cr_long3.txt");
        cr_has(ptext, "PASS    rs/passes");
        cr_has(ptext, "PASS    rs/uses_c_setup");
        cr_has(ptext, "rs.rs:18: check failed: 1 + 1 == 3 [2 vs 3]");
        free(ptext);
    }

    cr_exit(cr_run("--temp " CR_LONG " runs", "cr_long4.txt"), 0,
            "long paths: runs");
    ptext = cr_slurp("cr_long4.txt");
    cr_has(ptext, "4 passed, 1 failed");
    free(ptext);
    cr_exit(cr_run("--temp " CR_LONG " clean --all", "cr_long5.txt"), 0,
            "long paths: clean --all");
    ptext = cr_slurp("cr_long5.txt");
    cr_has(ptext, "hxci: removed ");
    cr_lacks(ptext, "could not remove");
    free(ptext);
    cr_rmtree("cr_long");
}

/*
 * Paths outside the ANSI code page: the run folder is named in Greek and
 * Chinese, given in a config file so this checker's own command lines (in
 * the ANSI code page on Windows) stay ASCII. C and Rust tests write and
 * read their output folders there, and the folder must exist under its
 * real name, not a code-page mangling of it.
 */
#define CR_UTF8_NAME \
    "\xcf\x84\xce\xb5\xcf\x83\xcf\x84_\xe6\xb8\xac\xe8\xa9\xa6"

static int cr_utf8_exists(void)
{
#if defined(_WIN32)
    struct _stat info;

    return _wstat(L"cr_utf8\\\u03c4\u03b5\u03c3\u03c4_\u6e2c\u8a66",
                  &info) == 0;
#else
    struct stat info;

    return stat("cr_utf8/" CR_UTF8_NAME, &info) == 0;
#endif
}

static void cr_utf8(void)
{
    int rust = cr_exists(CR_RS);
    char *ptext;

    cr_rmtree("cr_utf8");
    cr_write("utf8.toml", rust ? "temp = \"cr_utf8/" CR_UTF8_NAME "\"\n"
                                 "[[binaries]]\n"
                                 "glob = \"run_tests_*\"\n"
                                 "[[binaries]]\n"
                                 "glob = \"rust/run_tests_*\"\n"
                               : "temp = \"cr_utf8/" CR_UTF8_NAME "\"\n"
                                 "[[binaries]]\n"
                                 "glob = \"run_tests_*\"\n");
    cr_exit(cr_run(rust ? "--config utf8.toml run alpha/uses_setup "
                          "beta/needs_alpha rs/uses_c_setup"
                        : "--config utf8.toml run alpha/uses_setup "
                          "beta/needs_alpha",
                   "cr_utf8_1.txt"),
            0, "utf8: run");
    ptext = cr_slurp("cr_utf8_1.txt");
    cr_has(ptext, "PASS    alpha/setup");
    cr_has(ptext, "PASS    alpha/uses_setup");
    cr_has(ptext, "PASS    beta/needs_alpha");
    if (rust)
        cr_has(ptext, "PASS    rs/uses_c_setup");
    cr_has(ptext, CR_UTF8_NAME);
    free(ptext);
    cr_that(cr_utf8_exists(), "utf8: the run folder has its real name", NULL);

    cr_exit(cr_run("--config utf8.toml run alpha/uses_setup",
                   "cr_utf8_2.txt"),
            0, "utf8: cached");
    ptext = cr_slurp("cr_utf8_2.txt");
    cr_has(ptext, "CACHED  alpha/uses_setup");
    free(ptext);
    cr_rmtree("cr_utf8");
}

static void cr_clear_flaky(void)
{
    remove("cr_flaky_ok.txt");
    remove("cr_flaky_twice.txt");
    remove("cr_crash_once.txt");
    remove("cr_flaky_rs.txt");
}

/* .retries and the FLAKY status (milestone 7). */
static void cr_retries(void)
{
    char run[128];
    char path[512];
    char *ptext;

    cr_clear_flaky();
    cr_exit(cr_run("--config sched.toml run -j 2 --junit cr_flaky.xml "
                   "sched/flaky_ok sched/flaky_twice sched/always_fails "
                   "sched/needs_flaky sched/crash_once",
                   "cr_flaky.txt"),
            1, "retries");
    ptext = cr_slurp("cr_flaky.txt");
    cr_has(ptext, "FLAKY   sched/flaky_ok (passed on attempt 2 of 2");
    cr_has(ptext, "FLAKY   sched/flaky_twice (passed on attempt 3 of 3");
    cr_has(ptext, "FLAKY   sched/crash_once (passed on attempt 2 of 2");
    cr_has(ptext, "attempt 1 failed: 1 of 1 checks failed");
    cr_has(ptext, "attempt 1 crashed: ");
    cr_has(ptext, "| crashing on the first attempt");
    cr_has(ptext, "FAIL    sched/always_fails (1 of 1 checks failed; failed "
                  "all 3 attempts");
    cr_has(ptext, "PASS    sched/needs_flaky");
    cr_has(ptext, "hxci: 1 passed, 3 flaky, 1 failed (");
    free(ptext);

    ptext = cr_summary();
    cr_has(ptext, "{\"id\":\"sched/flaky_twice\",\"status\":\"flaky\"");
    cr_that(cr_field(ptext, "sched/flaky_twice", "attempts") == 3 &&
                cr_field(ptext, "sched/always_fails", "attempts") == 3 &&
                cr_field(ptext, "sched/needs_flaky", "attempts") == 1,
            "attempts in summary.json", ptext);
    cr_has(ptext, "\"counts\":{\"pass\":1,\"cached\":0,\"flaky\":3,"
                  "\"fail\":1,");
    free(ptext);
    cr_last_run(run, sizeof run);
    snprintf(path, sizeof path, "hxci_temp/runs/%s/sched/flaky_twice/log.3.txt",
             run);
    cr_file(path, 1);
    snprintf(path, sizeof path,
             "hxci_temp/runs/%s/sched/flaky_twice/events.2.jsonl", run);
    cr_file(path, 1);

    ptext = cr_slurp("cr_flaky.xml");
    cr_has(ptext, "<flakyFailure type=\"fail\" message=\"1 of 1 checks "
                  "failed\">");
    cr_has(ptext, "<flakyFailure type=\"crash\" message=\"");
    cr_has(ptext, "tests=\"5\" failures=\"1\" errors=\"0\" skipped=\"0\"");
    free(ptext);

    /* --strict: a flaky pass fails the run. */
    cr_clear_flaky();
    cr_exit(cr_run("--config sched.toml run --strict sched/flaky_ok",
                   "cr_strict.txt"),
            1, "--strict with a flaky test");
    cr_clear_flaky();
    cr_exit(cr_run("--config sched.toml run sched/flaky_ok", "cr_strict2.txt"),
            0, "a flaky test without --strict");

    /* A flaky pass is not cached; a clean pass is. */
    cr_clear_flaky();
    cr_run("--config sched_cache.toml --temp cr_m7 run sched/flaky_ok",
           "cr_fc1.txt");
    cr_run("--config sched_cache.toml --temp cr_m7 run sched/flaky_ok",
           "cr_fc2.txt");
    ptext = cr_slurp("cr_fc2.txt");
    cr_has(ptext, "PASS    sched/flaky_ok");
    free(ptext);
    cr_run("--config sched_cache.toml --temp cr_m7 run sched/flaky_ok",
           "cr_fc3.txt");
    ptext = cr_slurp("cr_fc3.txt");
    cr_has(ptext, "CACHED  sched/flaky_ok");
    free(ptext);

    /* On its own, a binary does not retry. */
    cr_exit(cr_sh(CR_SCHED " always_fails", "cr_noretry.txt"), 1,
            "standalone does not retry");
    ptext = cr_slurp("cr_noretry.txt");
    cr_has(ptext, "FAIL    sched/always_fails (1 of 1 checks failed");
    cr_has(ptext, "hxtests: 0 passed, 1 failed, 0 blocked");
    free(ptext);
    cr_clear_flaky();
}

/* hxtests_skip and the SKIPPED status. */
static void cr_skip(void)
{
    char *ptext;

    cr_exit(cr_run("--config sched.toml run -j 2 --junit cr_skip.xml "
                   "sched/skip_me sched/needs_skip",
                   "cr_skip.txt"),
            0, "skipped tests do not fail the run");
    ptext = cr_slurp("cr_skip.txt");
    cr_has(ptext, "SKIP    sched/skip_me (no display here)");
    cr_has(ptext, "note: looked for a display");
    cr_has(ptext, "SKIP    sched/needs_skip (sched/skip_me skipped)");
    cr_has(ptext, "hxci: 0 passed, 2 skipped (");
    free(ptext);
    ptext = cr_summary();
    cr_has(ptext, "{\"id\":\"sched/skip_me\",\"status\":\"skipped\"");
    cr_has(ptext, "{\"id\":\"sched/needs_skip\",\"status\":\"skipped\"");
    free(ptext);
    ptext = cr_slurp("cr_skip.xml");
    cr_has(ptext, "<skipped message=\"no display here\"/>");
    cr_has(ptext, "<skipped message=\"sched/skip_me skipped\"/>");
    free(ptext);

    cr_exit(cr_run("--config sched.toml run sched/skip_after_fail",
                   "cr_skip2.txt"),
            1, "a failed check before a skip");
    ptext = cr_slurp("cr_skip2.txt");
    cr_has(ptext, "FAIL    sched/skip_after_fail (1 of 1 checks failed");
    free(ptext);

    /* A skip does not stop a --fail-fast run. */
    cr_exit(cr_run("--config sched.toml run --fail-fast -j 1 sched/skip_me "
                   "sched/free_x",
                   "cr_skip3.txt"),
            0, "--fail-fast and a skip");
    ptext = cr_slurp("cr_skip3.txt");
    cr_has(ptext, "PASS    sched/free_x");
    free(ptext);

    /* A skip is not cached: the next run tries again. */
    cr_run("--config sched_cache.toml --temp cr_skipc run sched/skip_me",
           "cr_skipc1.txt");
    cr_run("--config sched_cache.toml --temp cr_skipc run sched/skip_me",
           "cr_skipc2.txt");
    ptext = cr_slurp("cr_skipc2.txt");
    cr_has(ptext, "SKIP    sched/skip_me");
    free(ptext);

    /* On its own. */
    cr_exit(cr_sh(CR_SCHED " skip_me needs_skip", "cr_skip4.txt"), 0,
            "standalone skips");
    ptext = cr_slurp("cr_skip4.txt");
    cr_has(ptext, "SKIP    sched/skip_me (no display here)");
    cr_has(ptext, "SKIP    sched/needs_skip (sched/skip_me skipped)");
    cr_has(ptext, "hxtests: 0 passed, 0 failed, 0 blocked, 2 skipped");
    free(ptext);
}

/* keep_runs = 3 in hxci.toml. */
/* Whether a comes before b in text (both present). */
static int cr_in_order(const char *text, const char *a, const char *b)
{
    const char *pa = strstr(text, a);
    const char *pb = strstr(text, b);

    return pa && pb && pa < pb;
}

#define CR_EV_RUN "{\"ev\":\"run\",\"t\":0,\"hxci\":\""
#define CR_EV_NONE "{\"ev\":\"done\",\"t\":0,\"ms\":0,\"exit\":0,"

static void cr_events(void)
{
    char *ptext;
    const char *plast;

    /* A failure, what it blocks, and a pass. */
    cr_exit(cr_run("run -j 2 --events cr_ev.jsonl alpha/after_fail "
                   "beta/plain",
                   "cr_ev.txt"),
            1, "--events");
    ptext = cr_slurp("cr_ev.jsonl");
    cr_that(strncmp(ptext, CR_EV_RUN, sizeof CR_EV_RUN - 1) == 0,
            "--events starts with the run", ptext);
    cr_has(ptext, "\"tests\":[\"alpha/fails\",\"alpha/after_fail\","
                  "\"beta/plain\"]}\n");
    cr_has(ptext, "{\"ev\":\"start\",\"t\":");
    cr_has(ptext, "\"id\":\"alpha/fails\",\"slots\":1}\n");
    cr_has(ptext, "\"id\":\"alpha/fails\",\"status\":\"fail\",");
    cr_has(ptext, "\"id\":\"alpha/after_fail\",\"status\":\"blocked\",");
    cr_has(ptext, "\"id\":\"beta/plain\",\"status\":\"pass\",");
    cr_has(ptext, "check failed: 1 + 1 == 3");
    cr_lacks(ptext, "\"id\":\"alpha/after_fail\",\"slots\"");   /* never started */
    cr_that(cr_in_order(ptext, "\"id\":\"alpha/fails\",\"slots\"",
                        "\"id\":\"alpha/fails\",\"status\""),
            "--events: start before end", ptext);
    cr_that(cr_in_order(ptext, "\"id\":\"alpha/fails\",\"status\"",
                        "\"id\":\"alpha/after_fail\",\"status\""),
            "--events: blocked after its cause", ptext);
    plast = strstr(ptext, "{\"ev\":\"done\",");
    cr_that(plast && strchr(plast, '\n') && !strchr(plast, '\n')[1],
            "--events ends with done", ptext);
    cr_has(ptext, "\"exit\":1,\"counts\":{\"pass\":1,\"cached\":0,"
                  "\"flaky\":0,\"fail\":1,");
    free(ptext);

    /* A retry, then a flaky pass. */
    cr_clear_flaky();
    cr_exit(cr_run("--config sched.toml run --events cr_ev_retry.jsonl "
                   "sched/flaky_ok",
                   "cr_ev_retry.txt"),
            0, "--events with a retry");
    ptext = cr_slurp("cr_ev_retry.jsonl");
    cr_has(ptext, "{\"ev\":\"retry\",\"t\":");
    cr_has(ptext, "\"id\":\"sched/flaky_ok\",\"attempt\":2,\"of\":2,"
                  "\"status\":\"fail\",\"detail\":\"1 of 1 checks failed");
    cr_has(ptext, "\"id\":\"sched/flaky_ok\",\"status\":\"flaky\",");
    cr_has(ptext, "\"exit\":0,");
    free(ptext);

    /* Nothing affected: only done. */
    cr_write("cr_changed.txt", "src/other.c\n");
    cr_exit(cr_run("--config impact.toml run --affected --changed "
                   "cr_changed.txt --events cr_ev_none.jsonl",
                   "cr_ev_none.txt"),
            0, "--events, nothing affected");
    ptext = cr_slurp("cr_ev_none.jsonl");
    cr_that(strncmp(ptext, CR_EV_NONE, sizeof CR_EV_NONE - 1) == 0,
            "--events, nothing affected: done", ptext);
    free(ptext);

    cr_exit(cr_run("run --events no_such_dir/x.jsonl beta/plain",
                   "cr_ev_bad.txt"),
            2, "--events into a missing directory");
    ptext = cr_slurp("cr_ev_bad.txt");
    cr_has(ptext, "cannot write");
    cr_lacks(ptext, "PASS    beta/plain");
    free(ptext);
    cr_exit(cr_run("list --events cr_ev_list.jsonl", "cr_ev_list.txt"), 2,
            "--events with list");
    ptext = cr_slurp("cr_ev_list.txt");
    cr_has(ptext, "--events goes with run");
    free(ptext);
}

static void cr_retention(void)
{
    char names[4][128];
    char path[512];
    int i;

    cr_mkdir("hxci_temp/runs/00000000-000000-000-dead");
    cr_write("hxci_temp/runs/00000000-000000-000-dead/running.lock",
             "999999\n");
    cr_mkdir("hxci_temp/runs/00000000-000000-000-pin0");
    cr_write("hxci_temp/runs/00000000-000000-000-pin0/keep.txt", "keep\n");
    cr_write("hxci_temp/pinned.txt", "00000000-000000-000-pin0\n");
    cr_mkdir("hxci_temp/runs/00000000-000000-000-old0");
    cr_write("hxci_temp/runs/00000000-000000-000-old0/x.txt", "x\n");
    for (i = 0; i < 4; i++)
    {
        cr_exit(cr_run("run beta/plain", "cr_keepruns.txt"), 0,
                "retention run");
        cr_last_run(names[i], sizeof names[i]);
    }
    snprintf(path, sizeof path, "hxci_temp/runs/%s/summary.json", names[0]);
    cr_file(path, 0);
    for (i = 1; i < 4; i++)
    {
        snprintf(path, sizeof path, "hxci_temp/runs/%s/summary.json",
                 names[i]);
        cr_file(path, 1);
    }
    cr_file("hxci_temp/runs/00000000-000000-000-dead/running.lock", 1);
    cr_file("hxci_temp/runs/00000000-000000-000-pin0/keep.txt", 1);
    cr_file("hxci_temp/runs/00000000-000000-000-old0/x.txt", 0);
}

int main(void)
{
    cr_write("hxci.toml", "# written by check_runner\n"
                          "keep_runs = 3\n"
                          "cache = false\n"
                          "\n"
                          "[[binaries]]\n"
                          "glob = \"run_tests_*\"\n");
    cr_write("bad.toml", "[[binaries]]\n"
                         "glob = 'bad/run_tests_*'  # a literal string\n");
    cr_write("sched.toml", "keep_runs = 3\n"
                           "cache = false\n"
                           "[[binaries]]\n"
                           "glob = \"sched/run_tests_*\"\n");
    cr_write("cache.toml", "[[binaries]]\n"
                           "glob = \"run_tests_*\"\n");
    cr_write("sched_cache.toml", "[[binaries]]\n"
                                 "glob = \"sched/run_tests_*\"\n");
    cr_write("trim.toml", "cache_max_mb = 1\n"
                          "[[binaries]]\n"
                          "glob = \"run_tests_*\"\n");
    cr_write("impact.toml", "cache = false\n"
                            "[[binaries]]\n"
                            "glob = \"run_tests_alpha*\"\n"
                            "depfiles = \"deps/alpha/*.d\"\n"
                            "[[binaries]]\n"
                            "glob = \"run_tests_beta*\"\n"
                            "depfiles = \"deps/beta/*\"\n");
    cr_write("rust.toml", "cache = false\n"
                          "[[binaries]]\n"
                          "glob = \"run_tests_*\"\n"
                          "[[binaries]]\n"
                          "glob = \"rust/run_tests_*\"\n");
    cr_write("libtest.toml", "[[binaries]]\n"
                             "glob = \"libtest/libtest_demo-*\"\n"
                             "kind = \"libtest\"\n");
    cr_write("rust_cache.toml", "[[binaries]]\n"
                                "glob = \"run_tests_*\"\n"
                                "[[binaries]]\n"
                                "glob = \"rust/run_tests_*\"\n");
    cr_write("impact2.toml", "cache = false\n"
                             "[[binaries]]\n"
                             "glob = \"run_tests_*\"\n");
    cr_write("impact3.toml", "cache = false\n"
                             "[[binaries]]\n"
                             "glob = \"run_tests_*\"\n"
                             "depfiles = \"deps3/*.d\"\n");
    cr_write("impact4.toml", "cache = false\n"
                             "[[binaries]]\n"
                             "glob = \"sched/run_tests_*\"\n"
                             "depfiles = \"deps4/*.d\"\n");
    cr_mkdir("src");
    cr_write("src/alpha.c", "int alpha;\n");
    cr_write("src/beta.c", "int beta;\n");
    cr_write("src/shared.h", "int shared;\n");
    cr_mkdir("deps");
    cr_mkdir("deps/alpha");
    cr_mkdir("deps/beta");
    cr_mkdir("deps3");
    cr_mkdir("deps4");
    cr_write("deps/alpha/a.d", "# a comment line\n"
                               "obj/r_alpha.o: src/alpha.c \\\n"
                               "  src/shared.h src/with\\ space.h\n"
                               "\n"
                               "src/shared.h:\n");
    cr_write("deps/beta/b.json",
             "{\"Version\":\"1.2\",\"Data\":{\"Source\":\"src\\\\beta.c\","
             "\"Includes\":[\"src\\\\shared.h\"]}}\n");
    cr_write("deps3/beta.d", "run_tests_beta: src/b3.c\n");
    cr_write("deps3/common.d", "x.o: src/common3.c\n");
    cr_write("deps4/s.d", "x.o: src/sched.c\n");
    cr_depfiles_time = time(NULL);

    /* Leftovers of an earlier run would change orders and cache hits. */
    cr_rmtree("hxci_temp");
    cr_rmtree("cr_tmp");
    cr_rmtree("cr_tmp_ff");
    cr_rmtree("cr_cache");
    cr_rmtree("cr_trim");
    cr_rmtree("cr_rcache");
    cr_rmtree("cr_m6");
    cr_rmtree("cr_m7");
    cr_clear_flaky();

    /* Matches the glob but is not a program: discovery must skip it. */
    cr_write("run_tests_readme.txt", "not a test binary\n");
    cr_full_run();
    cr_selection();
    cr_errors();
    cr_reports();
    cr_scheduling();
    cr_cache();
    cr_cache_trim();
    cr_affected();
    cr_affected_git();
    cr_impact_cache();
    cr_rust();
    cr_libtest();
    cr_graph();
    cr_manage();
    cr_git_warning();
    cr_long_paths();
    cr_utf8();
    cr_retries();
    cr_skip();
    cr_events();
    cr_retention();
    printf("check_runner: %d of %d checks passed\n", cr_count - cr_failures,
           cr_count);
    return cr_failures ? 1 : 0;
}
