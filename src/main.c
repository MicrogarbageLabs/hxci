/* main.c - the hxci command line. */
#include <stdlib.h>
#include <string.h>

#include "cache.h"
#include "config.h"
#include "graph.h"
#include "impact.h"
#include "plat.h"
#include "runs.h"
#include "sched.h"
#include "util.h"

typedef struct hx_args
{
    const char *command;
    const char *config;
    const char *temp;
    const char *assert_mode;
    const char *junit;
    const char *since;
    const char *changed;
    int json;
    int affected;
    int no_cache;
    int jobs;
    int keep_runs;
    int keep_outputs;
    int fail_fast;
    int inproc;
    char **selectors;
    int nselectors;
} hx_args;

static void main_usage_(void)
{
    printf(
        "usage: hxci [options] <command> [selector...]\n"
        "\n"
        "commands:\n"
        "  run       run the selected tests and what they depend on\n"
        "  list      list the selected tests (all when none are named)\n"
        "  affected  list the selected tests that changed files affect\n"
        "  help      show this text\n"
        "  version   show the version\n"
        "\n"
        "selectors: suite/name, name, suite/, or a pattern with * and ?\n"
        "\n"
        "options:\n"
        "  -j N, --jobs N      tests run at once (default: CPU count)\n"
        "  --config FILE       hxci.toml to use (default: search upward)\n"
        "  --temp DIR          where hxci_temp goes (default: cwd)\n"
        "  --keep-runs N       run directories to keep, 0 = all (default 5)\n"
        "  --keep-outputs      keep out/ of tests that passed\n"
        "  --fail-fast         start nothing new after the first failure\n"
        "  --assert MODE       break, print, log or count\n"
        "  --inproc            run the selection in one process, no "
        "isolation,\n"
        "                      with the console attached (for debugging)\n"
        "  --junit FILE        also write the results as JUnit XML\n"
        "  --json              results as JSON on stdout; the per-test\n"
        "                      lines go to stderr\n"
        "  --no-cache          run every test, even those with a stored pass\n"
        "  --affected          run only tests that changed files affect\n"
        "  --since REV         changed files: git diff REV plus untracked\n"
        "                      files (default HEAD)\n"
        "  --changed FILE      changed files listed in FILE, one a line,\n"
        "                      relative to the hxci.toml directory\n"
        "\n"
        "exit codes: 0 all passed, 1 some did not, 2 usage or setup error,\n"
        "            130 interrupted\n");
}

static int main_int_(const char *text, const char *option, int minimum)
{
    char *pend;
    long value = strtol(text, &pend, 10);

    if (pend == text || *pend || value < minimum || value > 100000)
        hx_die("%s needs a whole number of at least %d, not '%s'", option,
               minimum, text);
    return (int)value;
}

/* "--name value" or "--name=value"; NULL if argv[*pindex] is not --name. */
static const char *main_value_(int argc, char **argv, int *pindex,
                               const char *name)
{
    const char *parg = argv[*pindex];
    size_t len = strlen(name);

    if (strncmp(parg, name, len) != 0)
        return NULL;
    if (parg[len] == '=')
        return parg + len + 1;
    if (parg[len] != '\0')
        return NULL;
    if (*pindex + 1 >= argc)
        hx_die("%s needs a value", name);
    return argv[++*pindex];
}

