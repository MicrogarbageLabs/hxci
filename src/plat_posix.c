/* plat_posix.c - plat.h for Linux, macOS, the BSDs and Cygwin. */
#if !defined(_WIN32)

#define _POSIX_C_SOURCE 200809L
#define _DEFAULT_SOURCE
#define _DARWIN_C_SOURCE

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "plat.h"

extern char **environ;

/* -- threads ------------------------------------------------------------- */

struct plat_thread
{
    pthread_t thread;
    void (*fn)(void *);
    void *arg;
};

struct plat_mutex
{
    pthread_mutex_t mutex;
};

struct plat_cond
{
    pthread_cond_t cond;
};

static void *plat_thread_main_(void *param)
{
    plat_thread *pworker = (plat_thread *)param;

    pworker->fn(pworker->arg);
    return NULL;
}

plat_thread *plat_thread_start(void (*fn)(void *), void *parg)
{
    plat_thread *pworker = (plat_thread *)calloc(1, sizeof *pworker);

    if (!pworker)
        return NULL;
    pworker->fn = fn;
    pworker->arg = parg;
    if (pthread_create(&pworker->thread, NULL, plat_thread_main_, pworker))
    {
        free(pworker);
        return NULL;
    }
    return pworker;
}

void plat_thread_join(plat_thread *pworker)
{
    pthread_join(pworker->thread, NULL);
    free(pworker);
}

plat_mutex *plat_mutex_new(void)
{
    plat_mutex *pmutex = (plat_mutex *)calloc(1, sizeof *pmutex);

    if (pmutex && pthread_mutex_init(&pmutex->mutex, NULL))
    {
        free(pmutex);
        return NULL;
    }
    return pmutex;
}

void plat_mutex_lock(plat_mutex *pmutex)
{
    pthread_mutex_lock(&pmutex->mutex);
}

void plat_mutex_unlock(plat_mutex *pmutex)
{
    pthread_mutex_unlock(&pmutex->mutex);
}

void plat_mutex_free(plat_mutex *pmutex)
{
    pthread_mutex_destroy(&pmutex->mutex);
    free(pmutex);
}

plat_cond *plat_cond_new(void)
{
    plat_cond *pcond = (plat_cond *)calloc(1, sizeof *pcond);

    if (pcond && pthread_cond_init(&pcond->cond, NULL))
    {
        free(pcond);
        return NULL;
    }
    return pcond;
}

void plat_cond_wait(plat_cond *pcond, plat_mutex *pmutex)
{
    pthread_cond_wait(&pcond->cond, &pmutex->mutex);
}

void plat_cond_broadcast(plat_cond *pcond)
{
    pthread_cond_broadcast(&pcond->cond);
}

void plat_cond_free(plat_cond *pcond)
{
    pthread_cond_destroy(&pcond->cond);
    free(pcond);
}

/* -- processes ----------------------------------------------------------- */

struct plat_proc
{
    pid_t pid;
    int group;
    int reaped;
    plat_exit exit;
};

static volatile sig_atomic_t plat_interrupted_;

static int plat_same_name_(const char *pleft, const char *pright)
{
    while (*pleft && *pleft != '=' && *pleft == *pright)
    {
        pleft++;
        pright++;
    }
    return (*pleft == '=' || *pleft == '\0') &&
           (*pright == '=' || *pright == '\0');
}

/* The inherited environment minus stripped/overridden names, plus ours. */
static char **plat_env_build_(const plat_spawn_opts *popts)
{
    char **penv;
    size_t count = 0;
    size_t used = 0;
    size_t i;
    size_t k;
    size_t strip = popts->env_strip ? strlen(popts->env_strip) : 0;
    int keep;

    for (i = 0; environ && environ[i]; i++)
        count++;
    for (i = 0; popts->env && popts->env[i]; i++)
        count++;
    penv = (char **)calloc(count + 1, sizeof(char *));
    if (!penv)
        return NULL;
    for (i = 0; environ && environ[i]; i++)
    {
        keep = !(strip && strncmp(environ[i], popts->env_strip, strip) == 0);
        for (k = 0; keep && popts->env && popts->env[k]; k++)
        {
            if (plat_same_name_(environ[i], popts->env[k]))
                keep = 0;
        }
        if (keep)
            penv[used++] = environ[i];
    }
    for (i = 0; popts->env && popts->env[i]; i++)
        penv[used++] = (char *)popts->env[i];
    return penv;
}

