/* plat_win32.c - plat.h for Windows (Vista or later). */
#if defined(_WIN32)

#if !defined(_WIN32_WINNT)
#define _WIN32_WINNT 0x0600
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "plat.h"

#if defined(_MSC_VER)
#pragma comment(lib, "shell32.lib")
#endif
#include <shellapi.h>

/* -- small growable buffer, local to this file --------------------------- */

typedef struct plat_buf_
{
    char *data;
    size_t len;
    size_t cap;
} plat_buf_;

static int plat_buf_reserve_(plat_buf_ *pbuf, size_t extra)
{
    size_t want = pbuf->len + extra + 1;
    char *pgrown;

    if (want <= pbuf->cap)
        return 1;
    if (want < pbuf->cap * 2)
        want = pbuf->cap * 2;
    pgrown = (char *)realloc(pbuf->data, want);
    if (!pgrown)
        return 0;
    pbuf->data = pgrown;
    pbuf->cap = want;
    return 1;
}

static int plat_buf_addn_(plat_buf_ *pbuf, const char *text, size_t len)
{
    if (!plat_buf_reserve_(pbuf, len))
        return 0;
    memcpy(pbuf->data + pbuf->len, text, len);
    pbuf->len += len;
    pbuf->data[pbuf->len] = '\0';
    return 1;
}

static int plat_buf_addc_(plat_buf_ *pbuf, char c)
{
    return plat_buf_addn_(pbuf, &c, 1);
}

/* -- threads ------------------------------------------------------------- */

struct plat_thread
{
    HANDLE handle;
    void (*fn)(void *);
    void *arg;
};

struct plat_mutex
{
    SRWLOCK lock;
};

struct plat_cond
{
    CONDITION_VARIABLE cond;
};

static DWORD WINAPI plat_thread_main_(LPVOID param)
{
    plat_thread *pworker = (plat_thread *)param;

    pworker->fn(pworker->arg);
    return 0;
}

plat_thread *plat_thread_start(void (*fn)(void *), void *parg)
{
    plat_thread *pworker = (plat_thread *)calloc(1, sizeof *pworker);

    if (!pworker)
        return NULL;
    pworker->fn = fn;
    pworker->arg = parg;
    pworker->handle = CreateThread(NULL, 0, plat_thread_main_, pworker, 0,
                                   NULL);
    if (!pworker->handle)
    {
        free(pworker);
        return NULL;
    }
    return pworker;
}

void plat_thread_join(plat_thread *pworker)
{
    WaitForSingleObject(pworker->handle, INFINITE);
    CloseHandle(pworker->handle);
    free(pworker);
}

plat_mutex *plat_mutex_new(void)
{
    plat_mutex *pmutex = (plat_mutex *)calloc(1, sizeof *pmutex);

    if (pmutex)
        InitializeSRWLock(&pmutex->lock);
    return pmutex;
}

void plat_mutex_lock(plat_mutex *pmutex)
{
    AcquireSRWLockExclusive(&pmutex->lock);
}

void plat_mutex_unlock(plat_mutex *pmutex)
{
    ReleaseSRWLockExclusive(&pmutex->lock);
}

void plat_mutex_free(plat_mutex *pmutex)
{
    free(pmutex);
}

plat_cond *plat_cond_new(void)
{
    plat_cond *pcond = (plat_cond *)calloc(1, sizeof *pcond);

    if (pcond)
        InitializeConditionVariable(&pcond->cond);
    return pcond;
}

void plat_cond_wait(plat_cond *pcond, plat_mutex *pmutex)
{
    SleepConditionVariableSRW(&pcond->cond, &pmutex->lock, INFINITE, 0);
}

void plat_cond_broadcast(plat_cond *pcond)
{
    WakeAllConditionVariable(&pcond->cond);
}

void plat_cond_free(plat_cond *pcond)
{
    free(pcond);
}

/* -- processes ----------------------------------------------------------- */