static void main_parse_(hx_args *pargs, int argc, char **argv)
{
    const char *parg;
    const char *pvalue;
    int i;

    memset(pargs, 0, sizeof *pargs);
    pargs->keep_runs = -1;
    pargs->selectors = (char **)hx_calloc((size_t)argc + 1, sizeof(char *));
    for (i = 1; i < argc; i++)
    {
        parg = argv[i];
        if (strcmp(parg, "-j") == 0 || strcmp(parg, "--jobs") == 0)
        {
            if (i + 1 >= argc)
                hx_die("%s needs a value", parg);
            pargs->jobs = main_int_(argv[++i], "-j", 1);
        }
        else if (strncmp(parg, "-j", 2) == 0 && parg[2] != '\0')
        {
            pargs->jobs = main_int_(parg + 2, "-j", 1);
        }
        else if ((pvalue = main_value_(argc, argv, &i, "--jobs")) != NULL)
        {
            pargs->jobs = main_int_(pvalue, "--jobs", 1);
        }
        else if ((pvalue = main_value_(argc, argv, &i, "--config")) != NULL)
        {
            pargs->config = pvalue;
        }
        else if ((pvalue = main_value_(argc, argv, &i, "--temp")) != NULL)
        {
            pargs->temp = pvalue;
        }
        else if ((pvalue = main_value_(argc, argv, &i, "--keep-runs")) !=
                 NULL)
        {
            pargs->keep_runs = main_int_(pvalue, "--keep-runs", 0);
        }
        else if ((pvalue = main_value_(argc, argv, &i, "--assert")) != NULL)
        {
            if (strcmp(pvalue, "break") != 0 && strcmp(pvalue, "print") != 0 &&
                strcmp(pvalue, "log") != 0 && strcmp(pvalue, "count") != 0)
                hx_die("--assert takes break, print, log or count, not '%s'",
                       pvalue);
            pargs->assert_mode = pvalue;
        }
        else if ((pvalue = main_value_(argc, argv, &i, "--junit")) != NULL)
        {
            pargs->junit = pvalue;
        }
        else if (strcmp(parg, "--json") == 0)
        {
            pargs->json = 1;
        }
        else if ((pvalue = main_value_(argc, argv, &i, "--since")) != NULL)
        {
            pargs->since = pvalue;
        }
        else if ((pvalue = main_value_(argc, argv, &i, "--changed")) != NULL)
        {
            pargs->changed = pvalue;
        }
        else if (strcmp(parg, "--affected") == 0)
        {
            pargs->affected = 1;
        }
        else if (strcmp(parg, "--no-cache") == 0)
        {
            pargs->no_cache = 1;
        }
        else if (strcmp(parg, "--keep-outputs") == 0)
        {
            pargs->keep_outputs = 1;
        }
        else if (strcmp(parg, "--fail-fast") == 0)
        {
            pargs->fail_fast = 1;
        }
        else if (strcmp(parg, "--inproc") == 0)
        {
            pargs->inproc = 1;
        }
        else if (strcmp(parg, "--help") == 0 || strcmp(parg, "-h") == 0)
        {
            pargs->command = "help";
        }
        else if (strcmp(parg, "--version") == 0)
        {
            pargs->command = "version";
        }
        else if (parg[0] == '-')
        {
            hx_die("unknown option '%s' (see hxci help)", parg);
        }
        else if (!pargs->command)
        {
            pargs->command = parg;
        }
        else
        {
            pargs->selectors[pargs->nselectors++] = argv[i];
        }
    }
}

static void main_list_(const hx_graph *pgraph)
{
    const hx_test *ptest;
    int shown = 0;
    int i;
    int k;

    for (i = 0; i < pgraph->ntests; i++)
    {
        ptest = &pgraph->tests[i];
        if (!ptest->selected)
            continue;
        shown++;
        printf("%-40s %s:%d", ptest->id, ptest->file ? ptest->file : "?",
               ptest->line);
        for (k = 0; k < ptest->ndeps; k++)
            printf("%s%s", k == 0 ? "  needs " : ", ",
                   pgraph->tests[ptest->deps[k]].id);
        putchar('\n');
    }
    printf("hxci: %d of %d tests, %d binar%s\n", shown, pgraph->ntests,
           pgraph->nbins, pgraph->nbins == 1 ? "y" : "ies");
}

