/*
 * hxtests.h - C test harness for hxci.
 *
 * C99, header-only. In exactly one source file of each test binary:
 *
 *     #define HXTESTS_IMPLEMENTATION
 *     #include "hxtests.h"
 *     ...
 *     HXTESTS_MAIN()
 *
 * Other files of the same binary include hxtests.h without the define.
 *
 * Optional: #define HXTESTS_SUITE "name" before the include in the
 * implementation file sets the binary's suite. Without it the suite is the
 * executable's name, minus ".exe" and a leading "run_tests_".
 *
 * Declare tests anywhere:
 *
 *     HXTEST(net_init)
 *     {
 *         HXREQUIRE(net_open(hxtests_dir()) == 0);
 *     }
 *
 *     HXTEST(net_roundtrip, .deps = { "net_init" }, .timeout_ms = 5000,
 *            .retries = 1)
 *     {
 *         HXCHECK_EQ_INT(net_echo(hxtests_dep_dir("net_init"), 42), 42);
 *     }
 *
 * Compilers: GCC and Clang (any target) register tests with constructor
 * functions, MSVC and clang-cl with a .CRT$XCU pointer. Platform code is
 * limited to debugger detection, opening files, mkdir, reading the
 * environment (wide and UTF-8 on Windows) and a millisecond clock.
 */
#ifndef HXTESTS_H
#define HXTESTS_H

#include <stddef.h>
#include <stdio.h>

#define HXTESTS_PROTOCOL 1
#define HXTESTS_MAX_DEPS 16
#define HXTESTS_MAX_INPUTS 8
#define HXTESTS_NAME_MAX 64
#define HXTESTS_DEFAULT_TIMEOUT_MS 60000L
#define HXTESTS_MAX_RETRIES 3

/*
 * One registered test. HXTEST fills name, fn, file and line; the options
 * after the name set the rest by designated initializer. Zero means default.
 */
typedef struct hxtests_def
{
    const char *name;
    void (*fn)(void);
    const char *file;
    int line;
    const char *suite;
    const char *deps[HXTESTS_MAX_DEPS];
    long timeout_ms;
    int slots;
    const char *lock;
    int outputs;
    const char *inputs[HXTESTS_MAX_INPUTS];

    /*
     * Extra attempts hxci may make after a failure, 0 to 3. A test that
     * passes on a retry is reported FLAKY. Run on its own, a binary does
     * not retry: a second attempt in the same process would hide the
     * failure being debugged.
     */
    int retries;
    struct hxtests_def *next;
} hxtests_def;

/* Parse the command line and check the registry. Exits 2 on errors. */
void hxtests_init(int argc, char **argv);

/* Run what the command line asked for; returns the process exit code. */
int hxtests_run(void);

/* This test's output directory, created on first use. */
const char *hxtests_dir(void);

/*
 * The output directory of a declared dependency ("name" or "suite/name").
 * Asking for a test that is not a declared dependency fails the test.
 */
const char *hxtests_dep_dir(const char *dep);

/*
 * fopen and mkdir for paths under hxtests_dir() and hxtests_dep_dir().
 * On Windows those paths are UTF-8 and can pass 260 characters, which
 * plain fopen and mkdir cannot handle; these can. A path that is not valid
 * UTF-8 is read in the ANSI code page instead. Elsewhere they are plain
 * fopen and mkdir. hxtests_mkdir returns 0 when the folder was made.
 */
FILE *hxtests_fopen(const char *path, const char *mode);
int hxtests_mkdir(const char *path);

/* A free-form note: an event under hxci, a printed line otherwise. */
void hxtests_note(const char *fmt, ...);

/*
 * End this test as skipped, saying why: for a test that cannot run here
 * (no display, no device). A skip is not a failure; the tests that depend
 * on it are skipped too. A check that failed before it still fails the
 * test. Only valid inside a test.
 */
void hxtests_skip(const char *fmt, ...);

/* Internal; used by the macros below. */
void hxtests_register_(hxtests_def *pdef);
int hxtests_check_(int require, int ok, const char *expr, const char *file,
                   int line);
int hxtests_check_int_(int require, long long a, long long b, int equal,
                       const char *expr, const char *file, int line);
int hxtests_check_uint_(int require, unsigned long long a,
                        unsigned long long b, const char *expr,
                        const char *file, int line);
int hxtests_check_str_(int require, const char *a, const char *b,
                       const char *expr, const char *file, int line);
int hxtests_check_mem_(int require, const void *a, const void *b, size_t size,
                       const char *expr, const char *file, int line);
int hxtests_check_near_(int require, double a, double b, double eps,
                        const char *expr, const char *file, int line);
int hxtests_break_wanted_(void);
void hxtests_stop_(void);
void hxtests_debugbreak_(void);