struct plat_proc
{
    HANDLE process;
    HANDLE job;
};

/*
 * Held while creating inheritable handles and calling CreateProcess, so a
 * child never inherits another child's log file.
 */
static SRWLOCK plat_spawn_lock_ = SRWLOCK_INIT;
static volatile LONG plat_interrupted_;

/* Quote one argument so CommandLineToArgv gives it back unchanged. */
static int plat_quote_arg_(plat_buf_ *pbuf, const char *arg)
{
    const char *pscan;
    size_t slashes = 0;
    size_t i;

    if (arg[0] != '\0' && !strpbrk(arg, " \t\n\v\""))
        return plat_buf_addn_(pbuf, arg, strlen(arg));
    if (!plat_buf_addc_(pbuf, '"'))
        return 0;
    for (pscan = arg;; pscan++)
    {
        if (*pscan == '\\')
        {
            slashes++;
            continue;
        }
        if (*pscan == '\0')
        {
            for (i = 0; i < slashes * 2; i++)
                plat_buf_addc_(pbuf, '\\');
            break;
        }
        if (*pscan == '"')
            slashes = slashes * 2 + 1;
        for (i = 0; i < slashes; i++)
            plat_buf_addc_(pbuf, '\\');
        slashes = 0;
        plat_buf_addc_(pbuf, *pscan);
    }
    return plat_buf_addc_(pbuf, '"');
}

static int plat_lower_(int c)
{
    if (c >= 'A' && c <= 'Z')
        return c - 'A' + 'a';
    return c;
}

/* Compares the NAME part of two "NAME=value" strings, ignoring case. */
static int plat_env_name_cmp_(const char *pleft, const char *pright)
{
    int left;
    int right;

    /* A leading '=' belongs to the name ("=C:=C:\\dir"). */
    if (*pleft == '=' && *pright == '=')
    {
        pleft++;
        pright++;
    }
    for (;;)
    {
        left = *pleft == '=' ? 0 : plat_lower_((unsigned char)*pleft);
        right = *pright == '=' ? 0 : plat_lower_((unsigned char)*pright);
        if (left != right || left == 0)
            return left - right;
        pleft++;
        pright++;
    }
}

static int plat_env_sort_(const void *pa, const void *pb)
{
    return plat_env_name_cmp_(*(const char *const *)pa,
                              *(const char *const *)pb);
}

static int plat_starts_nocase_(const char *text, const char *prefix)
{
    while (*prefix)
    {
        if (plat_lower_((unsigned char)*text) !=
            plat_lower_((unsigned char)*prefix))
            return 0;
        text++;
        prefix++;
    }
    return 1;
}

/*
 * Text to wide: UTF-8, or the ANSI code page when it is not valid UTF-8
 * (a depfile written in it, say). len -1 for NUL-terminated text, else
 * the byte count, NULs included (an environment block). Free it.
 */
static wchar_t *plat_widen_(const char *text, int len)
{
    UINT page = CP_UTF8;
    int count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text, len,
                                    NULL, 0);
    wchar_t *pwide;

    if (count <= 0)
    {
        page = CP_ACP;
        count = MultiByteToWideChar(CP_ACP, 0, text, len, NULL, 0);
    }
    if (count <= 0)
        return NULL;
    pwide = (wchar_t *)malloc((size_t)count * sizeof(wchar_t));
    if (pwide)
        MultiByteToWideChar(page, 0, text, len, pwide, count);
    return pwide;
}

/* Wide to UTF-8, len as for plat_widen_ (in wide characters); free it. */
static char *plat_narrow_n_(const wchar_t *text, int len)
{
    int count = WideCharToMultiByte(CP_UTF8, 0, text, len, NULL, 0, NULL,
                                    NULL);
    char *pout;

    if (count <= 0)
        return NULL;
    pout = (char *)malloc((size_t)count);
    if (pout)
        WideCharToMultiByte(CP_UTF8, 0, text, len, pout, count, NULL, NULL);
    return pout;
}

