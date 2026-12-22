/* sched.c - see sched.h. */
#include "sched.h"

#include <stdlib.h>
#include <string.h>

#include "cache.h"
#include "json.h"
#include "plat.h"
#include "util.h"

#define HX_LOG_TAIL 20

#define HX_DEFAULT_EXPECTED 1000.0

typedef struct hx_sched
{
    hx_graph *graph;
    const hx_run *run;
    const hx_sched_opts *opts;
    plat_mutex *mutex;
    plat_cond *cond;
    int unresolved;
    int stopped;
    int counts[HX_STATUS_COUNT];

    /* Per-test lines go here: stdout, or stderr with --json. */
    FILE *pout;
    double started;

    /* Workers in all (-j) and free; locks of the running tests. */
    int budget;
    int free_slots;
    const char **held;
    int nheld;

    /* Ready tests by priority, highest first. */
    int *ready;
    int nready;

    /* Durations from durations.json by test index; -1 when unknown. */
    double *history;
} hx_sched;

typedef struct sched_end
{
    int seen;
    int passed;
    int skipped;
    char *reason;
    int checks;
    int failed;
} sched_end;

static char *sched_test_dir_(const hx_run *prun, const hx_test *ptest)
{
    return hx_printf("%s/%s/%s", prun->dir, ptest->suite, ptest->name);
}

/* -- reading what a test left behind ------------------------------------ */

static char *sched_assert_text_(const hx_json *pevent)
{
    hx_buf text = { NULL, 0, 0 };
    const char *file = hx_json_str(pevent, "file");
    const char *kind = hx_json_str(pevent, "kind");
    const char *expr = hx_json_str(pevent, "expr");
    const char *a = hx_json_str(pevent, "a");
    const char *b = hx_json_str(pevent, "b");

    /* A Rust panic's expr already says what happened. */
    if (kind && strcmp(kind, "panic") == 0)
        hx_buf_addf(&text, "%s:%d: %s", file ? file : "?",
                    (int)hx_json_num(pevent, "line", 0), expr ? expr : "?");
    else
        hx_buf_addf(&text, "%s:%d: %s failed: %s", file ? file : "?",
                    (int)hx_json_num(pevent, "line", 0),
                    kind ? kind : "check", expr ? expr : "?");
    if (a)
        hx_buf_addf(&text, " [%s vs %s]", a, b ? b : "?");
    return text.data;
}

static void sched_read_events_(hx_test *ptest, const char *path,
                               sched_end *pend)
{
    hx_vec lines = { NULL, 0, 0 };
    hx_json *pevent;
    const char *kind;
    const char *status;
    const char *note;
    char message[128];
    char *ptext;
    int i;

    memset(pend, 0, sizeof *pend);
    ptext = hx_read_file(path, NULL);
    if (!ptext)
        return;
    hx_split_lines(ptext, &lines);
    for (i = 0; i < lines.count; i++)
    {
        pevent = hx_json_parse((const char *)lines.items[i], message,
                               sizeof message);
        if (!pevent)
            continue;
        kind = hx_json_str(pevent, "ev");
        if (kind && strcmp(kind, "assert") == 0)
        {
            hx_vec_push(&ptest->report, sched_assert_text_(pevent));
        }
        else if (kind && strcmp(kind, "note") == 0)
        {
            note = hx_json_str(pevent, "msg");
            hx_vec_push(&ptest->report,
                        hx_printf("note: %s", note ? note : ""));
        }
        else if (kind && strcmp(kind, "end") == 0)
        {
            status = hx_json_str(pevent, "status");
            pend->seen = 1;
            pend->passed = status && strcmp(status, "pass") == 0;
            pend->skipped = status && strcmp(status, "skip") == 0;
            free(pend->reason);
            pend->reason = hx_strdup(hx_json_str(pevent, "reason")
                                         ? hx_json_str(pevent, "reason")
                                         : "skipped");
            pend->checks = (int)hx_json_num(pevent, "checks", 0);
            pend->failed = (int)hx_json_num(pevent, "failed", 0);
        }
        hx_json_free(pevent);
    }
    hx_vec_free(&lines);
    free(ptext);
}

static void sched_log_tail_(hx_test *ptest, const char *path)
{
    hx_vec lines = { NULL, 0, 0 };
    char *ptext = hx_read_file(path, NULL);
    int start;
    int i;

    if (!ptext)
        return;
    hx_split_lines(ptext, &lines);
    free(ptext);
    if (lines.count == 0)
        return;
    start = lines.count > HX_LOG_TAIL ? lines.count - HX_LOG_TAIL : 0;
    if (start > 0)
        hx_vec_push(&ptest->report,
                    hx_printf("output (last %d lines):", HX_LOG_TAIL));
    else
        hx_vec_push(&ptest->report, hx_strdup("output:"));
    for (i = start; i < lines.count; i++)
        hx_vec_push(&ptest->report,
                    hx_printf("| %s", (const char *)lines.items[i]));
    hx_vec_free(&lines);
}

static void sched_classify_(hx_test *ptest, const plat_exit *presult,
                            const sched_end *pend)
{
    char text[64];

    plat_exit_text(presult, text, sizeof text);
    if (!presult->signaled && presult->code == 0 && pend->seen &&
        pend->passed)
    {
        ptest->status = HX_PASS;
    }
    else if (!presult->signaled && presult->code == 0 && pend->seen &&
             pend->skipped)
    {
        ptest->status = HX_SKIPPED;
        ptest->detail = hx_strdup(pend->reason);
    }
    else if (!presult->signaled && presult->code == 1 && pend->seen &&
             !pend->passed)
    {
        ptest->status = HX_FAIL;
        ptest->detail = hx_printf("%d of %d checks failed", pend->failed,
                                  pend->checks);
    }
    else if (!presult->signaled && presult->code == 2)
    {
        ptest->status = HX_ERROR;
        ptest->detail = hx_strdup("harness error, exit 2");
    }
    else if (!presult->signaled && presult->code <= 1)
    {
        ptest->status = HX_ERROR;
        ptest->detail = hx_printf("%s without an end event: does the binary "
                                  "use hxtests?",
                                  text);
    }
    else
    {
        ptest->status = HX_CRASH;
        ptest->detail = hx_strdup(text);
    }
}

