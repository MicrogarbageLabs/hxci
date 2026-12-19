/*
 * check.c - runs the fixture binaries and checks what they report.
 * Run it from the directory that holds the fixtures. Exit 0 if all is well.
 */
#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200112L
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#include <direct.h>
#define CHECK_EXE(name) ".\\" name ".exe"
#else
#include <sys/stat.h>
#include <sys/wait.h>
#define CHECK_EXE(name) "./" name
#endif

static int check_count;
static int check_failures;

static void check_setenv(const char *name, const char *value)
{
#if defined(_WIN32)
    _putenv_s(name, value ? value : "");
#else
    if (value)
        setenv(name, value, 1);
    else
        unsetenv(name);
#endif
}

static void check_mkdir(const char *path)
{
#if defined(_WIN32)
    _mkdir(path);
#else
    mkdir(path, 0777);
#endif
}

/* Run a command with stdout and stderr into a file; returns the exit code. */
static int check_run(const char *command, const char *output)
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

/* The whole file as a string; "" if it cannot be read. Caller frees. */
static char *check_slurp(const char *path)
{
    FILE *pfile = fopen(path, "rb");
    char *ptext;
    long size;

    if (!pfile)
    {
        ptext = (char *)calloc(1, 1);
        return ptext;
    }
    fseek(pfile, 0, SEEK_END);
    size = ftell(pfile);
    fseek(pfile, 0, SEEK_SET);
    ptext = (char *)calloc((size_t)size + 1, 1);
    if (ptext && size > 0 && fread(ptext, 1, (size_t)size, pfile) != (size_t)size)
        ptext[0] = '\0';
    fclose(pfile);
    return ptext;
}

static int check_exists(const char *path)
{
    FILE *pfile = fopen(path, "rb");

    if (!pfile)
        return 0;
    fclose(pfile);
    return 1;
}

static void check_that(int ok, const char *what, const char *text)
{
    check_count++;
    if (ok)
        return;
    check_failures++;
    printf("FAILED: %s\n", what);
    if (text)
        printf("---- output ----\n%s\n----------------\n", text);
}

static void check_exit(int got, int want, const char *what)
{
    char line[256];

    snprintf(line, sizeof line, "%s: exit %d, wanted %d", what, got, want);
    check_that(got == want, line, NULL);
}

static void check_has(const char *text, const char *needle)
{
    char line[512];

    snprintf(line, sizeof line, "output has '%s'", needle);
    check_that(strstr(text, needle) != NULL, line, text);
}

static void check_lacks(const char *text, const char *needle)
{
    char line[512];

    snprintf(line, sizeof line, "output lacks '%s'", needle);
    check_that(strstr(text, needle) == NULL, line, text);
}

static void check_list(void)
{
    char *ptext;

    check_exit(check_run(CHECK_EXE("fixture") " --hxci-list", "c_list.txt"),
               0, "--hxci-list");
    ptext = check_slurp("c_list.txt");
    check_has(ptext, "{\"hxtests\":1,\"suite\":\"fixture\",\"lang\":\"c\"");
    check_has(ptext, "{\"name\":\"reads_output\",\"suite\":\"fixture\"");
    check_has(ptext, "\"deps\":[\"fixture/writes_output\"]");
    check_has(ptext, "\"deps\":[\"other/thing\"]");
    check_has(ptext, "\"deps\":[\"fixture/b_one\",\"fixture/writes_output\"]");
    check_has(ptext, "\"timeout_ms\":5000,\"slots\":2,\"lock\":\"fxpak\","
                     "\"outputs\":false,\"inputs\":[\"data/*.bin\"]");
    check_has(ptext, "\"timeout_ms\":60000,\"slots\":1,\"lock\":null,"
                     "\"outputs\":true");
    free(ptext);

    check_exit(check_run(CHECK_EXE("fixture") " --list", "c_list2.txt"), 0,
               "--list");
    ptext = check_slurp("c_list2.txt");
    check_has(ptext, "fixture/b_two");
    check_has(ptext, "needs fixture/b_one, fixture/writes_output");
    free(ptext);
}