/* Registration: run a function before main. */
#if defined(_MSC_VER)
#pragma section(".CRT$XCU", read)
#if defined(_WIN64)
#define HXTESTS_SYM_PREFIX_ ""
#else
#define HXTESTS_SYM_PREFIX_ "_"
#endif
#define HXTESTS_CTOR_(fn) \
    static void fn(void); \
    __declspec(allocate(".CRT$XCU")) void (*fn##_ptr_)(void) = fn; \
    __pragma(comment(linker, "/include:" HXTESTS_SYM_PREFIX_ #fn "_ptr_")) \
    static void fn(void)
#elif defined(__GNUC__) || defined(__clang__)
#define HXTESTS_CTOR_(fn) \
    static void fn(void) __attribute__((constructor)); \
    static void fn(void)
#else
#error "hxtests.h: no way to run constructors with this compiler"
#endif

/*
 * HXTEST(name, options...). The extra empty argument makes the option list
 * legal C99 when it is empty; HXTESTS_EXPAND_ makes the old MSVC
 * preprocessor split __VA_ARGS__ before the inner call.
 */
#define HXTESTS_EXPAND_(x) x
#define HXTEST(...) HXTESTS_EXPAND_(HXTESTS_DEFINE_(__VA_ARGS__, ))
#define HXTESTS_DEFINE_(tname, ...) \
    static void hxtests_fn_##tname(void); \
    static hxtests_def hxtests_def_##tname = \
    { \
        .name = #tname, \
        .fn = hxtests_fn_##tname, \
        .file = __FILE__, \
        .line = __LINE__, \
        __VA_ARGS__ \
    }; \
    HXTESTS_CTOR_(hxtests_reg_##tname) \
    { \
        hxtests_register_(&hxtests_def_##tname); \
    } \
    static void hxtests_fn_##tname(void)

#define HXTESTS_MAIN() \
    int main(int argc, char **argv) \
    { \
        hxtests_init(argc, argv); \
        return hxtests_run(); \
    }

/*
 * Break into the debugger at the failing assert's own line. On x86 the
 * trap leaves the program counter after int3; the nop keeps it inside the
 * assert's code, so gdb and lldb show the assert's line, not the next one.
 */
#if defined(_MSC_VER)
#define HXTESTS_DEBUGBREAK_() __debugbreak()
#elif (defined(__GNUC__) || defined(__clang__)) && \
    (defined(__i386__) || defined(__x86_64__))
#define HXTESTS_DEBUGBREAK_() __asm__ volatile("int3\n\tnop")
#elif defined(__clang__)
#define HXTESTS_DEBUGBREAK_() __builtin_debugtrap()
#else
#define HXTESTS_DEBUGBREAK_() hxtests_debugbreak_()
#endif

#define HXTESTS_CHECK_(call) \
    do \
    { \
        if (!(call) && hxtests_break_wanted_()) \
            HXTESTS_DEBUGBREAK_(); \
    } while (0)

#define HXTESTS_REQUIRE_(call) \
    do \
    { \
        if (!(call)) \
        { \
            if (hxtests_break_wanted_()) \
                HXTESTS_DEBUGBREAK_(); \
            hxtests_stop_(); \
        } \
    } while (0)

/* HXCHECK*: record a failure and continue. */
#define HXCHECK(e) \
    HXTESTS_CHECK_(hxtests_check_(0, (e) ? 1 : 0, #e, __FILE__, __LINE__))
#define HXCHECK_EQ_INT(a, b) \
    HXTESTS_CHECK_(hxtests_check_int_(0, (a), (b), 1, #a " == " #b, \
                                      __FILE__, __LINE__))
#define HXCHECK_NE_INT(a, b) \
    HXTESTS_CHECK_(hxtests_check_int_(0, (a), (b), 0, #a " != " #b, \
                                      __FILE__, __LINE__))
#define HXCHECK_EQ_UINT(a, b) \
    HXTESTS_CHECK_(hxtests_check_uint_(0, (a), (b), #a " == " #b, \
                                       __FILE__, __LINE__))
#define HXCHECK_EQ_STR(a, b) \
    HXTESTS_CHECK_(hxtests_check_str_(0, (a), (b), #a " == " #b, \
                                      __FILE__, __LINE__))
#define HXCHECK_EQ_MEM(a, b, size) \
    HXTESTS_CHECK_(hxtests_check_mem_(0, (a), (b), (size), \
                                      #a " == " #b, __FILE__, __LINE__))
#define HXCHECK_NEAR(a, b, eps) \
    HXTESTS_CHECK_(hxtests_check_near_(0, (a), (b), (eps), \
                                       #a " ~= " #b, __FILE__, __LINE__))

/* HXREQUIRE*: record a failure and end the test. */
#define HXREQUIRE(e) \
    HXTESTS_REQUIRE_(hxtests_check_(1, (e) ? 1 : 0, #e, __FILE__, __LINE__))
#define HXREQUIRE_EQ_INT(a, b) \
    HXTESTS_REQUIRE_(hxtests_check_int_(1, (a), (b), 1, #a " == " #b, \
                                        __FILE__, __LINE__))
#define HXREQUIRE_NE_INT(a, b) \
    HXTESTS_REQUIRE_(hxtests_check_int_(1, (a), (b), 0, #a " != " #b, \
                                        __FILE__, __LINE__))
#define HXREQUIRE_EQ_UINT(a, b) \
    HXTESTS_REQUIRE_(hxtests_check_uint_(1, (a), (b), #a " == " #b, \
                                         __FILE__, __LINE__))
#define HXREQUIRE_EQ_STR(a, b) \
    HXTESTS_REQUIRE_(hxtests_check_str_(1, (a), (b), #a " == " #b, \
                                        __FILE__, __LINE__))
#define HXREQUIRE_EQ_MEM(a, b, size) \
    HXTESTS_REQUIRE_(hxtests_check_mem_(1, (a), (b), (size), \
                                        #a " == " #b, __FILE__, __LINE__))
#define HXREQUIRE_NEAR(a, b, eps) \
    HXTESTS_REQUIRE_(hxtests_check_near_(1, (a), (b), (eps), \
                                         #a " ~= " #b, __FILE__, __LINE__))

#endif /* HXTESTS_H */

/* ------------------------------------------------------------------------ */

#if defined(HXTESTS_IMPLEMENTATION) && !defined(HXTESTS_IMPLEMENTATION_DONE_)
#define HXTESTS_IMPLEMENTATION_DONE_

#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4996)
#endif

#include <setjmp.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#if defined(_WIN32)
#include <direct.h>
#include <wchar.h>
__declspec(dllimport) int __stdcall IsDebuggerPresent(void);
__declspec(dllimport) unsigned long long __stdcall GetTickCount64(void);
__declspec(dllimport) int __stdcall MultiByteToWideChar(unsigned int,
                                                        unsigned long,
                                                        const char *, int,
                                                        wchar_t *, int);
__declspec(dllimport) int __stdcall WideCharToMultiByte(unsigned int,
                                                        unsigned long,
                                                        const wchar_t *, int,
                                                        char *, int,
                                                        const char *, int *);
__declspec(dllimport) unsigned long __stdcall GetFullPathNameW(
    const wchar_t *, unsigned long, wchar_t *, wchar_t **);
#else
#include <sys/stat.h>
#include <sys/types.h>
#if defined(__CYGWIN__)
/* Cygwin's gdb is a Windows debugger: ask Windows. */
__declspec(dllimport) int __stdcall IsDebuggerPresent(void);
#endif

/*
 * macOS: the debugger check needs BSD types that _POSIX_C_SOURCE or
 * _XOPEN_SOURCE hide (unless _DARWIN_C_SOURCE is also set). Without
 * them it is left out, and break mode behaves like print.
 */
#if defined(__APPLE__) &&                                            \
    ((!defined(_POSIX_C_SOURCE) && !defined(_XOPEN_SOURCE)) ||       \
     defined(_DARWIN_C_SOURCE))
#define HXTESTS_APPLE_DEBUGGER_ 1
#include <sys/sysctl.h>
#include <unistd.h>
#endif
#endif

#define HXTESTS_PATH_MAX_ 1024
#define HXTESTS_ID_MAX_ (2 * HXTESTS_NAME_MAX + 2)
#define HXTESTS_SHOW_MAX_ 256

enum
{
    HXTESTS_MODE_UNSET_,
    HXTESTS_MODE_BREAK_,
    HXTESTS_MODE_PRINT_,
    HXTESTS_MODE_LOG_,
    HXTESTS_MODE_COUNT_
};

enum
{
    HXTESTS_ACT_RUN_,
    HXTESTS_ACT_LIST_,
    HXTESTS_ACT_HXCI_LIST_,
    HXTESTS_ACT_HXCI_RUN_,
    HXTESTS_ACT_HELP_
};

enum
{
    HXTESTS_ST_PENDING_,
    HXTESTS_ST_PASS_,
    HXTESTS_ST_FAIL_,
    HXTESTS_ST_BLOCKED_,
    HXTESTS_ST_SKIP_
};

static struct
{
    hxtests_def *head;
    hxtests_def **tests;
    int count;
    char suite[HXTESTS_NAME_MAX + 1];
    const char *program;
    int mode;
    int action;
    int debugger;
    const char *run_id;
    char **ids;
    int nids;
    FILE *events;
    hxtests_def *current;
    int checks;
    int failed;
    int skipped;
    char skip_reason[512];
    double start_ms;
    char dir[HXTESTS_PATH_MAX_];
    char dep_dirs[HXTESTS_MAX_DEPS][HXTESTS_PATH_MAX_];
} hxtests_g_;

/* Kept out of the struct: jmp_buf is over-aligned on some targets. */
static jmp_buf hxtests_stop_jump_;

/* -- platform ------------------------------------------------------------ */

static int hxtests_debugger_present_(void)
{
#if defined(_WIN32) || defined(__CYGWIN__)
    return IsDebuggerPresent() != 0;
#elif defined(HXTESTS_APPLE_DEBUGGER_)
    int mib[4];
    struct kinfo_proc info;
    size_t size = sizeof info;

    mib[0] = CTL_KERN;
    mib[1] = KERN_PROC;
    mib[2] = KERN_PROC_PID;
    mib[3] = (int)getpid();
    memset(&info, 0, sizeof info);
    if (sysctl(mib, 4, &info, &size, NULL, 0) != 0)
        return 0;
    return (info.kp_proc.p_flag & P_TRACED) != 0;
#elif defined(__linux__)
    char line[256];
    int tracer = 0;
    FILE *pfile = fopen("/proc/self/status", "r");

    if (!pfile)
        return 0;
    while (fgets(line, sizeof line, pfile))
    {
        if (strncmp(line, "TracerPid:", 10) == 0)
        {
            tracer = atoi(line + 10);
            break;
        }
    }
    fclose(pfile);
    return tracer != 0;
#else
    return 0;
#endif
}

void hxtests_debugbreak_(void)
{
#if defined(SIGTRAP)
    raise(SIGTRAP);
#else
    abort();
#endif
}

#if defined(_WIN32)
/*
 * A path for the wide file APIs: UTF-8 (or, when not valid UTF-8, the
 * ANSI code page), made absolute with the \\?\ prefix that lifts the
 * 260-character limit. 0 when it cannot be; then plain fopen/mkdir.
 */
static int hxtests_wide_path_(const char *path, wchar_t *full, int size)
{
    wchar_t wide[HXTESTS_PATH_MAX_];
    unsigned long len;
    int i;

    /* 65001 is CP_UTF8, 8 is MB_ERR_INVALID_CHARS, 0 is CP_ACP. */
    if (MultiByteToWideChar(65001, 8, path, -1, wide,
                            HXTESTS_PATH_MAX_) <= 0 &&
        MultiByteToWideChar(0, 0, path, -1, wide, HXTESTS_PATH_MAX_) <= 0)
        return 0;
    for (i = 0; wide[i]; i++)
    {
        if (wide[i] == L'/')
            wide[i] = L'\\';
    }
    wcscpy(full, L"\\\\?\\");
    len = GetFullPathNameW(wide, (unsigned long)size - 4, full + 4, NULL);

    /* A share (\\server) or a device (\\.\NUL) needs another prefix. */
    return len != 0 && len < (unsigned long)size - 4 &&
           !(full[4] == L'\\' && full[5] == L'\\');
}
#endif

FILE *hxtests_fopen(const char *path, const char *mode)
{
#if defined(_WIN32)
    wchar_t full[HXTESTS_PATH_MAX_ + 8];
    wchar_t wmode[8];
    int i;

    if (!hxtests_wide_path_(path, full, HXTESTS_PATH_MAX_ + 8))
        return fopen(path, mode);
    for (i = 0; mode[i] && i < 7; i++)
        wmode[i] = (wchar_t)(unsigned char)mode[i];
    wmode[i] = L'\0';
    return _wfopen(full, wmode);
#else
    return fopen(path, mode);
#endif
}

int hxtests_mkdir(const char *path)
{
#if defined(_WIN32)
    wchar_t full[HXTESTS_PATH_MAX_ + 8];

    if (!hxtests_wide_path_(path, full, HXTESTS_PATH_MAX_ + 8))
        return _mkdir(path) == 0 ? 0 : -1;
    return _wmkdir(full) == 0 ? 0 : -1;
#else
    return mkdir(path, 0777) == 0 ? 0 : -1;
#endif
}

/*
 * An environment variable, empty counting as unset; 1 when set. On
 * Windows read wide and given as UTF-8, so paths hxci passes keep every
 * character whatever the ANSI code page.
 */
static int hxtests_getenv_(const char *name, char *out, size_t size)
{
#if defined(_WIN32)
    wchar_t wname[128];
    const wchar_t *pvalue;
    size_t i;

    for (i = 0; name[i] && i < 127; i++)
        wname[i] = (wchar_t)(unsigned char)name[i];
    wname[i] = L'\0';
    pvalue = _wgetenv(wname);
    if (!pvalue || !*pvalue)
        return 0;
    return WideCharToMultiByte(65001, 0, pvalue, -1, out, (int)size, NULL,
                               NULL) > 0;
#else
    const char *pvalue = getenv(name);

    if (!pvalue || !*pvalue || strlen(pvalue) >= size)
        return 0;
    strcpy(out, pvalue);
    return 1;
#endif
}

static double hxtests_now_ms_(void)
{
#if defined(_WIN32)
    return (double)GetTickCount64();
#elif defined(TIME_UTC)
    struct timespec now;

    timespec_get(&now, TIME_UTC);
    return (double)now.tv_sec * 1000.0 + (double)now.tv_nsec / 1e6;
#else
    return (double)clock() * 1000.0 / CLOCKS_PER_SEC;
#endif
}

/* -- helpers ------------------------------------------------------------- */

static void hxtests_fatal_(const char *fmt, ...)
{
    va_list args;

    fflush(stdout);
    fputs("hxtests: error: ", stderr);
    va_start(args, fmt);
    vfprintf(stderr, fmt, args);
    va_end(args);
    fputc('\n', stderr);
    exit(2);
}

static int hxtests_name_char_(int c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9') || c == '_' || c == '.' || c == '-';
}

static int hxtests_valid_name_(const char *name, size_t len)
{
    size_t i;

    if (len == 0 || len > HXTESTS_NAME_MAX)
        return 0;
    for (i = 0; i < len; i++)
    {
        if (!hxtests_name_char_((unsigned char)name[i]))
            return 0;
    }
    return 1;
}

/* A dependency is "name" or "suite/name". */
static int hxtests_valid_dep_(const char *dep)
{
    const char *pslash = strchr(dep, '/');

    if (!pslash)
        return hxtests_valid_name_(dep, strlen(dep));
    return hxtests_valid_name_(dep, (size_t)(pslash - dep)) &&
           hxtests_valid_name_(pslash + 1, strlen(pslash + 1));
}

static const char *hxtests_suite_of_(const hxtests_def *pdef)
{
    if (pdef->suite)
        return pdef->suite;
    return hxtests_g_.suite;
}

static void hxtests_qualify_(const char *suite, const char *name, char *out,
                             size_t size)
{
    if (strchr(name, '/'))
        snprintf(out, size, "%s", name);
    else
        snprintf(out, size, "%s/%s", suite, name);
}

static void hxtests_id_of_(const hxtests_def *pdef, char *out, size_t size)
{
    snprintf(out, size, "%s/%s", hxtests_suite_of_(pdef), pdef->name);
}

static int hxtests_index_of_(const char *id)
{
    char other[HXTESTS_ID_MAX_];
    int i;

    for (i = 0; i < hxtests_g_.count; i++)
    {
        hxtests_id_of_(hxtests_g_.tests[i], other, sizeof other);
        if (strcmp(other, id) == 0)
            return i;
    }
    return -1;
}

static void hxtests_dep_id_(const hxtests_def *pdef, int dep, char *out,
                            size_t size)
{
    hxtests_qualify_(hxtests_suite_of_(pdef), pdef->deps[dep], out, size);
}

static int hxtests_dep_index_(const hxtests_def *pdef, int dep)
{
    char id[HXTESTS_ID_MAX_];

    hxtests_dep_id_(pdef, dep, id, sizeof id);
    return hxtests_index_of_(id);
}

static int hxtests_dep_count_(const hxtests_def *pdef)
{
    int count = 0;

    while (count < HXTESTS_MAX_DEPS && pdef->deps[count])
        count++;
    return count;
}

static void hxtests_mkdirs_(char *path)
{
    char *pscan;
    char saved;

    for (pscan = path; *pscan; pscan++)
    {
        if ((*pscan == '/' || *pscan == '\\') && pscan != path)
        {
            saved = *pscan;
            *pscan = '\0';
            hxtests_mkdir(path);
            *pscan = saved;
        }
    }
    hxtests_mkdir(path);
}

static void hxtests_json_str_(FILE *pfile, const char *text)
{
    const unsigned char *pscan;

    if (!text)
    {
        fputs("null", pfile);
        return;
    }
    fputc('"', pfile);
    for (pscan = (const unsigned char *)text; *pscan; pscan++)
    {
        switch (*pscan)
        {
        case '"':
            fputs("\\\"", pfile);
            break;
        case '\\':
            fputs("\\\\", pfile);
            break;
        case '\n':
            fputs("\\n", pfile);
            break;
        case '\r':
            fputs("\\r", pfile);
            break;
        case '\t':
            fputs("\\t", pfile);
            break;
        default:
            if (*pscan < 0x20)
                fprintf(pfile, "\\u%04x", *pscan);
            else
                fputc(*pscan, pfile);
            break;
        }
    }
    fputc('"', pfile);
}

/* -- registry ------------------------------------------------------------ */

void hxtests_register_(hxtests_def *pdef)
{
    pdef->next = hxtests_g_.head;
    hxtests_g_.head = pdef;
}

static int hxtests_compare_(const void *pa, const void *pb)
{
    const hxtests_def *pleft = *(const hxtests_def *const *)pa;
    const hxtests_def *pright = *(const hxtests_def *const *)pb;
    int order = strcmp(pleft->file, pright->file);

    if (order != 0)
        return order;
    return (pleft->line > pright->line) - (pleft->line < pright->line);
}

/* Tests in source order: by file, then line. */
static void hxtests_collect_(void)
{
    hxtests_def *pdef;
    int count = 0;

    for (pdef = hxtests_g_.head; pdef; pdef = pdef->next)
        count++;
    hxtests_g_.tests =
        (hxtests_def **)calloc(count ? count : 1, sizeof(hxtests_def *));
    if (!hxtests_g_.tests)
        hxtests_fatal_("out of memory");
    hxtests_g_.count = 0;
    for (pdef = hxtests_g_.head; pdef; pdef = pdef->next)
        hxtests_g_.tests[hxtests_g_.count++] = pdef;
    qsort(hxtests_g_.tests, count, sizeof(hxtests_def *), hxtests_compare_);
}

static void hxtests_visit_cycle_(int index, char *color)
{
    const hxtests_def *pdef = hxtests_g_.tests[index];
    char id[HXTESTS_ID_MAX_];
    int dep;
    int other;

    color[index] = 1;
    for (dep = 0; dep < hxtests_dep_count_(pdef); dep++)
    {
        other = hxtests_dep_index_(pdef, dep);
        if (other < 0)
            continue;
        if (color[other] == 1)
        {
            hxtests_id_of_(pdef, id, sizeof id);
            hxtests_fatal_("%s:%d: dependency cycle: %s depends on %s, "
                           "which leads back to it",
                           pdef->file, pdef->line, id, pdef->deps[dep]);
        }
        if (color[other] == 0)
            hxtests_visit_cycle_(other, color);
    }
    color[index] = 2;
}

static void hxtests_validate_(void)
{
    const hxtests_def *pdef;
    const hxtests_def *pother;
    const char *suite;
    char id[HXTESTS_ID_MAX_];
    char other[HXTESTS_ID_MAX_];
    char *color;
    size_t len;
    int i;
    int j;
    int dep;

    for (i = 0; i < hxtests_g_.count; i++)
    {
        pdef = hxtests_g_.tests[i];
        suite = hxtests_suite_of_(pdef);
        if (!hxtests_valid_name_(pdef->name, strlen(pdef->name)))
            hxtests_fatal_("%s:%d: invalid test name '%s' (A-Z a-z 0-9 _ . -, "
                           "at most %d characters)",
                           pdef->file, pdef->line, pdef->name,
                           HXTESTS_NAME_MAX);
        if (!hxtests_valid_name_(suite, strlen(suite)))
            hxtests_fatal_("%s:%d: invalid suite name '%s'", pdef->file,
                           pdef->line, suite);
        hxtests_id_of_(pdef, id, sizeof id);
        if (pdef->timeout_ms < 0 || pdef->slots < 0)
            hxtests_fatal_("%s:%d: %s: timeout_ms and slots must not be "
                           "negative",
                           pdef->file, pdef->line, id);
        if (pdef->retries < 0 || pdef->retries > HXTESTS_MAX_RETRIES)
            hxtests_fatal_("%s:%d: %s: retries must be 0 to %d",
                           pdef->file, pdef->line, id, HXTESTS_MAX_RETRIES);
        for (j = 0; j < i; j++)
        {
            pother = hxtests_g_.tests[j];
            hxtests_id_of_(pother, other, sizeof other);
            if (strcmp(id, other) == 0)
                hxtests_fatal_("duplicate test id '%s' (%s:%d and %s:%d)", id,
                               pother->file, pother->line, pdef->file,
                               pdef->line);
        }
        len = strlen(suite);
        for (dep = 0; dep < hxtests_dep_count_(pdef); dep++)
        {
            if (!hxtests_valid_dep_(pdef->deps[dep]))
                hxtests_fatal_("%s:%d: %s: invalid dependency '%s'",
                               pdef->file, pdef->line, id, pdef->deps[dep]);
            hxtests_dep_id_(pdef, dep, other, sizeof other);

            /* Another suite may live in another binary; this one may not. */
            if (strncmp(other, suite, len) == 0 && other[len] == '/' &&
                hxtests_index_of_(other) < 0)
                hxtests_fatal_("%s:%d: %s: unknown dependency '%s'",
                               pdef->file, pdef->line, id, other);
        }
    }
    color = (char *)calloc(hxtests_g_.count ? hxtests_g_.count : 1, 1);
    if (!color)
        hxtests_fatal_("out of memory");
    for (i = 0; i < hxtests_g_.count; i++)
    {
        if (color[i] == 0)
            hxtests_visit_cycle_(i, color);
    }
    free(color);
}

/* -- command line -------------------------------------------------------- */

static int hxtests_parse_mode_(const char *text)
{
    int mode = HXTESTS_MODE_UNSET_;

    if (strcmp(text, "break") == 0)
        mode = HXTESTS_MODE_BREAK_;
    else if (strcmp(text, "print") == 0)
        mode = HXTESTS_MODE_PRINT_;
    else if (strcmp(text, "log") == 0)
        mode = HXTESTS_MODE_LOG_;
    else if (strcmp(text, "count") == 0)
        mode = HXTESTS_MODE_COUNT_;
    else
        hxtests_fatal_("unknown assert mode '%s' (break, print, log, count)",
                       text);
    return mode;
}

static void hxtests_set_suite_(const char *argv0)
{
#if defined(HXTESTS_SUITE)
    (void)argv0;
    snprintf(hxtests_g_.suite, sizeof hxtests_g_.suite, "%s", HXTESTS_SUITE);
#else
    const char *pbase = argv0 ? argv0 : "";
    const char *pscan;
    const char *pext;
    size_t len;
    size_t i;

    for (pscan = pbase; *pscan; pscan++)
    {
        if (*pscan == '/' || *pscan == '\\')
            pbase = pscan + 1;
    }
    len = strlen(pbase);
    pext = pbase + len - 4;
    if (len > 4 && pext[0] == '.' && (pext[1] == 'e' || pext[1] == 'E') &&
        (pext[2] == 'x' || pext[2] == 'X') &&
        (pext[3] == 'e' || pext[3] == 'E'))
        len -= 4;
    if (len > 10 && strncmp(pbase, "run_tests_", 10) == 0)
    {
        pbase += 10;
        len -= 10;
    }
    if (len > HXTESTS_NAME_MAX)
        len = HXTESTS_NAME_MAX;

    /* Suite names become directory names: replace anything unsafe. */
    for (i = 0; i < len; i++)
        hxtests_g_.suite[i] =
            hxtests_name_char_((unsigned char)pbase[i]) ? pbase[i] : '_';
    hxtests_g_.suite[len] = '\0';
    if (len == 0)
        snprintf(hxtests_g_.suite, sizeof hxtests_g_.suite, "tests");
#endif
}

void hxtests_init(int argc, char **argv)
{
    const char *parg;
    char assert_mode[16];
    int i;

    hxtests_g_.program = argc > 0 && argv[0] ? argv[0] : "run_tests";
    hxtests_set_suite_(argc > 0 ? argv[0] : NULL);
    hxtests_g_.ids = (char **)calloc(argc > 0 ? argc : 1, sizeof(char *));
    if (!hxtests_g_.ids)
        hxtests_fatal_("out of memory");
    for (i = 1; i < argc; i++)
    {
        parg = argv[i];
        if (strcmp(parg, "--hxci-list") == 0)
        {
            hxtests_g_.action = HXTESTS_ACT_HXCI_LIST_;
        }
        else if (strcmp(parg, "--hxci-run") == 0)
        {
            if (i + 1 >= argc)
                hxtests_fatal_("--hxci-run needs a test id");
            hxtests_g_.action = HXTESTS_ACT_HXCI_RUN_;
            hxtests_g_.run_id = argv[++i];
        }
        else if (strcmp(parg, "--list") == 0)
        {
            hxtests_g_.action = HXTESTS_ACT_LIST_;
        }
        else if (strncmp(parg, "--assert=", 9) == 0)
        {
            hxtests_g_.mode = hxtests_parse_mode_(parg + 9);
        }
        else if (strcmp(parg, "--help") == 0 || strcmp(parg, "-h") == 0)
        {
            hxtests_g_.action = HXTESTS_ACT_HELP_;
        }
        else if (parg[0] == '-')
        {
            hxtests_fatal_("unknown option '%s' (try --help)", parg);
        }
        else
        {
            hxtests_g_.ids[hxtests_g_.nids++] = argv[i];
        }
    }
    if (hxtests_g_.mode == HXTESTS_MODE_UNSET_ &&
        hxtests_getenv_("HXCI_ASSERT", assert_mode, sizeof assert_mode))
        hxtests_g_.mode = hxtests_parse_mode_(assert_mode);
    hxtests_collect_();
    hxtests_validate_();
    hxtests_g_.debugger = hxtests_debugger_present_();
}

/* -- asserts ------------------------------------------------------------- */

static void hxtests_fail_(int require, const char *expr, const char *a,
                          const char *b, const char *file, int line)
{
    FILE *pevents = hxtests_g_.events;

    hxtests_g_.failed++;
    if (hxtests_g_.mode == HXTESTS_MODE_COUNT_)
        return;
    if (hxtests_g_.mode == HXTESTS_MODE_LOG_ && pevents)
    {
        fputs("{\"ev\":\"assert\",\"kind\":", pevents);
        hxtests_json_str_(pevents, require ? "require" : "check");
        fputs(",\"file\":", pevents);
        hxtests_json_str_(pevents, file);
        fprintf(pevents, ",\"line\":%d,\"expr\":", line);
        hxtests_json_str_(pevents, expr);
        fputs(",\"a\":", pevents);
        hxtests_json_str_(pevents, a);
        fputs(",\"b\":", pevents);
        hxtests_json_str_(pevents, b);
        fputs(",\"msg\":null}\n", pevents);
        fflush(pevents);
        return;
    }
    printf("%s:%d: %s failed: %s", file, line, require ? "require" : "check",
           expr);
    if (a)
        printf(" [%s vs %s]", a, b);
    putchar('\n');
    fflush(stdout);
}

int hxtests_check_(int require, int ok, const char *expr, const char *file,
                   int line)
{
    hxtests_g_.checks++;
    if (!ok)
        hxtests_fail_(require, expr, NULL, NULL, file, line);
    return ok;
}

int hxtests_check_int_(int require, long long a, long long b, int equal,
                       const char *expr, const char *file, int line)
{
    char text_a[32];
    char text_b[32];
    int ok = equal ? a == b : a != b;

    hxtests_g_.checks++;
    if (!ok)
    {
        snprintf(text_a, sizeof text_a, "%lld", a);
        snprintf(text_b, sizeof text_b, "%lld", b);
        hxtests_fail_(require, expr, text_a, text_b, file, line);
    }
    return ok;
}

int hxtests_check_uint_(int require, unsigned long long a,
                        unsigned long long b, const char *expr,
                        const char *file, int line)
{
    char text_a[32];
    char text_b[32];
    int ok = a == b;

    hxtests_g_.checks++;
    if (!ok)
    {
        snprintf(text_a, sizeof text_a, "%llu", a);
        snprintf(text_b, sizeof text_b, "%llu", b);
        hxtests_fail_(require, expr, text_a, text_b, file, line);
    }
    return ok;
}

static void hxtests_quote_(const char *text, char *out, size_t size)
{
    if (!text)
        snprintf(out, size, "NULL");
    else if (strlen(text) > 200)
        snprintf(out, size, "\"%.200s\"...", text);
    else
        snprintf(out, size, "\"%s\"", text);
}

int hxtests_check_str_(int require, const char *a, const char *b,
                       const char *expr, const char *file, int line)
{
    char text_a[HXTESTS_SHOW_MAX_];
    char text_b[HXTESTS_SHOW_MAX_];
    int ok;

    hxtests_g_.checks++;
    if (!a || !b)
        ok = a == b;
    else
        ok = strcmp(a, b) == 0;
    if (!ok)
    {
        hxtests_quote_(a, text_a, sizeof text_a);
        hxtests_quote_(b, text_b, sizeof text_b);
        hxtests_fail_(require, expr, text_a, text_b, file, line);
    }
    return ok;
}

int hxtests_check_mem_(int require, const void *a, const void *b, size_t size,
                       const char *expr, const char *file, int line)
{
    const unsigned char *pleft = (const unsigned char *)a;
    const unsigned char *pright = (const unsigned char *)b;
    char text_a[64];
    char text_b[64];
    size_t i;

    hxtests_g_.checks++;
    for (i = 0; i < size; i++)
    {
        if (pleft[i] != pright[i])
        {
            snprintf(text_a, sizeof text_a, "byte %lu: 0x%02x",
                     (unsigned long)i, pleft[i]);
            snprintf(text_b, sizeof text_b, "0x%02x", pright[i]);
            hxtests_fail_(require, expr, text_a, text_b, file, line);
            return 0;
        }
    }
    return 1;
}

int hxtests_check_near_(int require, double a, double b, double eps,
                        const char *expr, const char *file, int line)
{
    char text_a[64];
    char text_b[96];
    double diff = a - b;
    int ok;

    if (diff < 0)
        diff = -diff;

    /* Written so that NaN fails. */
    ok = diff <= eps;
    hxtests_g_.checks++;
    if (!ok)
    {
        snprintf(text_a, sizeof text_a, "%.17g", a);
        snprintf(text_b, sizeof text_b, "%.17g (eps %g)", b, eps);
        hxtests_fail_(require, expr, text_a, text_b, file, line);
    }
    return ok;
}

int hxtests_break_wanted_(void)
{
    return hxtests_g_.mode == HXTESTS_MODE_BREAK_ && hxtests_g_.debugger;
}

void hxtests_stop_(void)
{
    if (hxtests_g_.current)
        longjmp(hxtests_stop_jump_, 1);
    exit(1);
}

void hxtests_skip(const char *fmt, ...)
{
    va_list args;

    if (!hxtests_g_.current)
        hxtests_fatal_("hxtests_skip outside a test");
    va_start(args, fmt);
    vsnprintf(hxtests_g_.skip_reason, sizeof hxtests_g_.skip_reason, fmt,
              args);
    va_end(args);
    hxtests_g_.skipped = 1;
    longjmp(hxtests_stop_jump_, 1);
}

void hxtests_note(const char *fmt, ...)
{
    char text[1024];
    va_list args;

    va_start(args, fmt);
    vsnprintf(text, sizeof text, fmt, args);
    va_end(args);
    if (hxtests_g_.mode == HXTESTS_MODE_LOG_ && hxtests_g_.events)
    {
        fputs("{\"ev\":\"note\",\"msg\":", hxtests_g_.events);
        hxtests_json_str_(hxtests_g_.events, text);
        fputs("}\n", hxtests_g_.events);
        fflush(hxtests_g_.events);
        return;
    }
    printf("note: %s\n", text);
    fflush(stdout);
}

/* -- directories --------------------------------------------------------- */

const char *hxtests_dir(void)
{
    const hxtests_def *pdef = hxtests_g_.current;

    if (!pdef)
        return NULL;
    if (hxtests_g_.dir[0] != '\0')
        return hxtests_g_.dir;
    if (hxtests_g_.action != HXTESTS_ACT_HXCI_RUN_ ||
        !hxtests_getenv_("HXCI_TEST_DIR", hxtests_g_.dir,
                         sizeof hxtests_g_.dir))
    {
        snprintf(hxtests_g_.dir, sizeof hxtests_g_.dir,
                 "hxci_temp/standalone/%s/%s", hxtests_suite_of_(pdef),
                 pdef->name);
        hxtests_mkdirs_(hxtests_g_.dir);
    }
    return hxtests_g_.dir;
}

const char *hxtests_dep_dir(const char *dep)
{
    const hxtests_def *pdef = hxtests_g_.current;
    const char *pslash;
    char want[HXTESTS_ID_MAX_];
    char have[HXTESTS_ID_MAX_];
    char text[HXTESTS_ID_MAX_ + 64];
    int index;

    if (!pdef || !dep)
        return NULL;
    hxtests_qualify_(hxtests_suite_of_(pdef), dep, want, sizeof want);
    for (index = 0; index < hxtests_dep_count_(pdef); index++)
    {
        hxtests_dep_id_(pdef, index, have, sizeof have);
        if (strcmp(have, want) == 0)
            break;
    }
    if (index == hxtests_dep_count_(pdef))
    {
        snprintf(text, sizeof text,
                 "hxtests_dep_dir(\"%s\"): not a declared dependency", dep);
        hxtests_check_(1, 0, text, pdef->file, pdef->line);
        hxtests_stop_();
    }
    if (hxtests_g_.dep_dirs[index][0] == '\0')
    {
        pslash = strchr(want, '/');
        snprintf(text, sizeof text, "HXCI_DEP_DIR_%.*s__%s",
                 (int)(pslash - want), want, pslash + 1);
        if (hxtests_g_.action != HXTESTS_ACT_HXCI_RUN_ ||
            !hxtests_getenv_(text, hxtests_g_.dep_dirs[index],
                             HXTESTS_PATH_MAX_))
            snprintf(hxtests_g_.dep_dirs[index], HXTESTS_PATH_MAX_,
                     "hxci_temp/standalone/%s", want);
    }
    return hxtests_g_.dep_dirs[index];
}

/* -- running ------------------------------------------------------------- */

static void hxtests_on_signal_(int sig)
{
    const hxtests_def *pdef = hxtests_g_.current;

    if (pdef)
    {
        printf("CRASH   %s/%s (signal %d)\n", hxtests_suite_of_(pdef),
               pdef->name, sig);
        fflush(stdout);
    }
    signal(sig, SIG_DFL);
    raise(sig);
}

static void hxtests_catch_signals_(void)
{
    signal(SIGSEGV, hxtests_on_signal_);
    signal(SIGILL, hxtests_on_signal_);
    signal(SIGFPE, hxtests_on_signal_);
    signal(SIGABRT, hxtests_on_signal_);
}

static void hxtests_open_events_(void)
{
    char path[HXTESTS_PATH_MAX_];

    if (hxtests_getenv_("HXCI_EVENTS", path, sizeof path))
    {
        hxtests_g_.events = hxtests_fopen(path, "a");
        if (!hxtests_g_.events)
            hxtests_fatal_("cannot open events file '%s'", path);
    }
    if (hxtests_g_.mode == HXTESTS_MODE_LOG_ && !hxtests_g_.events)
        hxtests_g_.mode = HXTESTS_MODE_PRINT_;
}

static long hxtests_elapsed_ms_(void)
{
    return (long)(hxtests_now_ms_() - hxtests_g_.start_ms + 0.5);
}

/*
 * Returns HXTESTS_ST_PASS_, _FAIL_ or _SKIP_. A REQUIRE failure or a skip
 * longjmps back here; a check that failed first wins over a skip.
 */
static int hxtests_run_one_(hxtests_def *pdef)
{
    int i;

    hxtests_g_.current = pdef;
    hxtests_g_.checks = 0;
    hxtests_g_.failed = 0;
    hxtests_g_.skipped = 0;
    hxtests_g_.skip_reason[0] = '\0';
    hxtests_g_.dir[0] = '\0';
    for (i = 0; i < HXTESTS_MAX_DEPS; i++)
        hxtests_g_.dep_dirs[i][0] = '\0';
    hxtests_g_.start_ms = hxtests_now_ms_();
    if (setjmp(hxtests_stop_jump_) == 0)
        hxtests_g_.current->fn();
    if (hxtests_g_.failed)
        return HXTESTS_ST_FAIL_;
    return hxtests_g_.skipped ? HXTESTS_ST_SKIP_ : HXTESTS_ST_PASS_;
}

static void hxtests_list_(void)
{
    const hxtests_def *pdef;
    char id[HXTESTS_ID_MAX_];
    int i;
    int dep;

    for (i = 0; i < hxtests_g_.count; i++)
    {
        pdef = hxtests_g_.tests[i];
        hxtests_id_of_(pdef, id, sizeof id);
        printf("%-40s %s:%d", id, pdef->file, pdef->line);
        for (dep = 0; dep < hxtests_dep_count_(pdef); dep++)
        {
            hxtests_dep_id_(pdef, dep, id, sizeof id);
            printf("%s%s", dep == 0 ? "  needs " : ", ", id);
        }
        putchar('\n');
    }
}

static void hxtests_list_json_(void)
{
    const hxtests_def *pdef;
    char id[HXTESTS_ID_MAX_];
    int i;
    int k;

    printf("{\"hxtests\":%d,\"suite\":", HXTESTS_PROTOCOL);
    hxtests_json_str_(stdout, hxtests_g_.suite);
    fputs(",\"lang\":\"c\",\"tests\":[", stdout);
    for (i = 0; i < hxtests_g_.count; i++)
    {
        pdef = hxtests_g_.tests[i];
        fputs(i == 0 ? "\n{\"name\":" : ",\n{\"name\":", stdout);
        hxtests_json_str_(stdout, pdef->name);
        fputs(",\"suite\":", stdout);
        hxtests_json_str_(stdout, hxtests_suite_of_(pdef));
        fputs(",\"file\":", stdout);
        hxtests_json_str_(stdout, pdef->file);
        printf(",\"line\":%d,\"deps\":[", pdef->line);
        for (k = 0; k < hxtests_dep_count_(pdef); k++)
        {
            hxtests_dep_id_(pdef, k, id, sizeof id);
            if (k > 0)
                putchar(',');
            hxtests_json_str_(stdout, id);
        }
        printf("],\"timeout_ms\":%ld,\"slots\":%d,\"lock\":",
               pdef->timeout_ms ? pdef->timeout_ms
                                : HXTESTS_DEFAULT_TIMEOUT_MS,
               pdef->slots ? pdef->slots : 1);
        hxtests_json_str_(stdout, pdef->lock);
        printf(",\"outputs\":%s,\"inputs\":[",
               pdef->outputs ? "true" : "false");
        for (k = 0; k < HXTESTS_MAX_INPUTS && pdef->inputs[k]; k++)
        {
            if (k > 0)
                putchar(',');
            hxtests_json_str_(stdout, pdef->inputs[k]);
        }
        printf("],\"retries\":%d}", pdef->retries);
    }
    fputs("]}\n", stdout);
}

static int hxtests_run_hxci_(void)
{
    char id[HXTESTS_ID_MAX_];
    int index;
    int st;

    hxtests_qualify_(hxtests_g_.suite, hxtests_g_.run_id, id, sizeof id);
    index = hxtests_index_of_(id);
    if (index < 0)
        hxtests_fatal_("unknown test '%s'", hxtests_g_.run_id);
    if (hxtests_g_.mode == HXTESTS_MODE_UNSET_)
        hxtests_g_.mode = HXTESTS_MODE_LOG_;
    hxtests_open_events_();
    hxtests_catch_signals_();
    st = hxtests_run_one_(hxtests_g_.tests[index]);
    if (hxtests_g_.events)
    {
        fprintf(hxtests_g_.events,
                "{\"ev\":\"end\",\"status\":\"%s\",\"checks\":%d,"
                "\"failed\":%d,\"ms\":%ld",
                st == HXTESTS_ST_PASS_   ? "pass"
                : st == HXTESTS_ST_SKIP_ ? "skip"
                                         : "fail",
                hxtests_g_.checks, hxtests_g_.failed, hxtests_elapsed_ms_());
        if (st == HXTESTS_ST_SKIP_)
        {
            fputs(",\"reason\":", hxtests_g_.events);
            hxtests_json_str_(hxtests_g_.events, hxtests_g_.skip_reason);
        }
        fputs("}\n", hxtests_g_.events);
        fclose(hxtests_g_.events);
        hxtests_g_.events = NULL;
    }
    else if (st == HXTESTS_ST_SKIP_)
        printf("skipped: %s\n", hxtests_g_.skip_reason);
    fflush(stdout);
    return st == HXTESTS_ST_FAIL_ ? 1 : 0;
}

/* Depth-first: dependencies are placed before the tests that need them. */
static void hxtests_order_(int index, char *mark, int *order, int *count)
{
    const hxtests_def *pdef = hxtests_g_.tests[index];
    int dep;
    int other;

    if (mark[index])
        return;
    mark[index] = 1;
    for (dep = 0; dep < hxtests_dep_count_(pdef); dep++)
    {
        other = hxtests_dep_index_(pdef, dep);
        if (other >= 0)
            hxtests_order_(other, mark, order, count);
    }
    order[(*count)++] = index;
}

static int hxtests_run_standalone_(void)
{
    hxtests_def *pdef;
    char id[HXTESTS_ID_MAX_];
    char dep_id[HXTESTS_ID_MAX_];
    char reason[HXTESTS_ID_MAX_ + 64];
    char *mark;
    char *status;
    int *order;
    int norder = 0;
    int passed = 0;
    int failed = 0;
    int blocked = 0;
    int skipped = 0;
    int skip;
    int i;
    int k;
    int dep;
    int other;

    mark = (char *)calloc(hxtests_g_.count + 1, 1);
    status = (char *)calloc(hxtests_g_.count + 1, 1);
    order = (int *)calloc(hxtests_g_.count + 1, sizeof(int));
    if (!mark || !status || !order)
        hxtests_fatal_("out of memory");
    for (i = 0; i < hxtests_g_.nids; i++)
    {
        hxtests_qualify_(hxtests_g_.suite, hxtests_g_.ids[i], id, sizeof id);
        if (hxtests_index_of_(id) < 0)
            hxtests_fatal_("unknown test '%s' (try --list)",
                           hxtests_g_.ids[i]);
    }
    for (i = 0; i < hxtests_g_.count; i++)
    {
        hxtests_id_of_(hxtests_g_.tests[i], id, sizeof id);
        for (k = 0; k < hxtests_g_.nids; k++)
        {
            hxtests_qualify_(hxtests_g_.suite, hxtests_g_.ids[k], dep_id,
                             sizeof dep_id);
            if (strcmp(id, dep_id) == 0)
                break;
        }
        if (hxtests_g_.nids == 0 || k < hxtests_g_.nids)
            hxtests_order_(i, mark, order, &norder);
    }
    if (hxtests_g_.mode == HXTESTS_MODE_UNSET_)
        hxtests_g_.mode = hxtests_g_.debugger ? HXTESTS_MODE_BREAK_
                                              : HXTESTS_MODE_PRINT_;
    hxtests_open_events_();
    hxtests_catch_signals_();
    for (k = 0; k < norder; k++)
    {
        i = order[k];
        pdef = hxtests_g_.tests[i];
        hxtests_id_of_(pdef, id, sizeof id);
        reason[0] = '\0';
        skip = 0;
        for (dep = 0; dep < hxtests_dep_count_(pdef) && !reason[0]; dep++)
        {
            hxtests_dep_id_(pdef, dep, dep_id, sizeof dep_id);
            other = hxtests_dep_index_(pdef, dep);
            if (other < 0)
                snprintf(reason, sizeof reason,
                         "%s is in another binary: run under hxci", dep_id);
            else if (status[other] == HXTESTS_ST_FAIL_)
                snprintf(reason, sizeof reason, "%s failed", dep_id);
            else if (status[other] == HXTESTS_ST_BLOCKED_)
                snprintf(reason, sizeof reason, "%s blocked", dep_id);
            else if (status[other] == HXTESTS_ST_SKIP_)
            {
                snprintf(reason, sizeof reason, "%s skipped", dep_id);
                skip = 1;
            }
        }
        if (skip)
        {
            status[i] = HXTESTS_ST_SKIP_;
            skipped++;
            printf("SKIP    %s (%s)\n", id, reason);
            fflush(stdout);
            continue;
        }
        if (reason[0])
        {
            status[i] = HXTESTS_ST_BLOCKED_;
            blocked++;
            printf("BLOCKED %s (%s)\n", id, reason);
            fflush(stdout);
            continue;
        }
        status[i] = (char)hxtests_run_one_(pdef);
        if (status[i] == HXTESTS_ST_SKIP_)
        {
            skipped++;
            printf("SKIP    %s (%s)\n", id, hxtests_g_.skip_reason);
        }
        else if (status[i] == HXTESTS_ST_PASS_)
        {
            passed++;
            printf("PASS    %s (%d check%s, %ld ms)\n", id, hxtests_g_.checks,
                   hxtests_g_.checks == 1 ? "" : "s", hxtests_elapsed_ms_());
        }
        else
        {
            failed++;
            printf("FAIL    %s (%d of %d checks failed, %ld ms)\n", id,
                   hxtests_g_.failed, hxtests_g_.checks,
                   hxtests_elapsed_ms_());
        }
        fflush(stdout);
    }
    hxtests_g_.current = NULL;
    printf("hxtests: %d passed, %d failed, %d blocked", passed, failed,
           blocked);
    if (skipped)
        printf(", %d skipped", skipped);
    putchar('\n');
    fflush(stdout);
    if (hxtests_g_.events)
        fclose(hxtests_g_.events);
    free(mark);
    free(status);
    free(order);
    return failed || blocked ? 1 : 0;
}

static void hxtests_usage_(void)
{
    printf("usage: %s [options] [test ...]\n"
           "\n"
           "  (no tests)       run every test, dependencies first\n"
           "  test ...         run these tests and the dependencies they "
           "need\n"
           "  --list           list tests and their dependencies\n"
           "  --assert=MODE    on failure: break, print, log or count\n"
           "  --hxci-list      list tests as JSON (hxci protocol)\n"
           "  --hxci-run ID    run one test, no dependencies (hxci "
           "protocol)\n"
           "\n"
           "suite: %s\n",
           hxtests_g_.program, hxtests_g_.suite);
}

int hxtests_run(void)
{
    switch (hxtests_g_.action)
    {
    case HXTESTS_ACT_HELP_:
        hxtests_usage_();
        return 0;
    case HXTESTS_ACT_LIST_:
        hxtests_list_();
        return 0;
    case HXTESTS_ACT_HXCI_LIST_:
        hxtests_list_json_();
        return 0;
    case HXTESTS_ACT_HXCI_RUN_:
        return hxtests_run_hxci_();
    default:
        return hxtests_run_standalone_();
    }
}

#if defined(_MSC_VER)
#pragma warning(pop)
#endif

#endif /* HXTESTS_IMPLEMENTATION */