/* The process environment as a UTF-8 block; free it. */
static char *plat_env_strings_(void)
{
    wchar_t *pwide = GetEnvironmentStringsW();
    const wchar_t *pscan;
    char *pout;

    if (!pwide)
        return NULL;
    for (pscan = pwide; *pscan; pscan += wcslen(pscan) + 1)
        ;
    pout = plat_narrow_n_(pwide, (int)(pscan - pwide) + 1);
    FreeEnvironmentStringsW(pwide);
    return pout;
}

/*
 * The inherited environment minus stripped/overridden names, plus ours, as
 * a wide block for CREATE_UNICODE_ENVIRONMENT.
 */
static wchar_t *plat_env_block_(const plat_spawn_opts *popts)
{
    char *pstrings = plat_env_strings_();
    wchar_t *pwide;
    const char *pscan;
    const char **pentries;
    plat_buf_ block = { NULL, 0, 0 };
    size_t count = 0;
    size_t used = 0;
    size_t i;
    int keep;

    for (pscan = pstrings; pscan && *pscan; pscan += strlen(pscan) + 1)
        count++;
    for (i = 0; popts->env && popts->env[i]; i++)
        count++;
    pentries = (const char **)calloc(count + 1, sizeof(char *));
    if (!pentries)
        return NULL;
    for (pscan = pstrings; pscan && *pscan; pscan += strlen(pscan) + 1)
    {
        keep = !(popts->env_strip && pscan[0] != '=' &&
                 plat_starts_nocase_(pscan, popts->env_strip));
        for (i = 0; keep && popts->env && popts->env[i]; i++)
        {
            if (plat_env_name_cmp_(pscan, popts->env[i]) == 0)
                keep = 0;
        }
        if (keep)
            pentries[used++] = pscan;
    }
    for (i = 0; popts->env && popts->env[i]; i++)
        pentries[used++] = popts->env[i];
    qsort((void *)pentries, used, sizeof(char *), plat_env_sort_);
    for (i = 0; i < used; i++)
        plat_buf_addn_(&block, pentries[i], strlen(pentries[i]) + 1);
    plat_buf_addc_(&block, '\0');
    free((void *)pentries);
    free(pstrings);
    pwide = block.data ? plat_widen_(block.data, (int)block.len + 1) : NULL;
    free(block.data);
    return pwide;
}

/*
 * A path for the wide file APIs: absolute, backslashes, "." and ".."
 * resolved, and the \\?\ prefix (\\?\UNC\ for \\server\share) that lifts
 * the 260-character limit. NULL if the path cannot be converted; free it.
 */
static wchar_t *plat_wide_path_(const char *path)
{
    static const wchar_t prefix[] = L"\\\\?\\";
    static const wchar_t unc[] = L"\\\\?\\UNC\\";
    wchar_t *pwide;
    wchar_t *pfull;
    wchar_t *pout;
    DWORD need;
    DWORD len;
    size_t skip;
    int i;

    pwide = plat_widen_(path, -1);
    if (!pwide)
        return NULL;
    if (wcsncmp(pwide, prefix, 4) == 0)
        return pwide;
    for (i = 0; pwide[i]; i++)
    {
        if (pwide[i] == L'/')
            pwide[i] = L'\\';
    }
    need = GetFullPathNameW(pwide, 0, NULL, NULL);
    pfull = need ? (wchar_t *)malloc(((size_t)need + 1) * sizeof(wchar_t))
                 : NULL;
    len = pfull ? GetFullPathNameW(pwide, need + 1, pfull, NULL) : 0;
    free(pwide);
    if (len == 0 || len > need)
    {
        free(pfull);
        return NULL;
    }
    /* A device ("NUL" becomes \\.\NUL) is already in its own namespace. */
    if (wcsncmp(pfull, L"\\\\.\\", 4) == 0)
        return pfull;
    pout = (wchar_t *)malloc(((size_t)len + 9) * sizeof(wchar_t));
    if (pout)
    {
        if (pfull[0] == L'\\' && pfull[1] == L'\\')
        {
            skip = 2;
            wcscpy(pout, unc);
        }
        else
        {
            skip = 0;
            wcscpy(pout, prefix);
        }
        wcscat(pout, pfull + skip);
    }
    free(pfull);
    return pout;
}

