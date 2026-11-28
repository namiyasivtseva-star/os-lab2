#include "proclaunch.h"
#include <stddef.h>

#ifdef _WIN32

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdlib.h>
#include <string.h>

/* Склейка argv в командную строку строго по правилам экранирования Windows */
static char *build_cmdline(const char *const argv[]) {
    size_t total_len = 0;
    for (size_t i = 0; argv[i] != NULL; ++i) {
        total_len += strlen(argv[i]) * 2 + 4;
    }

    char *cmd = (char *)malloc(total_len + 1);
    if (!cmd) return NULL;

    char *p = cmd;
    for (size_t i = 0; argv[i] != NULL; ++i) {
        if (i > 0) *p++ = ' ';

        const char *arg = argv[i];
        int need_quotes = (arg[0] == '\0' || strpbrk(arg, " \t\n\v\"") != NULL);

        if (!need_quotes) {
            size_t len = strlen(arg);
            memcpy(p, arg, len);
            p += len;
        } else {
            *p++ = '"';
            const char *s = arg;
            while (*s) {
                size_t backslashes = 0;
                while (*s == '\\') {
                    backslashes++;
                    s++;
                }

                if (*s == '\0') {
                    /* Слеши в самом конце перед закрывающей кавычкой — удваиваем */
                    for (size_t k = 0; k < backslashes * 2; ++k) *p++ = '\\';
                    break;
                } else if (*s == '"') {
                    /* Слеши перед внутренней кавычкой — удваиваем + экранируем кавычку */
                    for (size_t k = 0; k < backslashes * 2 + 1; ++k) *p++ = '\\';
                    *p++ = '"';
                    s++;
                } else {
                    /* Обычные слеши перед другими символами — оставляем как есть */
                    for (size_t k = 0; k < backslashes; ++k) *p++ = '\\';
                    *p++ = *s++;
                }
            }
            *p++ = '"';
        }
    }
    *p = '\0';
    return cmd;
}

int pl_start(const char *const argv[], pl_process *proc) {
    if (!argv || !argv[0] || !proc) return -1;

    char *cmdline = build_cmdline(argv);
    if (!cmdline) return -1;

    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    ZeroMemory(&si, sizeof si);
    si.cb = sizeof si;
    ZeroMemory(&pi, sizeof pi);

    BOOL ok = CreateProcessA(
        NULL,
        cmdline,
        NULL,
        NULL,
        FALSE,
        0,
        NULL,
        NULL,
        &si,
        &pi
    );

    free(cmdline);

    if (!ok) return -1;

    CloseHandle(pi.hThread);
    proc->handle = (intptr_t)pi.hProcess;
    proc->pid = (long)pi.dwProcessId;
    return 0;
}

int pl_wait(pl_process *proc, int *exit_code) {
    if (!proc || proc->handle == 0) return -1;

    HANDLE h = (HANDLE)proc->handle;
    if (WaitForSingleObject(h, INFINITE) == WAIT_FAILED) {
        return -1;
    }

    DWORD code = 0;
    if (!GetExitCodeProcess(h, &code)) {
        CloseHandle(h);
        proc->handle = 0;
        return -1;
    }

    CloseHandle(h);
    proc->handle = 0;
    if (exit_code) *exit_code = (int)code;
    return 0;
}

int pl_poll(pl_process *proc, int *exit_code) {
    if (!proc || proc->handle == 0) return -1;

    HANDLE h = (HANDLE)proc->handle;
    DWORD res = WaitForSingleObject(h, 0);

    if (res == WAIT_TIMEOUT) {
        return 0; /* Ещё работает */
    }
    if (res == WAIT_OBJECT_0) {
        DWORD code = 0;
        if (!GetExitCodeProcess(h, &code)) {
            CloseHandle(h);
            proc->handle = 0;
            return -1;
        }
        CloseHandle(h);
        proc->handle = 0;
        if (exit_code) *exit_code = (int)code;
        return 1; /* Завершился */
    }

    return -1;
}

#else /* POSIX (Linux / macOS) */

#include <unistd.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <fcntl.h>
#include <errno.h>

int pl_start(const char *const argv[], pl_process *proc) {
    if (!argv || !argv[0] || !proc) return -1;

    int pipefd[2];
    if (pipe(pipefd) < 0) return -1;

    if (fcntl(pipefd[0], F_SETFD, FD_CLOEXEC) < 0 ||
        fcntl(pipefd[1], F_SETFD, FD_CLOEXEC) < 0) {
        close(pipefd[0]);
        close(pipefd[1]);
        return -1;
    }

    pid_t pid = fork();
    if (pid < 0) {
        close(pipefd[0]);
        close(pipefd[1]);
        return -1;
    }

    if (pid == 0) {
        close(pipefd[0]);
        execvp(argv[0], (char *const *)argv);

        int err = errno;
        (void)write(pipefd[1], &err, sizeof(err));
        close(pipefd[1]);
        _exit(127);
    }

    close(pipefd[1]);

    int child_err = 0;
    ssize_t n;
    while ((n = read(pipefd[0], &child_err, sizeof(child_err))) < 0 && errno == EINTR) {}
    close(pipefd[0]);

    if (n > 0) {
        while (waitpid(pid, NULL, 0) < 0 && errno == EINTR) {}
        errno = child_err;
        return -1;
    }

    proc->handle = 0;
    proc->pid = (long)pid;
    return 0;
}

static int parse_status(int status) {
    if (WIFEXITED(status))   return WEXITSTATUS(status);
    if (WIFSIGNALED(status)) return 128 + WTERMSIG(status);
    return -1;
}

int pl_wait(pl_process *proc, int *exit_code) {
    if (!proc || proc->pid <= 0) return -1;

    int status = 0;
    pid_t res;
    while ((res = waitpid((pid_t)proc->pid, &status, 0)) < 0) {
        if (errno != EINTR) return -1;
    }

    proc->pid = 0;
    if (exit_code) *exit_code = parse_status(status);
    return 0;
}

int pl_poll(pl_process *proc, int *exit_code) {
    if (!proc || proc->pid <= 0) return -1;

    int status = 0;
    pid_t res;
    while ((res = waitpid((pid_t)proc->pid, &status, WNOHANG)) < 0) {
        if (errno != EINTR) return -1;
    }

    if (res == 0) {
        return 0; /* Ещё работает */
    }

    proc->pid = 0;
    if (exit_code) *exit_code = parse_status(status);
    return 1; /* Завершился */
}

#endif