plat_proc *plat_spawn(const plat_spawn_opts *popts, char *err,
                      size_t errsize)
{
    posix_spawn_file_actions_t actions;
    posix_spawnattr_t attrs;
    sigset_t mask;
    plat_proc *pproc;
    char **penv;
    pid_t pid = 0;
    short flags = POSIX_SPAWN_SETSIGMASK;
    int redirect = popts->out_path && popts->err_path;
    int rc;

    penv = plat_env_build_(popts);
    pproc = (plat_proc *)calloc(1, sizeof *pproc);
    if (!penv || !pproc)
    {
        free(penv);
        free(pproc);
        snprintf(err, errsize, "out of memory");
        return NULL;
    }
    posix_spawn_file_actions_init(&actions);
    posix_spawnattr_init(&attrs);
    if (redirect)
    {
        posix_spawn_file_actions_addopen(&actions, 0, "/dev/null", O_RDONLY,
                                         0);
        posix_spawn_file_actions_addopen(&actions, 1, popts->out_path,
                                         O_WRONLY | O_CREAT | O_TRUNC, 0666);
        if (strcmp(popts->out_path, popts->err_path) == 0)
            posix_spawn_file_actions_adddup2(&actions, 1, 2);
        else
            posix_spawn_file_actions_addopen(&actions, 2, popts->err_path,
                                             O_WRONLY | O_CREAT | O_TRUNC,
                                             0666);

        /* Its own process group, so plat_kill reaches the whole tree. */
        posix_spawnattr_setpgroup(&attrs, 0);
        flags |= POSIX_SPAWN_SETPGROUP;
    }
    sigemptyset(&mask);
    posix_spawnattr_setsigmask(&attrs, &mask);
    posix_spawnattr_setflags(&attrs, flags);
    rc = posix_spawnp(&pid, popts->argv[0], &actions, &attrs,
                      (char *const *)popts->argv, penv);
    posix_spawn_file_actions_destroy(&actions);
    posix_spawnattr_destroy(&attrs);
    free(penv);
    if (rc != 0)
    {
        free(pproc);
        snprintf(err, errsize, "cannot start %s: %s", popts->argv[0],
                 strerror(rc));
        return NULL;
    }
    pproc->pid = pid;
    pproc->group = redirect;
    return pproc;
}

int plat_wait(plat_proc *pproc, long timeout_ms, plat_exit *pexit)
{
    double deadline = plat_now_ms() + (double)timeout_ms;
    int status = 0;
    pid_t done;

    if (pproc->reaped)
    {
        *pexit = pproc->exit;
        return 1;
    }
    memset(pexit, 0, sizeof *pexit);
    for (;;)
    {
        done = waitpid(pproc->pid, &status, timeout_ms < 0 ? 0 : WNOHANG);
        if (done == pproc->pid)
            break;
        if (done < 0 && errno != EINTR)
        {
            pexit->code = 255;
            pproc->reaped = 1;
            pproc->exit = *pexit;
            return 1;
        }
        if (timeout_ms >= 0)
        {
            if (plat_interrupted_ || plat_now_ms() >= deadline)
                return 0;
            plat_sleep_ms(5);
        }
    }
    if (WIFSIGNALED(status))
    {
        pexit->signaled = 1;
        pexit->signal = WTERMSIG(status);
    }
    else if (WIFEXITED(status))
    {
        pexit->code = (unsigned long)WEXITSTATUS(status);
    }
    pproc->reaped = 1;
    pproc->exit = *pexit;
    return 1;
}

void plat_kill(plat_proc *pproc)
{
    if (pproc->reaped)
        return;
    if (pproc->group)
        kill(-pproc->pid, SIGKILL);
    kill(pproc->pid, SIGKILL);
}

void plat_proc_free(plat_proc *pproc)
{
    free(pproc);
}

void plat_exit_text(const plat_exit *pexit, char *out, size_t size)
{
    if (pexit->signaled)
        snprintf(out, size, "signal %d", pexit->signal);
    else
        snprintf(out, size, "exit %lu", pexit->code);
}

long plat_pid(void)
{
    return (long)getpid();
}

int plat_pid_alive(long pid)
{
    if (pid <= 0)
        return 0;
    return kill((pid_t)pid, 0) == 0 || errno == EPERM;
}

static void plat_on_signal_(int sig)
{
    (void)sig;
    plat_interrupted_ = 1;
}

void plat_utf8_args(int *pargc, char ***pargv)
{
    (void)pargc;
    (void)pargv;
}

void plat_catch_interrupt(void)
{
    struct sigaction action;

    memset(&action, 0, sizeof action);
    action.sa_handler = plat_on_signal_;
    sigemptyset(&action.sa_mask);
    sigaction(SIGINT, &action, NULL);
    sigaction(SIGTERM, &action, NULL);
}

int plat_interrupted(void)
{
    return plat_interrupted_ != 0;
}

/* -- files --------------------------------------------------------------- */

int plat_mkdir(const char *path)
{
    if (mkdir(path, 0777) == 0)
        return 0;
    return plat_is_dir(path) ? 0 : -1;
}