/* A wide path with "\\name" (or "\\*") appended; free it. */
static wchar_t *plat_wide_join_(const wchar_t *base, const wchar_t *name)
{
    size_t len = wcslen(base);
    wchar_t *pout =
        (wchar_t *)malloc((len + wcslen(name) + 2) * sizeof(wchar_t));

    if (!pout)
        return NULL;
    wcscpy(pout, base);
    if (len == 0 || base[len - 1] != L'\\')
        wcscat(pout, L"\\");
    wcscat(pout, name);
    return pout;
}

/* A wide file name in UTF-8; free it. */
static char *plat_narrow_(const wchar_t *text)
{
    return plat_narrow_n_(text, -1);
}

static HANDLE plat_open_inheritable_(const char *path, int write)
{
    SECURITY_ATTRIBUTES attrs;
    wchar_t *pwide = plat_wide_path_(path);
    HANDLE handle;

    if (!pwide)
        return INVALID_HANDLE_VALUE;
    attrs.nLength = sizeof attrs;
    attrs.lpSecurityDescriptor = NULL;
    attrs.bInheritHandle = TRUE;
    handle = CreateFileW(pwide, write ? GENERIC_WRITE : GENERIC_READ,
                         FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                         &attrs, write ? CREATE_ALWAYS : OPEN_EXISTING,
                         FILE_ATTRIBUTE_NORMAL, NULL);
    free(pwide);
    return handle;
}

