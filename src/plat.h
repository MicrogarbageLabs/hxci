/*
 * plat.h - the only place hxci touches the operating system directly.
 * plat_win32.c implements it on Windows, plat_posix.c everywhere else.
 * Paths use '/' as separator on every platform. Text is UTF-8: on Windows
 * plat converts to and from the wide APIs (a path that is not valid UTF-8
 * is read in the ANSI code page instead).
 */
#ifndef HXCI_PLAT_H
#define HXCI_PLAT_H

#include <stddef.h>

/* -- threads ------------------------------------------------------------- */

typedef struct plat_thread plat_thread;
typedef struct plat_mutex plat_mutex;
typedef struct plat_cond plat_cond;

/* NULL if the thread could not be started. */
plat_thread *plat_thread_start(void (*fn)(void *), void *parg);
void plat_thread_join(plat_thread *pworker);

plat_mutex *plat_mutex_new(void);
void plat_mutex_lock(plat_mutex *pmutex);
void plat_mutex_unlock(plat_mutex *pmutex);
void plat_mutex_free(plat_mutex *pmutex);

plat_cond *plat_cond_new(void);
void plat_cond_wait(plat_cond *pcond, plat_mutex *pmutex);
void plat_cond_broadcast(plat_cond *pcond);
void plat_cond_free(plat_cond *pcond);

/* -- processes ----------------------------------------------------------- */

typedef struct plat_proc plat_proc;

typedef struct plat_spawn_opts
{
    /* argv[0] is the program: a path, or a bare name looked up in PATH. */
    const char *const *argv;

    /* "NAME=value" entries to set in the child; NULL-terminated or NULL. */
    const char *const *env;

    /* Inherited variables whose names start with this are dropped. */
    const char *env_strip;

    /*
     * Both NULL: the child shares this process's console. Both set: stdout
     * and stderr go to these files (the same file if the strings match)
     * and stdin reads nothing. The child gets its own process group so the
     * whole tree can be killed.
     */
    const char *out_path;
    const char *err_path;
} plat_spawn_opts;

typedef struct plat_exit
{
    /* Nonzero when killed by a signal (POSIX). */
    int signaled;
    int signal;

    /* Exit status; on Windows a crash shows up as an NTSTATUS code. */
    unsigned long code;
} plat_exit;

/* NULL on failure, with a reason in err. */
plat_proc *plat_spawn(const plat_spawn_opts *popts, char *err,
                      size_t errsize);

/*
 * Waits up to timeout_ms. Returns 1 when the process ended, 0 on timeout or
 * when plat_interrupted() became true. A negative timeout waits until the
 * process ends, interrupted or not (use it to reap after plat_kill).
 */
int plat_wait(plat_proc *pproc, long timeout_ms, plat_exit *pexit);

/* Kills the process and everything it started. */
void plat_kill(plat_proc *pproc);
void plat_proc_free(plat_proc *pproc);

/* "exit 3", "signal 11", "exception 0xc0000005". */
void plat_exit_text(const plat_exit *pexit, char *out, size_t size);

long plat_pid(void);
int plat_pid_alive(long pid);

/*
 * Call first in main. On Windows: replaces argv with the UTF-8 command
 * line and sets the console to UTF-8 until exit. Elsewhere: nothing.
 */
void plat_utf8_args(int *pargc, char ***pargv);

/* Ctrl+C / SIGINT / SIGTERM set a flag instead of ending hxci. */
void plat_catch_interrupt(void);
int plat_interrupted(void);

/* -- files --------------------------------------------------------------- */

/*
 * On Windows every path below may be longer than 260 characters: it is
 * made absolute and given the \\?\ prefix for the wide (W) file APIs.
 * Paths are in the ANSI code page, as argv and the rest of hxci are.
 */

/* fopen and remove that take such paths. */
#include <stdio.h>
FILE *plat_fopen(const char *path, const char *mode);
int plat_remove(const char *path);

/* 0 when the directory exists afterwards. */
int plat_mkdir(const char *path);
int plat_mkdirs(const char *path);

/* Deletes a directory tree; does not follow links. 0 on success. */
int plat_rmtree(const char *path);

/* Calls fn for each entry except . and ..; stops early if fn returns 0. */
typedef int (*plat_dir_fn)(const char *name, int is_dir, void *puser);
int plat_list_dir(const char *path, plat_dir_fn fn, void *puser);

typedef struct plat_stat_info
{
    long long size;

    /* Last write, nanoseconds since 1970 (as fine as the system keeps). */
    long long mtime_ns;
} plat_stat_info;

/* Size and modification time of a file. 0 on success. */
int plat_stat(const char *path, plat_stat_info *pinfo);

/* Renames from to to, replacing to if it exists. 0 on success. */
int plat_replace(const char *from, const char *to);

int plat_is_dir(const char *path);
int plat_is_file(const char *path);

/* A regular file this process may run (Windows: ends in .exe). */
int plat_is_executable(const char *path);

int plat_getcwd(char *out, size_t size);
int plat_chdir(const char *path);
int plat_is_absolute(const char *path);
int plat_paths_nocase(void);

/* -- time and machine ---------------------------------------------------- */

/* Monotonic milliseconds, for durations. */
double plat_now_ms(void);

/* Milliseconds since 1970 UTC, for names. */
double plat_wall_ms(void);

void plat_sleep_ms(long ms);
int plat_cpu_count(void);

#endif