/* Marks affected tests from git or --changed; prints the notes. */
static int main_mark_affected_(hx_graph *pgraph, const hx_config *pconfig,
                               const hx_args *pargs, const char *pchanged,
                               const char *tmp_dir, const char *cache_dir,
                               int *pnfiles)
{
    hx_vec files = { NULL, 0, 0 };
    hx_vec notes = { NULL, 0, 0 };
    int count;
    int i;

    if (pchanged)
        hx_changes_file(pchanged, pconfig->dir, &files);
    else
        hx_changes_git(pargs->since ? pargs->since : "HEAD", tmp_dir, &files);
    count = hx_impact_mark(pgraph, pconfig, &files, cache_dir, &notes);
    for (i = 0; i < notes.count; i++)
        fprintf(stderr, "hxci: note: %s\n", (const char *)notes.items[i]);
    *pnfiles = files.count;
    hx_vec_free(&files);
    hx_vec_free(&notes);
    return count;
}

/* Keeps the selected tests that are also affected; returns how many. */
static int main_keep_affected_(hx_graph *pgraph)
{
    int count = 0;
    int i;

    for (i = 0; i < pgraph->ntests; i++)
    {
        if (!pgraph->tests[i].affected)
            pgraph->tests[i].selected = 0;
        count += pgraph->tests[i].selected;
    }
    return count;
}

/* --inproc: hand the selection to its binary's own standalone runner. */
static int main_inproc_(const hx_graph *pgraph, const char *assert_mode)
{
    const char **pargv;
    const hx_test *ptest;
    plat_spawn_opts opts;
    plat_exit result;
    plat_proc *pproc;
    char *passert = NULL;
    char message[256];
    int binary = -1;
    int count = 1;
    int i;

    pargv = (const char **)hx_calloc((size_t)pgraph->ntests + 3,
                                     sizeof(char *));
    if (assert_mode)
    {
        passert = hx_printf("--assert=%s", assert_mode);
        pargv[count++] = passert;
    }
    for (i = 0; i < pgraph->ntests; i++)
    {
        ptest = &pgraph->tests[i];
        if (!ptest->selected)
            continue;
        if (binary >= 0 && binary != ptest->binary)
            hx_die("--inproc runs one binary; the selection spans %s and %s",
                   pgraph->bins[binary].path,
                   pgraph->bins[ptest->binary].path);
        binary = ptest->binary;
        pargv[count++] = ptest->id;
    }
    pargv[0] = pgraph->bins[binary].path;
    memset(&opts, 0, sizeof opts);
    opts.argv = pargv;
    opts.env_strip = "HXCI_";
    fflush(stdout);
    pproc = plat_spawn(&opts, message, sizeof message);
    if (!pproc)
        hx_die("%s", message);
    plat_wait(pproc, -1, &result);
    plat_proc_free(pproc);
    free(passert);
    free((void *)pargv);
    if (result.signaled)
        return 128 + result.signal;
    return result.code <= 255 ? (int)result.code : 1;
}

