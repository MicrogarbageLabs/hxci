/* main.c - the hxci command line. */
#include <stdlib.h>
#include <string.h>

#include "cache.h"
#include "config.h"
#include "graph.h"
#include "impact.h"
#include "json.h"
#include "manage.h"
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
    const char *events;
    const char *since;
    const char *changed;
    int json;
    int affected;
    int no_cache;
    int dot;
    int stale;
    int cache;
    int all;
    int jobs;
    int keep_runs;
    int keep_outputs;
    int fail_fast;
    int strict;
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
        "  graph     the selected tests and what they depend on, in run\n"
        "            order (--dot: Graphviz, coloured by the last run)\n"
        "  runs      list the kept runs\n"
        "  pin RUN   keep a run for good (default: the last one)\n"
        "  unpin RUN let a pinned run be deleted again\n"
        "  clean     remove runs whose process is gone (--stale, the\n"
        "            default), the result cache (--cache), or all but\n"
        "            pinned and running runs (--all)\n"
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
        "  --strict            a FLAKY test (passed on a retry) fails the run\n"
        "  --assert MODE       break, print, log or count\n"
        "  --inproc            run the selection in one process, no "
        "isolation,\n"
        "                      with the console attached (for debugging)\n"
        "  --junit FILE        also write the results as JUnit XML\n"
        "  --json              results as JSON on stdout; the per-test\n"
        "                      lines go to stderr\n"
        "  --events FILE       progress as JSON lines while the run goes:\n"
        "                      run, start, retry, end per test, done\n"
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
        else if ((pvalue = main_value_(argc, argv, &i, "--events")) != NULL)
        {
            pargs->events = pvalue;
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
        else if (strcmp(parg, "--dot") == 0)
        {
            pargs->dot = 1;
        }
        else if (strcmp(parg, "--stale") == 0)
        {
            pargs->stale = 1;
        }
        else if (strcmp(parg, "--cache") == 0)
        {
            pargs->cache = 1;
        }
        else if (strcmp(parg, "--all") == 0)
        {
            pargs->all = 1;
        }
        else if (strcmp(parg, "--keep-outputs") == 0)
        {
            pargs->keep_outputs = 1;
        }
        else if (strcmp(parg, "--fail-fast") == 0)
        {
            pargs->fail_fast = 1;
        }
        else if (strcmp(parg, "--strict") == 0)
        {
            pargs->strict = 1;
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
        if (ptest->file)
            printf("%-40s %s:%d", ptest->id, ptest->file, ptest->line);
        else
            printf("%-40s %s", ptest->id, hx_path_name(pgraph->bins[ptest->binary].path));
        for (k = 0; k < ptest->ndeps; k++)
            printf("%s%s", k == 0 ? "  needs " : ", ",
                   pgraph->tests[ptest->deps[k]].id);
        putchar('\n');
    }
    printf("hxci: %d of %d tests, %d binar%s\n", shown, pgraph->ntests,
           pgraph->nbins, pgraph->nbins == 1 ? "y" : "ies");
}

/* Statuses from the last run's summary.json, by test id; NULL if none. */
static hx_json *main_last_results_(const char *root)
{
    char *plast = hx_manage_last_run(root);
    char *ppath;
    char *ptext;
    char message[128];
    hx_json *pdoc;

    if (!plast)
        return NULL;
    ppath = hx_printf("%s/runs/%s/summary.json", root, plast);
    ptext = hx_read_file(ppath, NULL);
    pdoc = ptext ? hx_json_parse(ptext, message, sizeof message) : NULL;
    free(ptext);
    free(ppath);
    free(plast);
    return pdoc;
}

static const char *main_last_status_(const hx_json *pdoc, const char *id)
{
    const hx_json *ptests = pdoc ? hx_json_get(pdoc, "tests") : NULL;
    const char *other;
    int i;

    for (i = 0; ptests && ptests->kind == HX_JSON_ARRAY && i < ptests->count;
         i++)
    {
        other = hx_json_str(ptests->items[i], "id");
        if (other && strcmp(other, id) == 0)
            return hx_json_str(ptests->items[i], "status");
    }
    return NULL;
}