plat_proc *plat_spawn(const plat_spawn_opts *popts, char *err,
                      size_t errsize)
{
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits;
    STARTUPINFOW startup;
    PROCESS_INFORMATION info;
    plat_buf_ command = { NULL, 0, 0 };
    plat_proc *pproc;
    wchar_t *penv;
    wchar_t *pcommand;
    char *pexe;
    HANDLE out = INVALID_HANDLE_VALUE;
    HANDLE errh = INVALID_HANDLE_VALUE;
    HANDLE in = INVALID_HANDLE_VALUE;
    BOOL created;
    DWORD error = 0;
    int redirect = popts->out_path && popts->err_path;
    size_t i;

    /* argv[0] with backslashes: some programs parse their own path. */
    pexe = _strdup(popts->argv[0]);
    if (!pexe)
    {
        snprintf(err, errsize, "out of memory");
        return NULL;
    }
    for (i = 0; pexe[i]; i++)
    {
        if (pexe[i] == '/')
            pexe[i] = '\\';
    }
    plat_quote_arg_(&command, pexe);
    free(pexe);
    for (i = 1; popts->argv[i]; i++)
    {
        plat_buf_addc_(&command, ' ');
        plat_quote_arg_(&command, popts->argv[i]);
    }
    penv = plat_env_block_(popts);
    pproc = (plat_proc *)calloc(1, sizeof *pproc);
    if (!command.data || !penv || !pproc)
    {
        free(command.data);
        free(penv);
        free(pproc);
        snprintf(err, errsize, "out of memory");
        return NULL;
    }

    /* A job object lets plat_kill end the whole tree. */
    pproc->job = CreateJobObjectA(NULL, NULL);
    if (pproc->job)
    {
        memset(&limits, 0, sizeof limits);
        limits.BasicLimitInformation.LimitFlags =
            JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        SetInformationJobObject(pproc->job,
                                JobObjectExtendedLimitInformation, &limits,
                                sizeof limits);
    }
    memset(&startup, 0, sizeof startup);
    memset(&info, 0, sizeof info);
    startup.cb = sizeof startup;
    AcquireSRWLockExclusive(&plat_spawn_lock_);
    if (redirect)
    {
        out = plat_open_inheritable_(popts->out_path, 1);
        if (strcmp(popts->out_path, popts->err_path) == 0)
            errh = out;
        else
            errh = plat_open_inheritable_(popts->err_path, 1);
        in = plat_open_inheritable_("NUL", 0);
        startup.dwFlags = STARTF_USESTDHANDLES;
        startup.hStdInput = in;
        startup.hStdOutput = out;
        startup.hStdError = errh;
    }
    if (redirect && (out == INVALID_HANDLE_VALUE ||
                     errh == INVALID_HANDLE_VALUE ||
                     in == INVALID_HANDLE_VALUE))
    {
        error = GetLastError();
        created = FALSE;
    }
    else
    {
        pcommand = plat_widen_(command.data, -1);
        created = pcommand &&
                  CreateProcessW(NULL, pcommand, NULL, NULL, TRUE,
                                 CREATE_SUSPENDED | CREATE_UNICODE_ENVIRONMENT,
                                 penv, NULL, &startup, &info);
        if (!created)
            error = pcommand ? GetLastError() : ERROR_NO_UNICODE_TRANSLATION;
        free(pcommand);
    }
    if (out != INVALID_HANDLE_VALUE)
        CloseHandle(out);
    if (errh != INVALID_HANDLE_VALUE && errh != out)
        CloseHandle(errh);
    if (in != INVALID_HANDLE_VALUE)
        CloseHandle(in);
    ReleaseSRWLockExclusive(&plat_spawn_lock_);
    free(command.data);
    free(penv);
    if (!created)
    {
        if (pproc->job)
            CloseHandle(pproc->job);
        free(pproc);
        snprintf(err, errsize, "cannot start %s (Windows error %lu)",
                 popts->argv[0], (unsigned long)error);
        return NULL;
    }

    /*
     * Fails inside a job that forbids nesting (Windows 7); plat_kill then
     * only reaches the child itself.
     */
    if (pproc->job && !AssignProcessToJobObject(pproc->job, info.hProcess))
    {
        CloseHandle(pproc->job);
        pproc->job = NULL;
    }
    ResumeThread(info.hThread);
    CloseHandle(info.hThread);
    pproc->process = info.hProcess;
    return pproc;
}

int plat_wait(plat_proc *pproc, long timeout_ms, plat_exit *pexit)
{
    double deadline = plat_now_ms() + (double)timeout_ms;
    DWORD slice;
    DWORD code = 0;
    double left;

    memset(pexit, 0, sizeof *pexit);
    for (;;)
    {
        /* Look once before the deadline counts, so timeout 0 polls. */
        if (WaitForSingleObject(pproc->process, 0) == WAIT_OBJECT_0)
            break;
        slice = 50;
        if (timeout_ms >= 0)
        {
            left = deadline - plat_now_ms();
            if (left <= 0)
                return 0;
            if (left < slice)
                slice = (DWORD)left + 1;
        }
        if (WaitForSingleObject(pproc->process, slice) == WAIT_OBJECT_0)
            break;
        if (plat_interrupted_ && timeout_ms >= 0)
            return 0;
    }
    GetExitCodeProcess(pproc->process, &code);
    pexit->code = code;
    return 1;
}

void plat_kill(plat_proc *pproc)
{
    if (pproc->job)
        TerminateJobObject(pproc->job, 1);
    TerminateProcess(pproc->process, 1);
}

void plat_proc_free(plat_proc *pproc)
{
    CloseHandle(pproc->process);
    if (pproc->job)
        CloseHandle(pproc->job);
    free(pproc);
}

void plat_exit_text(const plat_exit *pexit, char *out, size_t size)
{
    if (pexit->signaled)
        snprintf(out, size, "signal %d", pexit->signal);
    else if (pexit->code >= 0x80000000UL)
        snprintf(out, size, "exception 0x%08lx", pexit->code);
    else
        snprintf(out, size, "exit %lu", pexit->code);
}

