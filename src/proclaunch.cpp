#include "proclaunch.h"

#ifdef _WIN32

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdlib.h>
#include <string.h>

/*
 * Собирает из argv одну командную строку по правилам Windows:
 *  - аргумент с пробелом/таб/кавычкой берётся в кавычки;
 *  - кавычка внутри экранируется как \" ;
 *  - обратные слеши перед кавычкой (в том числе перед закрывающей) удваиваются;
 *  - пустой аргумент превращается в "".
 * Результат - изменяемый буфер из malloc (CreateProcess может его менять).
 */
static char *build_command_line(const char *const argv[])
{
    /* В худшем случае символ занимает 2 позиции, плюс кавычки и пробел. */
    size_t size = 1;
    for (int i = 0; argv[i] != NULL; i++)
        size += 2 * strlen(argv[i]) + 3;

    char *cmd = (char *)malloc(size);
    if (cmd == NULL)
        return NULL;

    char *p = cmd;
    for (int i = 0; argv[i] != NULL; i++) {
        const char *a = argv[i];

        if (i > 0)
            *p++ = ' ';

        /* Простой аргумент - как есть. */
        if (*a != '\0' && strpbrk(a, " \t\n\v\"") == NULL) {
            size_t len = strlen(a);
            memcpy(p, a, len);
            p += len;
            continue;
        }

        *p++ = '"';
        size_t backslashes = 0;
        for (; *a != '\0'; a++) {
            if (*a == '\\') {
                backslashes++;                    /* пока только считаем */
            } else if (*a == '"') {
                for (size_t k = 0; k < backslashes * 2 + 1; k++)
                    *p++ = '\\';                  /* слеши удвоить + экранировать кавычку */
                *p++ = '"';
                backslashes = 0;
            } else {
                for (size_t k = 0; k < backslashes; k++)
                    *p++ = '\\';                  /* перед обычным символом слеши как есть */
                *p++ = *a;
                backslashes = 0;
            }
        }
        for (size_t k = 0; k < backslashes * 2; k++)
            *p++ = '\\';                          /* слеши перед закрывающей кавычкой удвоить */
        *p++ = '"';
    }
    *p = '\0';
    return cmd;
}

int pl_start(const char *const argv[], pl_process *proc)
{
    if (argv == NULL || argv[0] == NULL || proc == NULL)
        return -1;

    char *cmd = build_command_line(argv);
    if (cmd == NULL)
        return -1;

    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    ZeroMemory(&si, sizeof si);
    si.cb = sizeof si;
    ZeroMemory(&pi, sizeof pi);

    BOOL ok = CreateProcessA(NULL, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi);
    free(cmd);
    if (!ok)
        return -1;                                /* GetLastError() == 2: файл не найден */

    CloseHandle(pi.hThread);                      /* описатель потока не нужен */
    proc->handle = (intptr_t)pi.hProcess;
    proc->pid = (long)pi.dwProcessId;
    return 0;
}

/* Забрать код возврата уже завершившегося процесса и закрыть описатель. */
static int finish(pl_process *proc, int *exit_code)
{
    HANDLE h = (HANDLE)proc->handle;
    DWORD code = 0;

    BOOL ok = GetExitCodeProcess(h, &code);
    CloseHandle(h);
    proc->handle = 0;
    if (!ok)
        return -1;

    *exit_code = (int)code;
    return 0;
}

int pl_wait(pl_process *proc, int *exit_code)
{
    if (proc == NULL || exit_code == NULL || proc->handle == 0)
        return -1;

    if (WaitForSingleObject((HANDLE)proc->handle, INFINITE) != WAIT_OBJECT_0)
        return -1;

    return finish(proc, exit_code);
}

int pl_poll(pl_process *proc, int *exit_code)
{
    if (proc == NULL || exit_code == NULL || proc->handle == 0)
        return -1;

    DWORD r = WaitForSingleObject((HANDLE)proc->handle, 0);
    if (r == WAIT_TIMEOUT)
        return 0;                                 /* ещё работает */
    if (r != WAIT_OBJECT_0)
        return -1;

    return finish(proc, exit_code) == 0 ? 1 : -1;
}

#else /* POSIX */

#include <errno.h>
#include <fcntl.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

/* Перевод статуса waitpid в код возврата. */
static int decode_status(int status)
{
    if (WIFEXITED(status))
        return WEXITSTATUS(status);          /* 0..255 */
    if (WIFSIGNALED(status))
        return 128 + WTERMSIG(status);       /* убит сигналом */
    return -1;
}

/* waitpid с повтором при прерывании сигналом. */
static pid_t wait_pid(pid_t pid, int *status, int options)
{
    pid_t r;
    do {
        r = waitpid(pid, status, options);
    } while (r < 0 && errno == EINTR);
    return r;
}

int pl_start(const char *const argv[], pl_process *proc)
{
    if (argv == NULL || argv[0] == NULL || proc == NULL)
        return -1;

    int fd[2];
    if (pipe(fd) < 0)
        return -1;

    /* Конец для записи закроется сам при успешном exec. */
    if (fcntl(fd[1], F_SETFD, FD_CLOEXEC) < 0) {
        close(fd[0]);
        close(fd[1]);
        return -1;
    }

    pid_t pid = fork();
    if (pid < 0) {                            /* процесс не создан */
        close(fd[0]);
        close(fd[1]);
        return -1;
    }

    if (pid == 0) {                           /* ребёнок */
        close(fd[0]);
        execvp(argv[0], (char *const *)argv); /* при успехе не возвращается */
        int err = errno;                      /* exec не удался: сообщаем родителю */
        ssize_t w = write(fd[1], &err, sizeof err);
        (void)w;
        _exit(127);
    }

    /* родитель */
    close(fd[1]);

    int err = 0;
    ssize_t n;
    do {
        n = read(fd[0], &err, sizeof err);
    } while (n < 0 && errno == EINTR);
    close(fd[0]);

    if (n > 0) {                              /* пришёл errno: exec не удался */
        int status;
        wait_pid(pid, &status, 0);            /* убираем неудавшегося ребёнка, чтобы не было зомби */
        return -1;
    }

    proc->handle = 0;
    proc->pid = (long)pid;
    return 0;
}

int pl_wait(pl_process *proc, int *exit_code)
{
    if (proc == NULL || exit_code == NULL)
        return -1;

    int status;
    if (wait_pid((pid_t)proc->pid, &status, 0) < 0)
        return -1;

    *exit_code = decode_status(status);
    return 0;
}

int pl_poll(pl_process *proc, int *exit_code)
{
    if (proc == NULL || exit_code == NULL)
        return -1;

    int status;
    pid_t r = wait_pid((pid_t)proc->pid, &status, WNOHANG);
    if (r < 0)
        return -1;
    if (r == 0)
        return 0;                             /* ещё работает */

    *exit_code = decode_status(status);
    return 1;
}

#endif