/*
 * A cargo test binary exits 0 when its tests passed and 101 when one
 * failed. Exit 0 also covers "no test matched", so the log must say that
 * one test passed.
 */
static void sched_classify_libtest_(hx_test *ptest, const plat_exit *presult,
                                    const char *log_path)
{
    char text[64];
    char *plog;

    plat_exit_text(presult, text, sizeof text);
    if (!presult->signaled && presult->code == 0)
    {
        plog = hx_read_file(log_path, NULL);
        if (plog && strstr(plog, "test result: ok. 1 passed"))
        {
            ptest->status = HX_PASS;
        }
        else
        {
            ptest->status = HX_ERROR;
            ptest->detail = hx_strdup("no test ran: renamed, or ignored?");
        }
        free(plog);
    }
    else if (!presult->signaled && presult->code == 101)
    {
        ptest->status = HX_FAIL;
        ptest->detail = hx_strdup("test failed");
    }
    else
    {
        ptest->status = HX_CRASH;
        ptest->detail = hx_strdup(text);
    }
}

/* -- running one test ---------------------------------------------------- */

/* A stored pass for the test's key: take it instead of running. */
static int sched_from_cache_(hx_sched *psched, hx_test *ptest,
                             const char *out_dir)
{
    const hx_sched_opts *popts = psched->opts;
    char *prun = NULL;
    long ms = 0;
    double now;

    if (!popts->cache_dir || !popts->cache_read || !ptest->key ||
        !hx_cache_lookup(popts->cache_dir, ptest, out_dir, &prun, &ms))
        return 0;
    now = plat_now_ms();
    ptest->status = HX_CACHED;
    ptest->detail = hx_printf("passed in run %s, %ld ms", prun, ms);
    ptest->ms = 0;
    ptest->start_ms = (long)(now - psched->started + 0.5);
    ptest->end_ms = ptest->start_ms;
    free(prun);
    return 1;
}

static const char *sched_verb_(hx_status status);
static void sched_event_retry_(const hx_sched *psched, const hx_test *ptest);

/* Retries are for failures of the test itself, not of hxci or the user. */
static int sched_retryable_(hx_status status)
{
    return status == HX_FAIL || status == HX_CRASH || status == HX_TIMEOUT;
}

/*
 * One attempt: runs the test binary with log_path and events_path and
 * sets the test's status, detail, report and attempt time.
 */
static void sched_attempt_(hx_sched *psched, hx_test *ptest,
                           const char *const *argv, hx_vec *penv,
                           const char *log_path, const char *events_path)
{
    hx_graph *pgraph = psched->graph;
    plat_spawn_opts opts;
    plat_exit result;
    plat_proc *pproc;
    sched_end end;
    char message[256];
    double start;
    double stop;
    int finished = 0;

    hx_vec_push(penv, hx_printf("HXCI_EVENTS=%s", events_path));
    hx_vec_push(penv, NULL);
    memset(&opts, 0, sizeof opts);
    opts.argv = argv;
    opts.env = (const char *const *)penv->items;
    opts.env_strip = "HXCI_";
    opts.out_path = log_path;
    opts.err_path = log_path;
    memset(&result, 0, sizeof result);
    start = plat_now_ms();
    if (ptest->attempts == 1)
        ptest->start_ms = (long)(start - psched->started + 0.5);
    pproc = plat_spawn(&opts, message, sizeof message);
    if (pproc)
    {
        finished = plat_wait(pproc, ptest->timeout_ms, &result);
        if (!finished)
        {
            plat_kill(pproc);
            plat_wait(pproc, -1, &result);
        }
        plat_proc_free(pproc);
    }
    stop = plat_now_ms();
    ptest->attempt_ms = (long)(stop - start + 0.5);
    ptest->end_ms = (long)(stop - psched->started + 0.5);
    sched_read_events_(ptest, events_path, &end);
    if (!pproc)
    {
        ptest->status = HX_ERROR;
        ptest->detail = hx_strdup(message);
    }
    else if (plat_interrupted())
    {
        ptest->status = HX_INTERRUPTED;
        ptest->detail = hx_strdup("interrupted");
    }
    else if (!finished)
    {
        ptest->status = HX_TIMEOUT;
        ptest->detail = hx_printf("killed after %ld ms", ptest->timeout_ms);
    }
    else if (pgraph->bins[ptest->binary].kind == HX_KIND_LIBTEST)
    {
        sched_classify_libtest_(ptest, &result, log_path);
    }
    else
    {
        sched_classify_(ptest, &result, &end);
    }
    free(end.reason);
    if (ptest->status != HX_PASS && ptest->status != HX_SKIPPED)
        sched_log_tail_(ptest, log_path);

    /* Drop the NULL and this attempt's HXCI_EVENTS. */
    penv->count--;
    free(penv->items[--penv->count]);
}

/*
 * Runs a test: from the cache if it can, else up to 1 + retries attempts,
 * each with a fresh out/ and its own log.N.txt and events.N.jsonl. A pass
 * after a failure is FLAKY and carries the first failure's report.
 */