long plat_pid(void)
{
    return (long)GetCurrentProcessId();
}

int plat_pid_alive(long pid)
{
    HANDLE process = OpenProcess(SYNCHRONIZE, FALSE, (DWORD)pid);
    int alive;

    if (!process)
        return GetLastError() == ERROR_ACCESS_DENIED;
    alive = WaitForSingleObject(process, 0) == WAIT_TIMEOUT;
    CloseHandle(process);
    return alive;
}

static BOOL WINAPI plat_ctrl_handler_(DWORD type)
{
    if (type == CTRL_C_EVENT || type == CTRL_BREAK_EVENT)
    {
        plat_interrupted_ = 1;
        return TRUE;
    }
    return FALSE;
}

static UINT plat_console_cp_;

static void plat_restore_console_(void)
{
    SetConsoleOutputCP(plat_console_cp_);
}

void plat_utf8_args(int *pargc, char ***pargv)
{
    LPWSTR *pwide;
    char **pnarrow;
    int count = 0;
    int i;

    plat_console_cp_ = GetConsoleOutputCP();
    if (plat_console_cp_ && plat_console_cp_ != CP_UTF8 &&
        SetConsoleOutputCP(CP_UTF8))
        atexit(plat_restore_console_);
    pwide = CommandLineToArgvW(GetCommandLineW(), &count);
    if (!pwide)
        return;
    pnarrow = (char **)calloc((size_t)count + 1, sizeof(char *));
    for (i = 0; pnarrow && i < count; i++)
    {
        pnarrow[i] = plat_narrow_(pwide[i]);
        if (!pnarrow[i])
        {
            /* Keep the C runtime's argv rather than a partial one. */
            while (i > 0)
                free(pnarrow[--i]);
            free(pnarrow);
            pnarrow = NULL;
            break;
        }
    }
    LocalFree(pwide);
    if (!pnarrow)
        return;
    *pargc = count;
    *pargv = pnarrow;
}

void plat_catch_interrupt(void)
{
    SetConsoleCtrlHandler(plat_ctrl_handler_, TRUE);
}

int plat_interrupted(void)
{
    return plat_interrupted_ != 0;
}

/* -- files --------------------------------------------------------------- */

FILE *plat_fopen(const char *path, const char *mode)
{
    wchar_t *pwide = plat_wide_path_(path);
    wchar_t wmode[8];
    FILE *pfile;
    int i;

    if (!pwide)
        return NULL;
    for (i = 0; mode[i] && i < 7; i++)
        wmode[i] = (wchar_t)(unsigned char)mode[i];
    wmode[i] = L'\0';
    pfile = _wfopen(pwide, wmode);
    free(pwide);
    return pfile;
}

int plat_remove(const char *path)
{
    wchar_t *pwide = plat_wide_path_(path);
    int ok;

    if (!pwide)
        return -1;
    ok = DeleteFileW(pwide) != 0;
    free(pwide);
    return ok ? 0 : -1;
}

static DWORD plat_attributes_(const char *path)
{
    wchar_t *pwide = plat_wide_path_(path);
    DWORD attrs;

    if (!pwide)
        return INVALID_FILE_ATTRIBUTES;
    attrs = GetFileAttributesW(pwide);
    free(pwide);
    return attrs;
}

int plat_mkdir(const char *path)
{
    wchar_t *pwide = plat_wide_path_(path);
    int made;

    if (!pwide)
        return -1;
    made = CreateDirectoryW(pwide, NULL) != 0;
    free(pwide);
    if (made)
        return 0;
    return plat_is_dir(path) ? 0 : -1;
}