int main(int argc, char **argv)
{
    hx_args args;
    hx_config config;
    hx_graph graph;
    hx_run run;
    hx_sched_opts opts;
    char cwd[4096];
    char *pconfig_path;
    char *ptemp_parent;
    char *proot;
    char *ptmp;
    char *pjunit = NULL;
    char *pchanged = NULL;
    char *pcache;
    int keep_runs;
    int nfiles = 0;
    int shown;
    int i;
    int code;

    main_parse_(&args, argc, argv);
    if (!args.command || strcmp(args.command, "help") == 0)
    {
        main_usage_();
        return args.command ? 0 : 2;
    }
    if (strcmp(args.command, "version") == 0)
    {
        printf("hxci %s (hxtests protocol %d)\n", HXCI_VERSION,
               HXCI_PROTOCOL);
        return 0;
    }
    if (strcmp(args.command, "run") != 0 && strcmp(args.command, "list") != 0 &&
        strcmp(args.command, "affected") != 0)
        hx_die("unknown command '%s' (see hxci help)", args.command);
    if ((args.since || args.changed) && !args.affected &&
        strcmp(args.command, "affected") != 0)
        hx_die("--since and --changed go with affected or run --affected");
    if (args.since && args.changed)
        hx_die("give --since or --changed, not both");
    srand((unsigned)plat_wall_ms() ^ (unsigned)plat_pid());
    if (plat_getcwd(cwd, sizeof cwd) != 0)
        hx_die("cannot read the current directory");

    /* Paths on the command line are relative to where hxci was started. */
    if (args.config)
        pconfig_path = hx_path_abs(cwd, args.config);
    else
        pconfig_path = hx_config_find(cwd);
    if (!pconfig_path)
        hx_die("no hxci.toml in %s or above it (or pass --config)", cwd);
    hx_config_load(&config, pconfig_path);
    if (args.temp)
        ptemp_parent = hx_path_abs(cwd, args.temp);
    else if (config.temp)
        ptemp_parent = hx_path_abs(config.dir, config.temp);
    else
        ptemp_parent = hx_strdup(cwd);
    keep_runs = args.keep_runs >= 0   ? args.keep_runs
                : config.keep_runs >= 0 ? config.keep_runs
                                        : 5;
    memset(&opts, 0, sizeof opts);
    opts.jobs = args.jobs  ? args.jobs
                : config.jobs ? config.jobs
                              : plat_cpu_count();
    opts.fail_fast = args.fail_fast;
    opts.keep_outputs = args.keep_outputs;
    opts.assert_mode = args.assert_mode;
    opts.json = args.json;
    if (args.junit)
    {
        pjunit = hx_path_abs(cwd, args.junit);
        opts.junit = pjunit;
    }
    if (args.changed)
        pchanged = hx_path_abs(cwd, args.changed);

    /* Tests run from the directory that holds hxci.toml. */
    if (plat_chdir(config.dir) != 0)
        hx_die("cannot change to %s", config.dir);
    proot = hx_path_join(ptemp_parent, "hxci_temp");
    ptmp = hx_path_join(proot, "tmp");
    pcache = hx_path_join(proot, "cache");
    opts.cache_dir = config.cache ? pcache : NULL;
    opts.cache_read = !args.no_cache;
    opts.root_dir = config.dir;
    hx_graph_discover(&graph, &config, ptmp, pcache);
    if (graph.ntests == 0)
        hx_die("the test binaries hold no tests");
    if (strcmp(args.command, "list") == 0)
    {
        hx_graph_select(&graph, args.selectors, args.nselectors, 0);
        main_list_(&graph);
        return 0;
    }
    if (strcmp(args.command, "affected") == 0)
    {
        main_mark_affected_(&graph, &config, &args, pchanged, ptmp, pcache,
                            &nfiles);
        hx_graph_select(&graph, args.selectors, args.nselectors, 0);
        shown = main_keep_affected_(&graph);
        for (i = 0; i < graph.ntests; i++)
        {
            if (graph.tests[i].selected)
                printf("%s\n", graph.tests[i].id);
        }
        fflush(stdout);
        fprintf(stderr, "hxci: %d test%s affected by %d changed file%s\n",
                shown, shown == 1 ? "" : "s", nfiles, nfiles == 1 ? "" : "s");
        return 0;
    }
    if (args.inproc)
    {
        hx_graph_select(&graph, args.selectors, args.nselectors, 0);
        return main_inproc_(&graph, args.assert_mode);
    }
    if (args.affected)
    {
        main_mark_affected_(&graph, &config, &args, pchanged, ptmp, pcache,
                            &nfiles);
        hx_graph_select(&graph, args.selectors, args.nselectors, 0);
        if (main_keep_affected_(&graph) == 0)
        {
            printf("hxci: no tests affected by %d changed file%s\n", nfiles,
                   nfiles == 1 ? "" : "s");
            return 0;
        }
        hx_graph_close(&graph);
    }
    else
    {
        hx_graph_select(&graph, args.selectors, args.nselectors, 1);
    }
    hx_run_start(&run, proot, keep_runs);
    plat_catch_interrupt();
    code = hx_sched_run(&graph, &run, &opts);
    hx_run_finish(&run);
    if (opts.cache_dir)
        hx_cache_trim(pcache, (long long)config.cache_max_mb * 1024 * 1024,
                      config.cache_days);
    free(pconfig_path);
    free(ptemp_parent);
    free(proot);
    free(ptmp);
    free(pjunit);
    free(pchanged);
    free(pcache);
    return code;
}