static void sched_execute_(hx_sched *psched, hx_test *ptest)
{
    const hx_run *prun = psched->run;
    hx_graph *pgraph = psched->graph;
    const hx_test *pdep;
    const char *argv[8];
    hx_vec env = { NULL, 0, 0 };
    hx_vec first_report = { NULL, 0, 0 };
    char *test_dir = sched_test_dir_(prun, ptest);
    char *out_dir = hx_path_join(test_dir, "out");
    char *log_path;
    char *events_path;
    long total_ms = 0;
    int k;

    plat_mkdirs(out_dir);
    if (sched_from_cache_(psched, ptest, out_dir))
    {
        free(test_dir);
        free(out_dir);
        return;
    }
    hx_vec_push(&env, hx_printf("HXCI_TEST_DIR=%s", out_dir));
    if (psched->opts->assert_mode)
        hx_vec_push(&env,
                    hx_printf("HXCI_ASSERT=%s", psched->opts->assert_mode));
    for (k = 0; k < ptest->ndeps; k++)
    {
        pdep = &pgraph->tests[ptest->deps[k]];
        hx_vec_push(&env, hx_printf("HXCI_DEP_DIR_%s__%s=%s/%s/%s/out",
                                    pdep->suite, pdep->name, prun->dir,
                                    pdep->suite, pdep->name));
    }
    argv[0] = pgraph->bins[ptest->binary].path;
    if (pgraph->bins[ptest->binary].kind == HX_KIND_LIBTEST)
    {
        /* One test, exactly; its output straight into the log. */
        argv[1] = ptest->run_name ? ptest->run_name : ptest->name;
        argv[2] = "--exact";
        argv[3] = "--test-threads=1";
        argv[4] = "--nocapture";
        argv[5] = NULL;
    }
    else
    {
        argv[1] = "--hxci-run";
        argv[2] = ptest->id;
        argv[3] = NULL;
    }
    for (ptest->attempts = 1;; ptest->attempts++)
    {
        if (ptest->attempts == 1)
        {
            log_path = hx_path_join(test_dir, "log.txt");
            events_path = hx_path_join(test_dir, "events.jsonl");
        }
        else
        {
            log_path = hx_printf("%s/log.%d.txt", test_dir, ptest->attempts);
            events_path =
                hx_printf("%s/events.%d.jsonl", test_dir, ptest->attempts);
            plat_rmtree(out_dir);
            plat_mkdirs(out_dir);
        }
        sched_attempt_(psched, ptest, argv, &env, log_path, events_path);
        total_ms += ptest->attempt_ms;
        free(log_path);
        free(events_path);
        if (!sched_retryable_(ptest->status) ||
            ptest->attempts > ptest->retries)
            break;

        plat_mutex_lock(psched->mutex);
        sched_event_retry_(psched, ptest);
        plat_mutex_unlock(psched->mutex);

        /* Keep how the first attempt failed; try again. */
        if (ptest->attempts == 1)
        {
            ptest->first_status = ptest->status;
            ptest->first_detail = ptest->detail;
            ptest->detail = NULL;
            first_report = ptest->report;
        }
        else
        {
            free(ptest->detail);
            ptest->detail = NULL;
            hx_vec_free(&ptest->report);
        }
        memset(&ptest->report, 0, sizeof ptest->report);
    }
    ptest->ms = total_ms;
    if (ptest->status == HX_PASS && ptest->attempts > 1)
    {
        ptest->status = HX_FLAKY;
        ptest->detail = hx_printf("passed on attempt %d of %d",
                                  ptest->attempts, ptest->retries + 1);
        hx_vec_push(&ptest->report,
                    hx_printf("attempt 1 %s: %s",
                              sched_verb_(ptest->first_status),
                              ptest->first_detail ? ptest->first_detail : ""));
        for (k = 0; k < first_report.count; k++)
            hx_vec_push(&ptest->report, first_report.items[k]);
        free(first_report.items);
    }
    else
    {
        if (ptest->attempts > 1 && sched_retryable_(ptest->status))
        {
            log_path = ptest->detail;
            ptest->detail = hx_printf("%s; failed all %d attempts",
                                      log_path ? log_path : "",
                                      ptest->attempts);
            free(log_path);
        }
        hx_vec_free(&first_report);
    }

    /* A flaky pass is never stored: the next run tries again. */
    if (ptest->status == HX_PASS && psched->opts->cache_dir && ptest->key)
        hx_cache_store(psched->opts->cache_dir, ptest, out_dir, prun->name);
    hx_vec_free(&env);
    free(test_dir);
    free(out_dir);
}

/* -- bookkeeping, always under the mutex --------------------------------- */

static const char *sched_label_(hx_status status)
{
    switch (status)
    {
    case HX_PASS:
        return "PASS   ";
    case HX_CACHED:
        return "CACHED ";
    case HX_FLAKY:
        return "FLAKY  ";
    case HX_FAIL:
        return "FAIL   ";
    case HX_CRASH:
        return "CRASH  ";
    case HX_TIMEOUT:
        return "TIMEOUT";
    case HX_ERROR:
        return "ERROR  ";
    case HX_BLOCKED:
        return "BLOCKED";
    case HX_SKIPPED:
        return "SKIP   ";
    case HX_INTERRUPTED:
        return "STOPPED";
    default:
        return "?      ";
    }
}

static const char *sched_verb_(hx_status status)
{
    switch (status)
    {
    case HX_FAIL:
        return "failed";
    case HX_CRASH:
        return "crashed";
    case HX_TIMEOUT:
        return "timed out";
    case HX_ERROR:
        return "could not run";
    case HX_BLOCKED:
        return "blocked";
    case HX_SKIPPED:
        return "skipped";
    case HX_INTERRUPTED:
        return "was interrupted";
    default:
        return "did not pass";
    }
}

static int sched_ran_(hx_status status)
{
    return status == HX_PASS || status == HX_FLAKY || status == HX_FAIL ||
           status == HX_CRASH || status == HX_TIMEOUT || status == HX_ERROR ||
           status == HX_INTERRUPTED;
}

/* {"pass":N,...,"interrupted":N}; all zero when counts is NULL. */
static void sched_write_counts_(FILE *pfile, const int *counts)
{
    int i;

    fputc('{', pfile);
    for (i = HX_PASS; i <= HX_INTERRUPTED; i++)
        fprintf(pfile, "%s\"%s\":%d", i == HX_PASS ? "" : ",",
                hx_status_name((hx_status)i), counts ? counts[i] : 0);
    fputc('}', pfile);
}