int plat_mkdirs(const char *path)
{
    char *pcopy = strdup(path);
    char *pscan;
    int result;

    if (!pcopy)
        return -1;
    for (pscan = pcopy + 1; *pscan; pscan++)
    {
        if (*pscan == '/')
        {
            *pscan = '\0';
            plat_mkdir(pcopy);
            *pscan = '/';
        }
    }
    result = plat_mkdir(pcopy);
    free(pcopy);
    return result;
}

int plat_rmtree(const char *path)
{
    struct stat info;
    struct dirent *pentry;
    DIR *pdir;
    char *pchild;
    size_t size;
    int result = 0;

    if (lstat(path, &info) != 0)
        return -1;
    if (!S_ISDIR(info.st_mode))
        return unlink(path) == 0 ? 0 : -1;
    pdir = opendir(path);
    if (!pdir)
        return -1;
    while ((pentry = readdir(pdir)) != NULL)
    {
        if (strcmp(pentry->d_name, ".") == 0 ||
            strcmp(pentry->d_name, "..") == 0)
            continue;
        size = strlen(path) + strlen(pentry->d_name) + 2;
        pchild = (char *)malloc(size);
        if (!pchild)
        {
            result = -1;
            break;
        }
        snprintf(pchild, size, "%s/%s", path, pentry->d_name);
        if (plat_rmtree(pchild) != 0)
            result = -1;
        free(pchild);
    }
    closedir(pdir);
    if (rmdir(path) != 0)
        result = -1;
    return result;
}

int plat_list_dir(const char *path, plat_dir_fn fn, void *puser)
{
    struct dirent *pentry;
    DIR *pdir = opendir(path);
    char *pchild;
    size_t size;
    int is_dir;

    if (!pdir)
        return -1;
    while ((pentry = readdir(pdir)) != NULL)
    {
        if (strcmp(pentry->d_name, ".") == 0 ||
            strcmp(pentry->d_name, "..") == 0)
            continue;
        size = strlen(path) + strlen(pentry->d_name) + 2;
        pchild = (char *)malloc(size);
        if (!pchild)
            break;
        snprintf(pchild, size, "%s/%s", path, pentry->d_name);
        is_dir = plat_is_dir(pchild);
        free(pchild);
        if (!fn(pentry->d_name, is_dir, puser))
            break;
    }
    closedir(pdir);
    return 0;
}

FILE *plat_fopen(const char *path, const char *mode)
{
    return fopen(path, mode);
}

int plat_remove(const char *path)
{
    return remove(path) == 0 ? 0 : -1;
}

int plat_stat(const char *path, plat_stat_info *pinfo)
{
    struct stat info;

    if (stat(path, &info) != 0)
        return -1;
    pinfo->size = (long long)info.st_size;
#if defined(__APPLE__)
    pinfo->mtime_ns = (long long)info.st_mtimespec.tv_sec * 1000000000LL +
                      info.st_mtimespec.tv_nsec;
#else
    pinfo->mtime_ns = (long long)info.st_mtim.tv_sec * 1000000000LL +
                      info.st_mtim.tv_nsec;
#endif
    return 0;
}

int plat_replace(const char *from, const char *to)
{
    return rename(from, to) == 0 ? 0 : -1;
}

int plat_is_dir(const char *path)
{
    struct stat info;

    return stat(path, &info) == 0 && S_ISDIR(info.st_mode);
}

int plat_is_file(const char *path)
{
    struct stat info;

    return stat(path, &info) == 0 && S_ISREG(info.st_mode);
}

int plat_is_executable(const char *path)
{
    return plat_is_file(path) && access(path, X_OK) == 0;
}

int plat_getcwd(char *out, size_t size)
{
    return getcwd(out, size) ? 0 : -1;
}

int plat_chdir(const char *path)
{
    return chdir(path);
}

int plat_is_absolute(const char *path)
{
    return path[0] == '/';
}

int plat_paths_nocase(void)
{
#if defined(__APPLE__) || defined(__CYGWIN__)
    return 1;
#else
    return 0;
#endif
}

/* -- time and machine ---------------------------------------------------- */

double plat_now_ms(void)
{
    struct timespec now;

    clock_gettime(CLOCK_MONOTONIC, &now);
    return (double)now.tv_sec * 1000.0 + (double)now.tv_nsec / 1e6;
}

double plat_wall_ms(void)
{
    struct timespec now;

    clock_gettime(CLOCK_REALTIME, &now);
    return (double)now.tv_sec * 1000.0 + (double)now.tv_nsec / 1e6;
}

void plat_sleep_ms(long ms)
{
    struct timespec span;

    span.tv_sec = ms / 1000;
    span.tv_nsec = (ms % 1000) * 1000000L;
    while (nanosleep(&span, &span) != 0 && errno == EINTR)
        ;
}

int plat_cpu_count(void)
{
#if defined(_SC_NPROCESSORS_ONLN)
    long count = sysconf(_SC_NPROCESSORS_ONLN);

    return count > 0 ? (int)count : 1;
#else
    return 1;
#endif
}

#endif /* !_WIN32 */