static void check_standalone(void)
{
    char *ptext;

    check_exit(check_run(CHECK_EXE("fixture"), "c_all.txt"), 1, "run all");
    ptext = check_slurp("c_all.txt");
    check_has(ptext, "PASS    fixture/pass_basic (8 checks");
    check_has(ptext, "PASS    fixture/writes_output");
    check_has(ptext, "PASS    fixture/reads_output");
    check_has(ptext, "FAIL    fixture/fails_check (1 of 3 checks failed");
    check_has(ptext, "BLOCKED fixture/blocked_by_fail "
                     "(fixture/fails_check failed)");
    check_has(ptext, "BLOCKED fixture/blocked_chain "
                     "(fixture/blocked_by_fail blocked)");
    check_has(ptext, "BLOCKED fixture/cross_suite (other/thing is in another "
                     "binary: run under hxci)");
    check_has(ptext, "PASS    fixture/b_two");
    check_has(ptext, "hxtests: 7 passed, 4 failed, 3 blocked");
    check_has(ptext, "check failed: 1 + 1 == 3 [2 vs 3]");
    free(ptext);

    check_exit(check_run(CHECK_EXE("fixture") " reads_output", "c_one.txt"),
               0, "run reads_output");
    ptext = check_slurp("c_one.txt");
    check_has(ptext, "PASS    fixture/writes_output");
    check_has(ptext, "PASS    fixture/reads_output");
    check_lacks(ptext, "pass_basic");
    check_has(ptext, "hxtests: 2 passed, 0 failed, 0 blocked");
    free(ptext);

    check_exit(check_run(CHECK_EXE("fixture") " fixture/b_two", "c_b2.txt"),
               0, "run b_two");
    ptext = check_slurp("c_b2.txt");
    check_has(ptext, "hxtests: 4 passed, 0 failed, 0 blocked");
    free(ptext);

    check_exit(check_run(CHECK_EXE("fixture") " blocked_chain", "c_chain.txt"),
               1, "run blocked_chain");
    ptext = check_slurp("c_chain.txt");
    check_has(ptext, "hxtests: 0 passed, 1 failed, 2 blocked");
    free(ptext);

    check_exit(check_run(CHECK_EXE("fixture") " fails_typed", "c_typed.txt"),
               1, "run fails_typed");
    ptext = check_slurp("c_typed.txt");
    check_has(ptext, "check failed: \"abc\" == \"abd\" [\"abc\" vs \"abd\"]");
    check_has(ptext, "check failed: 7u == 8u [7 vs 8]");
    check_has(ptext, "[byte 2: 0x03 vs 0x09]");
    check_has(ptext, "check failed: 1.0 ~= 1.5 [1 vs 1.5 (eps 0.1)]");
    check_has(ptext, "check failed: 4 != 4 [4 vs 4]");
    check_has(ptext, "check failed: NULL == \"x\" [NULL vs \"x\"]");
    check_has(ptext, "fixture/fails_typed (6 of 6 checks failed");
    free(ptext);

    check_exit(check_run(CHECK_EXE("fixture") " fails_require", "c_req.txt"),
               1, "run fails_require");
    ptext = check_slurp("c_req.txt");
    check_has(ptext, "require failed: 0 == 1");
    check_lacks(ptext, "after require");
    free(ptext);

    check_exit(check_run(CHECK_EXE("fixture") " notes", "c_note.txt"), 0,
               "run notes");
    ptext = check_slurp("c_note.txt");
    check_has(ptext, "note: hello 42");
    free(ptext);

    check_exit(check_run(CHECK_EXE("fixture") " bad_dep_dir", "c_bad.txt"), 1,
               "run bad_dep_dir");
    ptext = check_slurp("c_bad.txt");
    check_has(ptext, "hxtests_dep_dir(\"pass_basic\"): not a declared "
                     "dependency");
    check_lacks(ptext, "after bad dep dir");
    free(ptext);

    check_exit(check_run(CHECK_EXE("fixture") " --assert=count fails_check",
                         "c_count.txt"),
               1, "--assert=count");
    ptext = check_slurp("c_count.txt");
    check_has(ptext, "FAIL    fixture/fails_check (1 of 3 checks failed");
    check_lacks(ptext, "check failed:");
    free(ptext);

    check_exit(check_run(CHECK_EXE("fixture") " no_such_test", "c_nope.txt"),
               2, "unknown test");
    ptext = check_slurp("c_nope.txt");
    check_has(ptext, "unknown test 'no_such_test'");
    free(ptext);

    check_exit(check_run(CHECK_EXE("fixture") " --bogus", "c_opt.txt"), 2,
               "unknown option");
    check_exit(check_run(CHECK_EXE("fixture") " --assert=loud", "c_mode.txt"),
               2, "unknown assert mode");
}