/* A test's fields as summary.json has them, without the braces. */
static void sched_write_test_(const hx_sched *psched, FILE *pfile,
                              const hx_test *ptest)
{
    int k;

    fputs("\"id\":", pfile);
    hx_json_write_str(pfile, ptest->id);
    fprintf(pfile, ",\"status\":\"%s\",\"ms\":%ld",
            hx_status_name(ptest->status), ptest->ms);
    if (sched_ran_(ptest->status))
        fprintf(pfile, ",\"start_ms\":%ld,\"end_ms\":%ld", ptest->start_ms,
                ptest->end_ms);
    else
        fputs(",\"start_ms\":null,\"end_ms\":null", pfile);
    fputs(",\"detail\":", pfile);
    hx_json_write_str(pfile, ptest->detail);
    fputs(",\"suite\":", pfile);
    hx_json_write_str(pfile, ptest->suite);
    fputs(",\"name\":", pfile);
    hx_json_write_str(pfile, ptest->name);
    fputs(",\"file\":", pfile);
    hx_json_write_str(pfile, ptest->file);
    fprintf(pfile, ",\"line\":%d,\"binary\":", ptest->line);
    hx_json_write_str(pfile, psched->graph->bins[ptest->binary].path);
    fprintf(pfile, ",\"attempts\":%d,\"slots\":%d,\"lock\":",
            ptest->attempts, ptest->taken);
    hx_json_write_str(pfile, ptest->lock);
    fputs(",\"key\":", pfile);
    hx_json_write_str(pfile, ptest->key);
    fputs(",\"report\":[", pfile);
    for (k = 0; k < ptest->report.count; k++)
    {
        if (k)
            fputc(',', pfile);
        hx_json_write_str(pfile, (const char *)ptest->report.items[k]);
    }
    fputc(']', pfile);
}

/* -- --events, always under the mutex ------------------------------------ */

/* Milliseconds since the run started. */
static long sched_event_t_(const hx_sched *psched)
{
    return (long)(plat_now_ms() - psched->started + 0.5);
}

static void sched_event_start_(const hx_sched *psched, const hx_test *ptest)
{
    FILE *pfile = psched->opts->events;

    if (!pfile)
        return;
    fprintf(pfile, "{\"ev\":\"start\",\"t\":%ld,\"id\":",
            sched_event_t_(psched));
    hx_json_write_str(pfile, ptest->id);
    fprintf(pfile, ",\"slots\":%d}\n", ptest->taken);
    fflush(pfile);
}

/* An attempt that failed and is tried again; attempt is the next one. */
static void sched_event_retry_(const hx_sched *psched, const hx_test *ptest)
{
    FILE *pfile = psched->opts->events;

    if (!pfile)
        return;
    fprintf(pfile, "{\"ev\":\"retry\",\"t\":%ld,\"id\":",
            sched_event_t_(psched));
    hx_json_write_str(pfile, ptest->id);
    fprintf(pfile, ",\"attempt\":%d,\"of\":%d,\"status\":\"%s\",\"detail\":",
            ptest->attempts + 1, ptest->retries + 1,
            hx_status_name(ptest->status));
    hx_json_write_str(pfile, ptest->detail);
    fputs("}\n", pfile);
    fflush(pfile);
}

/* A test's result: the same fields as in summary.json. */
static void sched_event_end_(const hx_sched *psched, const hx_test *ptest)
{
    FILE *pfile = psched->opts->events;

    if (!pfile)
        return;
    fprintf(pfile, "{\"ev\":\"end\",\"t\":%ld,", sched_event_t_(psched));
    sched_write_test_(psched, pfile, ptest);
    fputs("}\n", pfile);
    fflush(pfile);
}

void hx_sched_event_done(FILE *pfile, long ms, int code, const int *counts)
{
    fprintf(pfile, "{\"ev\":\"done\",\"t\":%ld,\"ms\":%ld,\"exit\":%d,"
                   "\"counts\":",
            ms, ms, code);
    sched_write_counts_(pfile, counts);
    fputs("}\n", pfile);
    fflush(pfile);
}

static void sched_print_(const hx_sched *psched, const hx_test *ptest)
{
    FILE *pout = psched->pout;
    int i;

    if (ptest->status == HX_PASS)
        fprintf(pout, "%s %s (%ld ms)\n", sched_label_(ptest->status),
                ptest->id, ptest->ms);
    else if (ptest->status == HX_BLOCKED || ptest->status == HX_TIMEOUT ||
             ptest->status == HX_INTERRUPTED || ptest->status == HX_CACHED ||
             ptest->status == HX_SKIPPED)
        fprintf(pout, "%s %s (%s)\n", sched_label_(ptest->status), ptest->id,
                ptest->detail ? ptest->detail : "");
    else
        fprintf(pout, "%s %s (%s, %ld ms)\n", sched_label_(ptest->status),
                ptest->id, ptest->detail ? ptest->detail : "", ptest->ms);
    for (i = 0; i < ptest->report.count; i++)
        fprintf(pout, "        %s\n", (const char *)ptest->report.items[i]);
    fflush(pout);
}

/* Highest priority first; then more selected dependents; then by id. */
static int sched_before_(const hx_test *pa, const hx_test *pb)
{
    if (pa->priority != pb->priority)
        return pa->priority > pb->priority;
    if (pa->fanout != pb->fanout)
        return pa->fanout > pb->fanout;
    return strcmp(pa->id, pb->id) < 0;
}

static void sched_make_ready_(hx_sched *psched, int index)
{
    hx_test *ptests = psched->graph->tests;
    int i = psched->nready;

    ptests[index].status = HX_READY;
    while (i > 0 && sched_before_(&ptests[index], &ptests[psched->ready[i - 1]]))
    {
        psched->ready[i] = psched->ready[i - 1];
        i--;
    }
    psched->ready[i] = index;
    psched->nready++;
}

static void sched_resolve_(hx_sched *psched, hx_test *ptest)
{
    psched->unresolved--;
    psched->counts[ptest->status]++;
}

/* The dependents of a test that did not pass: blocked, or skipped after a
 * skip. */
static void sched_block_(hx_sched *psched, const hx_test *pcause)
{
    hx_test *pdependent;
    int i;

    for (i = 0; i < pcause->ndependents; i++)
    {
        pdependent = &psched->graph->tests[pcause->dependents[i]];
        if (!pdependent->selected || pdependent->status != HX_PENDING)
            continue;
        pdependent->status =
            pcause->status == HX_SKIPPED ? HX_SKIPPED : HX_BLOCKED;
        pdependent->detail =
            hx_printf("%s %s", pcause->id, sched_verb_(pcause->status));
        sched_resolve_(psched, pdependent);
        sched_print_(psched, pdependent);
        sched_event_end_(psched, pdependent);
        sched_block_(psched, pdependent);
    }
}