int plat_mkdirs(const char *path)
{
    char *pcopy = _strdup(path);
    char *pscan;
    char saved;
    int result;

    if (!pcopy)
        return -1;
    for (pscan = pcopy; *pscan; pscan++)
    {
        if ((*pscan == '/' || *pscan == '\\') && pscan != pcopy &&
            pscan[-1] != ':')
        {
            saved = *pscan;
            *pscan = '\0';
            plat_mkdir(pcopy);
            *pscan = saved;
        }
    }
    result = plat_mkdir(pcopy);
    free(pcopy);
    return result;
}

/* Deletes a tree given as a wide \\?\ path; does not follow links. */
static int plat_rmtree_wide_(const wchar_t *path)
{
    WIN32_FIND_DATAW found;
    HANDLE search;
    wchar_t *ppattern = plat_wide_join_(path, L"*");
    wchar_t *pchild;
    int result = 0;

    if (!ppattern)
        return -1;
    search = FindFirstFileW(ppattern, &found);
    free(ppattern);
    if (search != INVALID_HANDLE_VALUE)
    {
        do
        {
            if (wcscmp(found.cFileName, L".") == 0 ||
                wcscmp(found.cFileName, L"..") == 0)
                continue;
            pchild = plat_wide_join_(path, found.cFileName);
            if (!pchild)
            {
                result = -1;
                break;
            }
            if (found.dwFileAttributes & FILE_ATTRIBUTE_READONLY)
                SetFileAttributesW(pchild, found.dwFileAttributes &
                                               ~FILE_ATTRIBUTE_READONLY);
            if ((found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) &&
                !(found.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
            {
                if (plat_rmtree_wide_(pchild) != 0)
                    result = -1;
            }
            else if (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
            {
                if (!RemoveDirectoryW(pchild))
                    result = -1;
            }
            else if (!DeleteFileW(pchild))
            {
                result = -1;
            }
            free(pchild);
        } while (FindNextFileW(search, &found));
        FindClose(search);
    }
    if (!RemoveDirectoryW(path))
        result = -1;
    return result;
}

int plat_rmtree(const char *path)
{
    wchar_t *pwide = plat_wide_path_(path);
    DWORD attrs;
    int result;

    if (!pwide)
        return -1;
    attrs = GetFileAttributesW(pwide);
    if (attrs == INVALID_FILE_ATTRIBUTES)
        result = -1;
    else if (!(attrs & FILE_ATTRIBUTE_DIRECTORY))
        result = DeleteFileW(pwide) ? 0 : -1;
    else
        result = plat_rmtree_wide_(pwide);
    free(pwide);
    return result;
}

int plat_list_dir(const char *path, plat_dir_fn fn, void *puser)
{
    WIN32_FIND_DATAW found;
    HANDLE search;
    wchar_t *pwide = plat_wide_path_(path);
    wchar_t *ppattern = pwide ? plat_wide_join_(pwide, L"*") : NULL;
    char *pname;
    int more = 1;

    free(pwide);
    if (!ppattern)
        return -1;
    search = FindFirstFileW(ppattern, &found);
    free(ppattern);
    if (search == INVALID_HANDLE_VALUE)
        return -1;
    do
    {
        if (wcscmp(found.cFileName, L".") == 0 ||
            wcscmp(found.cFileName, L"..") == 0)
            continue;
        pname = plat_narrow_(found.cFileName);
        if (pname)
            more = fn(pname,
                      (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0,
                      puser);
        free(pname);
    } while (more && FindNextFileW(search, &found));
    FindClose(search);
    return 0;
}

int plat_stat(const char *path, plat_stat_info *pinfo)
{
    WIN32_FILE_ATTRIBUTE_DATA data;
    unsigned long long ticks;
    wchar_t *pwide = plat_wide_path_(path);
    BOOL ok;

    if (!pwide)
        return -1;
    ok = GetFileAttributesExW(pwide, GetFileExInfoStandard, &data);
    free(pwide);
    if (!ok)
        return -1;
    pinfo->size = (long long)(((unsigned long long)data.nFileSizeHigh << 32) |
                              data.nFileSizeLow);

    /* FILETIME counts 100 ns ticks since 1601. */
    ticks = ((unsigned long long)data.ftLastWriteTime.dwHighDateTime << 32) |
            data.ftLastWriteTime.dwLowDateTime;
    pinfo->mtime_ns = (long long)(ticks - 116444736000000000ULL) * 100;
    return 0;
}

int plat_replace(const char *from, const char *to)
{
    wchar_t *pfrom = plat_wide_path_(from);
    wchar_t *pto = plat_wide_path_(to);
    int ok = pfrom && pto &&
             MoveFileExW(pfrom, pto, MOVEFILE_REPLACE_EXISTING) != 0;

    free(pfrom);
    free(pto);
    return ok ? 0 : -1;
}

int plat_is_dir(const char *path)
{
    DWORD attrs = plat_attributes_(path);

    return attrs != INVALID_FILE_ATTRIBUTES &&
           (attrs & FILE_ATTRIBUTE_DIRECTORY);
}

int plat_is_file(const char *path)
{
    DWORD attrs = plat_attributes_(path);

    return attrs != INVALID_FILE_ATTRIBUTES &&
           !(attrs & FILE_ATTRIBUTE_DIRECTORY);
}

int plat_is_executable(const char *path)
{
    size_t len = strlen(path);

    return len > 4 && plat_starts_nocase_(path + len - 4, ".exe") &&
           plat_is_file(path);
}

int plat_getcwd(char *out, size_t size)
{
    wchar_t wide[4096];
    DWORD len = GetCurrentDirectoryW(4096, wide);
    char *pnarrow;
    size_t i;

    if (len == 0 || len >= 4096)
        return -1;
    pnarrow = plat_narrow_(wide);
    if (!pnarrow || strlen(pnarrow) >= size)
    {
        free(pnarrow);
        return -1;
    }
    for (i = 0; pnarrow[i]; i++)
        out[i] = pnarrow[i] == '\\' ? '/' : pnarrow[i];
    out[i] = '\0';
    free(pnarrow);
    return 0;
}

int plat_chdir(const char *path)
{
    wchar_t *pwide = plat_widen_(path, -1);
    BOOL ok = pwide && SetCurrentDirectoryW(pwide);

    free(pwide);
    return ok ? 0 : -1;
}

int plat_is_absolute(const char *path)
{
    if (path[0] == '/' || path[0] == '\\')
        return 1;
    return ((path[0] >= 'A' && path[0] <= 'Z') ||
            (path[0] >= 'a' && path[0] <= 'z')) &&
           path[1] == ':' && (path[2] == '/' || path[2] == '\\');
}

int plat_paths_nocase(void)
{
    return 1;
}

/* -- time and machine ---------------------------------------------------- */

double plat_now_ms(void)
{
    static LARGE_INTEGER frequency;
    LARGE_INTEGER now;

    if (frequency.QuadPart == 0)
        QueryPerformanceFrequency(&frequency);
    QueryPerformanceCounter(&now);
    return (double)now.QuadPart * 1000.0 / (double)frequency.QuadPart;
}

double plat_wall_ms(void)
{
    FILETIME file;
    ULARGE_INTEGER ticks;

    /* 100 ns ticks since 1601; 11644473600 s between 1601 and 1970. */
    GetSystemTimeAsFileTime(&file);
    ticks.LowPart = file.dwLowDateTime;
    ticks.HighPart = file.dwHighDateTime;
    return (double)(ticks.QuadPart / 10000ULL) - 11644473600000.0;
}

void plat_sleep_ms(long ms)
{
    Sleep((DWORD)ms);
}

int plat_cpu_count(void)
{
    SYSTEM_INFO info;

    GetSystemInfo(&info);
    return info.dwNumberOfProcessors > 0 ? (int)info.dwNumberOfProcessors
                                         : 1;
}

#endif /* _WIN32 */