static void check_hxci_run(void)
{
    char *ptext;

    check_mkdir("c_out");
    remove("c_out/payload.txt");
    check_setenv("HXCI_TEST_DIR", "c_out");

    remove("c_ev1.jsonl");
    check_setenv("HXCI_EVENTS", "c_ev1.jsonl");
    check_exit(check_run(CHECK_EXE("fixture") " --hxci-run fixture/fails_require",
                         "c_r1.txt"),
               1, "--hxci-run fails_require");
    ptext = check_slurp("c_ev1.jsonl");
    check_has(ptext, "{\"ev\":\"assert\",\"kind\":\"require\",\"file\":");
    check_has(ptext, "\"expr\":\"0 == 1\",\"a\":null,\"b\":null,\"msg\":null}");
    check_has(ptext, "{\"ev\":\"end\",\"status\":\"fail\",\"checks\":1,"
                     "\"failed\":1,\"ms\":");
    check_lacks(ptext, "after require");
    free(ptext);
    ptext = check_slurp("c_r1.txt");
    check_lacks(ptext, "require failed");
    free(ptext);

    remove("c_ev2.jsonl");
    check_setenv("HXCI_EVENTS", "c_ev2.jsonl");
    check_exit(check_run(CHECK_EXE("fixture") " --hxci-run writes_output",
                         "c_r2.txt"),
               0, "--hxci-run writes_output");
    ptext = check_slurp("c_ev2.jsonl");
    check_has(ptext, "{\"ev\":\"end\",\"status\":\"pass\"");
    free(ptext);
    ptext = check_slurp("c_out/payload.txt");
    check_has(ptext, "hello from writes_output");
    free(ptext);

    check_setenv("HXCI_TEST_DIR", NULL);
    check_setenv("HXCI_DEP_DIR_fixture__writes_output", "c_out");
    remove("c_ev3.jsonl");
    check_setenv("HXCI_EVENTS", "c_ev3.jsonl");
    check_exit(check_run(CHECK_EXE("fixture") " --hxci-run fixture/reads_output",
                         "c_r3.txt"),
               0, "--hxci-run reads_output with HXCI_DEP_DIR");
    check_setenv("HXCI_DEP_DIR_fixture__writes_output", NULL);

    remove("c_ev4.jsonl");
    check_setenv("HXCI_EVENTS", "c_ev4.jsonl");
    check_exit(check_run(CHECK_EXE("fixture") " --hxci-run fixture/notes",
                         "c_r4.txt"),
               0, "--hxci-run notes");
    ptext = check_slurp("c_ev4.jsonl");
    check_has(ptext, "{\"ev\":\"note\",\"msg\":\"hello 42\"}");
    free(ptext);

    remove("c_ev5.jsonl");
    check_setenv("HXCI_EVENTS", "c_ev5.jsonl");
    check_exit(check_run(CHECK_EXE("fixture") " --hxci-run fixture/fails_typed",
                         "c_r5.txt"),
               1, "--hxci-run fails_typed");
    ptext = check_slurp("c_ev5.jsonl");
    check_has(ptext, "\"a\":\"\\\"abc\\\"\",\"b\":\"\\\"abd\\\"\"");
    check_has(ptext, "\"failed\":6");
    free(ptext);

    remove("c_ev6.jsonl");
    check_setenv("HXCI_EVENTS", "c_ev6.jsonl");
    check_exit(check_run(CHECK_EXE("fixture")
                         " --assert=print --hxci-run fixture/fails_check",
                         "c_r6.txt"),
               1, "--hxci-run with --assert=print");
    ptext = check_slurp("c_r6.txt");
    check_has(ptext, "check failed: 1 + 1 == 3 [2 vs 3]");
    free(ptext);
    ptext = check_slurp("c_ev6.jsonl");
    check_has(ptext, "{\"ev\":\"end\",\"status\":\"fail\"");
    free(ptext);

    check_exit(check_run(CHECK_EXE("fixture") " --hxci-run fixture/nope",
                         "c_r7.txt"),
               2, "--hxci-run unknown test");
    check_setenv("HXCI_EVENTS", NULL);
}

static void check_bad_binaries(void)
{
    char *ptext;
    int code;

    code = check_run(CHECK_EXE("fixture_crash"), "c_crash.txt");
    check_that(code != 0 && code != 1 && code != 2,
               "crashing run exits with neither 0, 1 nor 2", NULL);
    ptext = check_slurp("c_crash.txt");
    check_has(ptext, "PASS    crash/before_crash");
    check_has(ptext, "CRASH   crash/raises (signal");
    check_lacks(ptext, "after_crash");
    free(ptext);

    check_exit(check_run(CHECK_EXE("fixture_cycle"), "c_cycle.txt"), 2,
               "dependency cycle");
    ptext = check_slurp("c_cycle.txt");
    check_has(ptext, "dependency cycle");
    free(ptext);

    check_exit(check_run(CHECK_EXE("fixture_retries") " --hxci-list",
                         "c_retries.txt"),
               2, "too many retries");
    ptext = check_slurp("c_retries.txt");
    check_has(ptext, "retries/greedy: retries must be 0 to 3");
    free(ptext);

    check_exit(check_run(CHECK_EXE("fixture_unknown"), "c_unknown.txt"), 2,
               "unknown dependency");
    ptext = check_slurp("c_unknown.txt");
    check_has(ptext, "unknown dependency 'unknown/missing'");
    free(ptext);

    if (!check_exists(CHECK_EXE("fixture_dup")))
    {
        printf("skipped: fixture_dup (not built for this compiler)\n");
        return;
    }
    check_exit(check_run(CHECK_EXE("fixture_dup"), "c_dup.txt"), 2,
               "duplicate test");
    ptext = check_slurp("c_dup.txt");
    check_has(ptext, "duplicate test id 'dup/twin'");
    free(ptext);
}

int main(void)
{
    check_setenv("HXCI_EVENTS", NULL);
    check_setenv("HXCI_TEST_DIR", NULL);
    check_setenv("HXCI_ASSERT", NULL);
    check_list();
    check_standalone();
    check_hxci_run();
    check_bad_binaries();
    printf("check: %d of %d checks passed\n", check_count - check_failures,
           check_count);
    return check_failures ? 1 : 0;
}
