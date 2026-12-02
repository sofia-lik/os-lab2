#include "proclaunch.h"

#ifdef _WIN32

/* Windows-часть добавим на следующем шаге. */

int pl_start(const char *const argv[], pl_process *proc)
{
    (void)argv; (void)proc;
    return -1;
}

int pl_wait(pl_process *proc, int *exit_code)
{
    (void)proc; (void)exit_code;
    return -1;
}

int pl_poll(pl_process *proc, int *exit_code)
{
    (void)proc; (void)exit_code;
    return -1;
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