/* --fail-fast or Ctrl+C: nothing new starts. */
static void sched_stop_(hx_sched *psched)
{
    hx_test *ptest;
    int i;

    psched->stopped = 1;
    psched->nready = 0;
    for (i = 0; i < psched->graph->ntests; i++)
    {
        ptest = &psched->graph->tests[i];
        if (ptest->selected &&
            (ptest->status == HX_PENDING || ptest->status == HX_READY))
        {
            ptest->status = HX_NOT_RUN;
            sched_resolve_(psched, ptest);
            sched_event_end_(psched, ptest);
        }
    }
}

static int sched_lock_held_(const hx_sched *psched, const char *lock)
{
    int i;

    for (i = 0; i < psched->nheld; i++)
    {
        if (strcmp(psched->held[i], lock) == 0)
            return 1;
    }
    return 0;
}

static void sched_finish_(hx_sched *psched, hx_test *ptest)
{
    hx_test *pdependent;
    int i;

    psched->free_slots += ptest->taken;
    for (i = 0; i < psched->nheld; i++)
    {
        if (psched->held[i] == ptest->lock)
        {
            psched->held[i] = psched->held[--psched->nheld];
            break;
        }
    }
    sched_resolve_(psched, ptest);
    sched_print_(psched, ptest);
    sched_event_end_(psched, ptest);
    if (ptest->status == HX_PASS || ptest->status == HX_CACHED ||
        ptest->status == HX_FLAKY)
    {
        for (i = 0; i < ptest->ndependents; i++)
        {
            pdependent = &psched->graph->tests[ptest->dependents[i]];
            if (pdependent->selected && pdependent->status == HX_PENDING &&
                --pdependent->waiting == 0)
                sched_make_ready_(psched, ptest->dependents[i]);
        }
    }
    else
    {
        sched_block_(psched, ptest);
        if ((psched->opts->fail_fast && ptest->status != HX_SKIPPED) ||
            ptest->status == HX_INTERRUPTED)
            sched_stop_(psched);
    }
    plat_cond_broadcast(psched->cond);
}

/*
 * The highest-priority ready test whose lock is free. If it needs more
 * workers than are free, nothing starts: the workers it waits for are
 * kept for it, so a test with many slots cannot starve.
 */
static hx_test *sched_pick_(hx_sched *psched)
{
    hx_test *ptest;
    int i;

    if (!psched->stopped && plat_interrupted())
        sched_stop_(psched);
    if (psched->stopped)
        return NULL;
    for (i = 0; i < psched->nready; i++)
    {
        ptest = &psched->graph->tests[psched->ready[i]];
        if (ptest->lock && sched_lock_held_(psched, ptest->lock))
            continue;
        if (ptest->taken > psched->free_slots)
            return NULL;
        memmove(&psched->ready[i], &psched->ready[i + 1],
                (size_t)(psched->nready - i - 1) * sizeof(int));
        psched->nready--;
        psched->free_slots -= ptest->taken;
        if (ptest->lock)
            psched->held[psched->nheld++] = ptest->lock;
        return ptest;
    }
    return NULL;
}

static void sched_worker_(void *parg)
{
    hx_sched *psched = (hx_sched *)parg;
    hx_test *ptest;

    plat_mutex_lock(psched->mutex);
    for (;;)
    {
        ptest = sched_pick_(psched);
        if (!ptest)
        {
            if (psched->unresolved == 0)
                break;
            plat_cond_wait(psched->cond, psched->mutex);
            continue;
        }
        ptest->status = HX_RUNNING;
        sched_event_start_(psched, ptest);
        plat_mutex_unlock(psched->mutex);
        sched_execute_(psched, ptest);
        plat_mutex_lock(psched->mutex);
        sched_finish_(psched, ptest);
    }
    plat_mutex_unlock(psched->mutex);
}

/* -- durations and priority ---------------------------------------------- */

static char *sched_durations_path_(const hx_sched *psched)
{
    return hx_path_join(psched->run->root, "durations.json");
}

/* Fills psched->history from durations.json, if there is one. */
static void sched_load_durations_(hx_sched *psched)
{
    const hx_json *ptests;
    const hx_json *pvalue;
    hx_json *pdoc = NULL;
    char message[128];
    char *ppath = sched_durations_path_(psched);
    char *ptext = hx_read_file(ppath, NULL);
    int index;
    int i;

    for (i = 0; i < psched->graph->ntests; i++)
        psched->history[i] = -1.0;
    if (ptext)
        pdoc = hx_json_parse(ptext, message, sizeof message);
    ptests = pdoc ? hx_json_get(pdoc, "tests") : NULL;
    if (ptests && ptests->kind == HX_JSON_OBJECT)
    {
        for (i = 0; i < ptests->count; i++)
        {
            pvalue = ptests->items[i];
            index = hx_graph_find(psched->graph, ptests->keys[i]);
            if (index >= 0 && pvalue->kind == HX_JSON_NUMBER &&
                pvalue->number >= 0.0)
                psched->history[index] = pvalue->number;
        }
    }
    hx_json_free(pdoc);
    free(ptext);
    free(ppath);
}

/*
 * Priority is the critical path: the test's expected duration plus the
 * longest such path among the selected tests that depend on it. Computed
 * in reverse topological order.
 */
static void sched_plan_(hx_sched *psched)
{
    hx_graph *pgraph = psched->graph;
    hx_test *ptest;
    hx_test *pdependent;
    int *porder = (int *)hx_calloc((size_t)pgraph->ntests + 1, sizeof(int));
    int *pwaiting = (int *)hx_calloc((size_t)pgraph->ntests + 1, sizeof(int));
    double longest;
    int count = 0;
    int i;
    int k;

    for (i = 0; i < pgraph->ntests; i++)
    {
        ptest = &pgraph->tests[i];
        if (!ptest->selected)
            continue;
        ptest->expected = psched->history[i] >= 0.0 ? psched->history[i]
                                                    : HX_DEFAULT_EXPECTED;
        pwaiting[i] = ptest->ndeps;
        if (ptest->ndeps == 0)
            porder[count++] = i;
    }
    for (k = 0; k < count; k++)
    {
        ptest = &pgraph->tests[porder[k]];
        for (i = 0; i < ptest->ndependents; i++)
        {
            if (pgraph->tests[ptest->dependents[i]].selected &&
                --pwaiting[ptest->dependents[i]] == 0)
                porder[count++] = ptest->dependents[i];
        }
    }
    if (psched->opts->cache_dir)
    {
        for (k = 0; k < count; k++)
        {
            ptest = &pgraph->tests[porder[k]];
            ptest->key = hx_cache_key(pgraph, ptest, psched->opts->root_dir,
                                      psched->opts->assert_mode);
        }
    }
    for (k = count - 1; k >= 0; k--)
    {
        ptest = &pgraph->tests[porder[k]];
        longest = 0.0;
        ptest->fanout = 0;
        for (i = 0; i < ptest->ndependents; i++)
        {
            pdependent = &pgraph->tests[ptest->dependents[i]];
            if (!pdependent->selected)
                continue;
            ptest->fanout++;
            if (pdependent->priority > longest)
                longest = pdependent->priority;
        }
        ptest->priority = ptest->expected + longest;
    }
    free(porder);
    free(pwaiting);
}