static const char *main_dot_colour_(const char *status)
{
    if (!status)
        return NULL;
    if (strcmp(status, "pass") == 0)
        return "#b7e4b0";
    if (strcmp(status, "cached") == 0)
        return "#dcefd8";
    if (strcmp(status, "flaky") == 0)
        return "#f6d58e";
    if (strcmp(status, "blocked") == 0 || strcmp(status, "skipped") == 0 ||
        strcmp(status, "notrun") == 0)
        return "#dddddd";
    return "#f4a6a0";
}

/*
 * graph: the selection with its dependencies, in the order a single worker
 * could run it. Depth is the longest chain of dependencies below a test.
 */
static void main_graph_(const hx_graph *pgraph, const char *root, int dot)
{
    const hx_test *ptest;
    hx_json *plast = dot ? main_last_results_(root) : NULL;
    const char *colour;
    int *pdepth = (int *)hx_calloc((size_t)pgraph->ntests + 1, sizeof(int));
    int *porder = (int *)hx_calloc((size_t)pgraph->ntests + 1, sizeof(int));
    int count = 0;
    int deepest = 0;
    int changed = 1;
    int depth;
    int i;
    int k;
    int s;

    /* Depths by relaxation: the graph is acyclic and small. */
    while (changed)
    {
        changed = 0;
        for (i = 0; i < pgraph->ntests; i++)
        {
            ptest = &pgraph->tests[i];
            if (!ptest->selected)
                continue;
            for (k = 0; k < ptest->ndeps; k++)
            {
                depth = pdepth[ptest->deps[k]] + 1;
                if (depth > pdepth[i])
                {
                    pdepth[i] = depth;
                    changed = 1;
                }
            }
        }
    }
    for (i = 0; i < pgraph->ntests; i++)
    {
        if (pgraph->tests[i].selected && pdepth[i] > deepest)
            deepest = pdepth[i];
    }
    for (depth = 0; depth <= deepest; depth++)
    {
        for (i = 0; i < pgraph->ntests; i++)
        {
            if (pgraph->tests[i].selected && pdepth[i] == depth)
                porder[count++] = i;
        }
    }
    if (!dot)
    {
        printf("%-5s %-40s %s\n", "depth", "test", "needs");
        for (k = 0; k < count; k++)
        {
            ptest = &pgraph->tests[porder[k]];
            if (ptest->ndeps == 0)
                printf("%-5d %s", pdepth[porder[k]], ptest->id);
            else
                printf("%-5d %-40s", pdepth[porder[k]], ptest->id);
            for (i = 0; i < ptest->ndeps; i++)
                printf("%s%s", i ? ", " : " ", pgraph->tests[ptest->deps[i]].id);
            putchar('\n');
        }
        printf("hxci: %d test%s, longest chain %d\n", count,
               count == 1 ? "" : "s", count ? deepest + 1 : 0);
    }
    else
    {
        printf("digraph hxci {\n"
               "    rankdir=LR;\n"
               "    node [shape=box, style=\"rounded,filled\", "
               "fillcolor=\"#ffffff\", fontname=\"sans-serif\"];\n");

        /* One cluster per suite, in order of first appearance. */
        for (s = 0; s < count; s++)
        {
            ptest = &pgraph->tests[porder[s]];
            for (k = 0; k < s; k++)
            {
                if (strcmp(pgraph->tests[porder[k]].suite, ptest->suite) == 0)
                    break;
            }
            if (k < s)
                continue;
            printf("    subgraph \"cluster_%s\" {\n        label=\"%s\";\n",
                   ptest->suite, ptest->suite);
            for (k = s; k < count; k++)
            {
                if (strcmp(pgraph->tests[porder[k]].suite, ptest->suite) != 0)
                    continue;
                colour = main_dot_colour_(
                    main_last_status_(plast, pgraph->tests[porder[k]].id));
                printf("        \"%s\" [label=\"%s\"", pgraph->tests[porder[k]].id,
                       pgraph->tests[porder[k]].name);
                if (colour)
                    printf(", fillcolor=\"%s\"", colour);
                printf("];\n");
            }
            printf("    }\n");
        }
        for (k = 0; k < count; k++)
        {
            ptest = &pgraph->tests[porder[k]];
            for (i = 0; i < ptest->ndeps; i++)
                printf("    \"%s\" -> \"%s\";\n",
                       pgraph->tests[ptest->deps[i]].id, ptest->id);
        }
        printf("}\n");
    }
    hx_json_free(plast);
    free(pdepth);
    free(porder);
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

    pargv = (const char **)hx_calloc((size_t)pgraph->ntests + 4,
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
        pargv[count++] = ptest->run_name ? ptest->run_name : ptest->id;
    }
    if (pgraph->bins[binary].kind == HX_KIND_LIBTEST)
    {
        if (passert)
            hx_die("--assert does not apply to cargo test binaries");
        pargv[count++] = "--exact";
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
    char *pevents = NULL;
    char *pchanged = NULL;
    char *pcache;
    int keep_runs;
    int nfiles = 0;
    int shown;
    int i;
    int code;

    plat_utf8_args(&argc, &argv);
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
        strcmp(args.command, "affected") != 0 &&
        strcmp(args.command, "graph") != 0 &&
        strcmp(args.command, "runs") != 0 && strcmp(args.command, "pin") != 0 &&
        strcmp(args.command, "unpin") != 0 &&
        strcmp(args.command, "clean") != 0)
        hx_die("unknown command '%s' (see hxci help)", args.command);
    if ((strcmp(args.command, "pin") == 0 && args.nselectors > 1) ||
        (strcmp(args.command, "unpin") == 0 && args.nselectors != 1))
        hx_die("%s takes one run name", args.command);
    if ((args.stale || args.cache || args.all) &&
        strcmp(args.command, "clean") != 0)
        hx_die("--stale, --cache and --all go with clean");
    if (args.dot && strcmp(args.command, "graph") != 0)
        hx_die("--dot goes with graph");
    if ((args.since || args.changed) && !args.affected &&
        strcmp(args.command, "affected") != 0)
        hx_die("--since and --changed go with affected or run --affected");
    if (args.since && args.changed)
        hx_die("give --since or --changed, not both");
    if (args.events && (strcmp(args.command, "run") != 0 || args.inproc))
        hx_die("--events goes with run (not --inproc)");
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
    opts.strict = args.strict;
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
    if (args.events)
    {
        /* Opened now, before any run starts, so a bad path fails at once. */
        pevents = hx_path_abs(cwd, args.events);
        opts.events = plat_fopen(pevents, "wb");
        if (!opts.events)
            hx_die("cannot write %s", pevents);
    }

    proot = hx_path_join(ptemp_parent, "hxci_temp");
    ptmp = hx_path_join(proot, "tmp");
    pcache = hx_path_join(proot, "cache");

    /* Commands about hxci_temp itself need no test binaries. */
    if (strcmp(args.command, "runs") == 0)
        return hx_manage_runs(proot);
    if (strcmp(args.command, "pin") == 0 || strcmp(args.command, "unpin") == 0)
        return hx_manage_pin(proot,
                             args.nselectors ? args.selectors[0] : NULL,
                             strcmp(args.command, "pin") == 0);
    if (strcmp(args.command, "clean") == 0)
    {
        if (args.nselectors)
            hx_die("clean takes no selectors");
        return hx_manage_clean(proot, args.stale || (!args.cache && !args.all),
                               args.cache, args.all);
    }

    /* Tests run from the directory that holds hxci.toml. */
    if (plat_chdir(config.dir) != 0)
        hx_die("cannot change to %s", config.dir);
    if (!plat_is_dir(proot))
    {
        if (plat_mkdirs(proot) != 0)
            hx_die("cannot create %s", proot);
        hx_manage_git_check(proot, ptmp);
    }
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
    if (strcmp(args.command, "graph") == 0)
    {
        hx_graph_select(&graph, args.selectors, args.nselectors, 1);
        main_graph_(&graph, proot, args.dot);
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
            if (opts.events)
            {
                hx_sched_event_done(opts.events, 0, 0, NULL);
                fclose(opts.events);
            }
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
    if (opts.events)
        fclose(opts.events);
    hx_run_finish(&run);
    if (opts.cache_dir)
        hx_cache_trim(pcache, (long long)config.cache_max_mb * 1024 * 1024,
                      config.cache_days);
    free(pconfig_path);
    free(ptemp_parent);
    free(proot);
    free(ptmp);
    free(pjunit);
    free(pevents);
    free(pchanged);
    free(pcache);
    return code;
}