/* Tests that ran to an end and whose duration is worth keeping. */
static int sched_recorded_(const hx_test *ptest)
{
    return ptest->selected &&
           (ptest->status == HX_PASS || ptest->status == HX_FLAKY ||
            ptest->status == HX_FAIL || ptest->status == HX_TIMEOUT);
}

static void sched_write_durations_(const hx_sched *psched, FILE *pfile,
                                   const hx_json *ptests)
{
    const hx_graph *pgraph = psched->graph;
    const hx_test *ptest;
    double value;
    int first = 1;
    int index;
    int i;

    fprintf(pfile, "{\"hxci\":\"%s\",\"tests\":{", HXCI_VERSION);
    if (ptests && ptests->kind == HX_JSON_OBJECT)
    {
        for (i = 0; i < ptests->count; i++)
        {
            index = hx_graph_find(pgraph, ptests->keys[i]);
            if (ptests->items[i]->kind != HX_JSON_NUMBER ||
                (index >= 0 && sched_recorded_(&pgraph->tests[index])))
                continue;
            fputs(first ? "\n" : ",\n", pfile);
            first = 0;
            hx_json_write_str(pfile, ptests->keys[i]);
            fprintf(pfile, ":%.0f", ptests->items[i]->number);
        }
    }
    for (i = 0; i < pgraph->ntests; i++)
    {
        ptest = &pgraph->tests[i];
        if (!sched_recorded_(ptest))
            continue;
        /* The last attempt: what one more run is likely to take. */
        value = (double)ptest->attempt_ms;
        if (psched->history[i] >= 0.0)
            value = (value + psched->history[i]) / 2.0;
        fputs(first ? "\n" : ",\n", pfile);
        first = 0;
        hx_json_write_str(pfile, ptest->id);
        fprintf(pfile, ":%.0f", value);
    }
    fputs("}}\n", pfile);
}

/*
 * Rewrites durations.json: tests that ran to an end this time get the mean
 * of their old and new durations, the rest keep what they had. Written to
 * a temporary file first so a concurrent run never reads half a file.
 */
static void sched_save_durations_(const hx_sched *psched)
{
    const hx_json *ptests = NULL;
    hx_json *pdoc = NULL;
    FILE *pfile;
    char message[128];
    char *ppath = sched_durations_path_(psched);
    char *ptmp = hx_printf("%s.%ld.tmp", ppath, plat_pid());
    char *ptext = hx_read_file(ppath, NULL);

    if (ptext)
        pdoc = hx_json_parse(ptext, message, sizeof message);
    if (pdoc)
        ptests = hx_json_get(pdoc, "tests");
    pfile = plat_fopen(ptmp, "wb");
    if (pfile)
        sched_write_durations_(psched, pfile, ptests);
    if (!pfile || fclose(pfile) != 0 || plat_replace(ptmp, ppath) != 0)
        plat_remove(ptmp);
    hx_json_free(pdoc);
    free(ptext);
    free(ptmp);
    free(ppath);
}

/* -- reports ------------------------------------------------------------- */

static void sched_write_summary_(const hx_sched *psched, FILE *pfile, long ms,
                                 int jobs, int code)
{
    const hx_graph *pgraph = psched->graph;
    const hx_test *ptest;
    int first = 1;
    int i;

    fprintf(pfile, "{\"hxci\":\"%s\",\"run\":", HXCI_VERSION);
    hx_json_write_str(pfile, psched->run->name);
    fputs(",\"dir\":", pfile);
    hx_json_write_str(pfile, psched->run->dir);
    fprintf(pfile, ",\"jobs\":%d,\"ms\":%ld,\"exit\":%d,\"counts\":", jobs,
            ms, code);
    sched_write_counts_(pfile, psched->counts);
    fputs(",\"tests\":[", pfile);
    for (i = 0; i < pgraph->ntests; i++)
    {
        ptest = &pgraph->tests[i];
        if (!ptest->selected)
            continue;
        fputs(first ? "\n{" : ",\n{", pfile);
        first = 0;
        sched_write_test_(psched, pfile, ptest);
        fputc('}', pfile);
    }
    fputs("]}\n", pfile);
}

/* XML text or attribute value; drops characters XML 1.0 cannot hold. */
static void sched_xml_(FILE *pfile, const char *text)
{
    const unsigned char *p = (const unsigned char *)(text ? text : "");

    for (; *p; p++)
    {
        switch (*p)
        {
        case '&':
            fputs("&amp;", pfile);
            break;
        case '<':
            fputs("&lt;", pfile);
            break;
        case '>':
            fputs("&gt;", pfile);
            break;
        case '"':
            fputs("&quot;", pfile);
            break;
        case '\'':
            fputs("&apos;", pfile);
            break;
        default:
            if (*p >= 0x20 || *p == '\t' || *p == '\n' || *p == '\r')
                fputc(*p, pfile);
            break;
        }
    }
}

typedef struct sched_tally
{
    int tests;
    int failures;
    int errors;
    int skipped;
    long ms;
} sched_tally;

static void sched_tally_add_(sched_tally *ptally, const hx_test *ptest)
{
    ptally->tests++;
    ptally->ms += ptest->ms;
    if (ptest->status == HX_FAIL)
        ptally->failures++;
    else if (ptest->status == HX_BLOCKED || ptest->status == HX_SKIPPED ||
             ptest->status == HX_NOT_RUN)
        ptally->skipped++;
    else if (ptest->status != HX_PASS && ptest->status != HX_CACHED &&
             ptest->status != HX_FLAKY)
        ptally->errors++;
}

static void sched_tally_attrs_(FILE *pfile, const sched_tally *ptally)
{
    fprintf(pfile,
            " tests=\"%d\" failures=\"%d\" errors=\"%d\" skipped=\"%d\" "
            "time=\"%.3f\"",
            ptally->tests, ptally->failures, ptally->errors, ptally->skipped,
            (double)ptally->ms / 1000.0);
}

static void sched_junit_case_(FILE *pfile, const hx_test *ptest)
{
    const char *element;
    int i;

    fputs("    <testcase name=\"", pfile);
    sched_xml_(pfile, ptest->name);
    fputs("\" classname=\"", pfile);
    sched_xml_(pfile, ptest->suite);
    fprintf(pfile, "\" time=\"%.3f\"", (double)ptest->ms / 1000.0);
    if (ptest->file)
    {
        fputs(" file=\"", pfile);
        sched_xml_(pfile, ptest->file);
        fprintf(pfile, "\" line=\"%d\"", ptest->line);
    }
    if (ptest->status == HX_PASS || ptest->status == HX_CACHED)
    {
        fputs("/>\n", pfile);
        return;
    }
    if (ptest->status == HX_FLAKY)
    {
        /* Passed; the failure it got past, as Surefire-style tools read
         * it. */
        fprintf(pfile, ">\n      <flakyFailure type=\"%s\" message=\"",
                hx_status_name(ptest->first_status));
        sched_xml_(pfile, ptest->first_detail);
        fputs("\">", pfile);
        for (i = 0; i < ptest->report.count; i++)
        {
            fputc('\n', pfile);
            sched_xml_(pfile, (const char *)ptest->report.items[i]);
        }
        fprintf(pfile, "%s</flakyFailure>\n    </testcase>\n",
                ptest->report.count ? "\n" : "");
        return;
    }
    fputs(">\n", pfile);
    if (ptest->status == HX_BLOCKED || ptest->status == HX_SKIPPED ||
        ptest->status == HX_NOT_RUN)
    {
        fputs("      <skipped message=\"", pfile);
        sched_xml_(pfile, ptest->detail ? ptest->detail : "skipped");
        fputs("\"/>\n", pfile);
        fputs("    </testcase>\n", pfile);
        return;
    }
    element = ptest->status == HX_FAIL ? "failure" : "error";
    fprintf(pfile, "      <%s type=\"%s\" message=\"", element,
            hx_status_name(ptest->status));
    sched_xml_(pfile, ptest->detail);
    fputs("\">", pfile);
    for (i = 0; i < ptest->report.count; i++)
    {
        fputc('\n', pfile);
        sched_xml_(pfile, (const char *)ptest->report.items[i]);
    }
    fprintf(pfile, "%s</%s>\n    </testcase>\n",
            ptest->report.count ? "\n" : "", element);
}

/* JUnit XML, one <testsuite> per suite in order of first appearance. */
static int sched_write_junit_(const hx_sched *psched, const char *path,
                              long ms)
{
    const hx_graph *pgraph = psched->graph;
    const hx_test *ptest;
    const char **psuites;
    sched_tally all;
    sched_tally one;
    FILE *pfile = plat_fopen(path, "wb");
    int nsuites = 0;
    int i;
    int s;

    if (!pfile)
        return -1;
    psuites = (const char **)hx_calloc((size_t)pgraph->ntests + 1,
                                       sizeof(char *));
    memset(&all, 0, sizeof all);
    for (i = 0; i < pgraph->ntests; i++)
    {
        ptest = &pgraph->tests[i];
        if (!ptest->selected)
            continue;
        sched_tally_add_(&all, ptest);
        for (s = 0; s < nsuites; s++)
        {
            if (strcmp(psuites[s], ptest->suite) == 0)
                break;
        }
        if (s == nsuites)
            psuites[nsuites++] = ptest->suite;
    }
    all.ms = ms;
    fputs("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n", pfile);
    fputs("<testsuites name=\"hxci\"", pfile);
    sched_tally_attrs_(pfile, &all);
    fputs(">\n", pfile);
    for (s = 0; s < nsuites; s++)
    {
        memset(&one, 0, sizeof one);
        for (i = 0; i < pgraph->ntests; i++)
        {
            ptest = &pgraph->tests[i];
            if (ptest->selected && strcmp(ptest->suite, psuites[s]) == 0)
                sched_tally_add_(&one, ptest);
        }
        fputs("  <testsuite name=\"", pfile);
        sched_xml_(pfile, psuites[s]);
        fputc('"', pfile);
        sched_tally_attrs_(pfile, &one);
        fputs(">\n", pfile);
        for (i = 0; i < pgraph->ntests; i++)
        {
            ptest = &pgraph->tests[i];
            if (ptest->selected && strcmp(ptest->suite, psuites[s]) == 0)
                sched_junit_case_(pfile, ptest);
        }
        fputs("  </testsuite>\n", pfile);
    }
    fputs("</testsuites>\n", pfile);
    free((void *)psuites);
    return fclose(pfile) == 0 ? 0 : -1;
}

static void sched_print_summary_(const hx_sched *psched, long ms, int jobs)
{
    static const struct
    {
        hx_status status;
        const char *word;
    } parts[] = {
        { HX_CACHED, "cached" },    { HX_FLAKY, "flaky" },
        { HX_FAIL, "failed" },
        { HX_CRASH, "crashed" },
        { HX_TIMEOUT, "timed out" }, { HX_ERROR, "could not run" },
        { HX_BLOCKED, "blocked" },  { HX_SKIPPED, "skipped" },
        { HX_NOT_RUN, "not run" },  { HX_INTERRUPTED, "interrupted" }
    };
    FILE *pout = psched->pout;
    size_t i;

    fprintf(pout, "hxci: %d passed", psched->counts[HX_PASS]);
    for (i = 0; i < sizeof parts / sizeof parts[0]; i++)
    {
        if (psched->counts[parts[i].status])
            fprintf(pout, ", %d %s", psched->counts[parts[i].status],
                    parts[i].word);
    }
    fprintf(pout, " (%.1f s, %d job%s)\n", (double)ms / 1000.0, jobs,
            jobs == 1 ? "" : "s");
    fprintf(pout, "run: %s\n", psched->run->dir);
    fflush(pout);
}

/* Output directories of passed tests are only kept on request. */
static void sched_clean_outputs_(const hx_sched *psched)
{
    const hx_test *ptest;
    char *test_dir;
    char *out_dir;
    int i;

    for (i = 0; i < psched->graph->ntests; i++)
    {
        ptest = &psched->graph->tests[i];
        if (!ptest->selected ||
            (ptest->status != HX_PASS && ptest->status != HX_CACHED &&
             ptest->status != HX_FLAKY))
            continue;
        test_dir = sched_test_dir_(psched->run, ptest);
        out_dir = hx_path_join(test_dir, "out");
        plat_rmtree(out_dir);
        free(out_dir);
        free(test_dir);
    }
}

/* summary.json and junit.xml in the run directory, and --junit / --json. */
static int sched_report_(hx_sched *psched, long ms, int jobs, int code)
{
    const hx_sched_opts *popts = psched->opts;
    char *ppath = hx_path_join(psched->run->dir, "junit.xml");
    FILE *pfile;

    sched_write_junit_(psched, ppath, ms);
    free(ppath);
    if (popts->junit && sched_write_junit_(psched, popts->junit, ms) != 0)
    {
        fprintf(stderr, "hxci: error: cannot write %s\n", popts->junit);
        if (code != 130)
            code = 2;
    }
    ppath = hx_path_join(psched->run->dir, "summary.json");
    pfile = plat_fopen(ppath, "wb");
    if (pfile)
    {
        sched_write_summary_(psched, pfile, ms, jobs, code);
        fclose(pfile);
    }
    free(ppath);
    if (popts->json)
    {
        sched_write_summary_(psched, stdout, ms, jobs, code);
        fflush(stdout);
    }
    if (popts->events)
        hx_sched_event_done(popts->events, ms, code, psched->counts);
    return code;
}

/* The first --events line: the run, and every selected test in order. */
static void sched_event_run_(const hx_sched *psched, int jobs)
{
    const hx_graph *pgraph = psched->graph;
    FILE *pfile = psched->opts->events;
    int first = 1;
    int i;

    fprintf(pfile, "{\"ev\":\"run\",\"t\":0,\"hxci\":\"%s\",\"run\":",
            HXCI_VERSION);
    hx_json_write_str(pfile, psched->run->name);
    fputs(",\"dir\":", pfile);
    hx_json_write_str(pfile, psched->run->dir);
    fprintf(pfile, ",\"jobs\":%d,\"tests\":[", jobs);
    for (i = 0; i < pgraph->ntests; i++)
    {
        if (!pgraph->tests[i].selected)
            continue;
        if (!first)
            fputc(',', pfile);
        first = 0;
        hx_json_write_str(pfile, pgraph->tests[i].id);
    }
    fputs("]}\n", pfile);
    fflush(pfile);
}

int hx_sched_run(hx_graph *pgraph, const hx_run *prun,
                 const hx_sched_opts *popts)
{
    plat_thread **pworkers;
    hx_test *ptest;
    hx_sched sched;
    long ms;
    int threads;
    int selected;
    int started = 0;
    int code;
    int i;

    memset(&sched, 0, sizeof sched);
    sched.graph = pgraph;
    sched.run = prun;
    sched.opts = popts;
    sched.pout = popts->json ? stderr : stdout;
    sched.mutex = plat_mutex_new();
    sched.cond = plat_cond_new();
    if (!sched.mutex || !sched.cond)
        hx_die("cannot create the scheduler's lock");
    sched.budget = popts->jobs < 1 ? 1 : popts->jobs;
    sched.free_slots = sched.budget;
    sched.held = (const char **)hx_calloc((size_t)sched.budget + 1,
                                          sizeof(char *));
    sched.ready = (int *)hx_calloc((size_t)pgraph->ntests + 1, sizeof(int));
    sched.history = (double *)hx_calloc((size_t)pgraph->ntests + 1,
                                        sizeof(double));
    sched_load_durations_(&sched);
    sched_plan_(&sched);
    for (i = 0; i < pgraph->ntests; i++)
    {
        ptest = &pgraph->tests[i];
        if (!ptest->selected)
            continue;
        ptest->taken = ptest->slots < 1             ? 1
                       : ptest->slots > sched.budget ? sched.budget
                                                     : ptest->slots;
        ptest->waiting = ptest->ndeps;
        ptest->status = HX_PENDING;
        if (ptest->ndeps == 0)
            sched_make_ready_(&sched, i);
        sched.unresolved++;
    }
    selected = sched.unresolved;
    threads = sched.budget < selected ? sched.budget : selected;
    if (threads < 1)
        threads = 1;
    pworkers =
        (plat_thread **)hx_calloc((size_t)threads, sizeof(plat_thread *));
    sched.started = plat_now_ms();
    if (popts->events)
        sched_event_run_(&sched, threads);
    for (i = 0; i < threads; i++)
    {
        pworkers[i] = plat_thread_start(sched_worker_, &sched);
        if (pworkers[i])
            started++;
    }
    if (started == 0)
        hx_die("cannot start worker threads");
    for (i = 0; i < threads; i++)
    {
        if (pworkers[i])
            plat_thread_join(pworkers[i]);
    }
    ms = (long)(plat_now_ms() - sched.started + 0.5);
    free(pworkers);
    sched_print_summary_(&sched, ms, started);
    if (sched.counts[HX_INTERRUPTED] || plat_interrupted())
        code = 130;
    else if (popts->strict && sched.counts[HX_FLAKY])
        code = 1;
    else if (sched.counts[HX_PASS] + sched.counts[HX_CACHED] +
                 sched.counts[HX_FLAKY] + sched.counts[HX_SKIPPED] ==
             selected)
        code = 0;
    else
        code = 1;
    code = sched_report_(&sched, ms, started, code);
    if (!popts->keep_outputs)
        sched_clean_outputs_(&sched);
    sched_save_durations_(&sched);
    free((void *)sched.held);
    free(sched.ready);
    free(sched.history);
    plat_cond_free(sched.cond);
    plat_mutex_free(sched.mutex);
    return code;
}
