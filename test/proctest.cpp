#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "proclaunch.h"

#ifdef _WIN32
#include <windows.h>
static void sleep_ms(int ms)
{
    Sleep((DWORD)ms);
}
#else
#include <time.h>
static void sleep_ms(int ms)
{
    struct timespec ts;
    ts.tv_sec = ms / 1000;
    ts.tv_nsec = (long)(ms % 1000) * 1000000L;
    nanosleep(&ts, NULL);
}
#endif

/* Аргумент из теста 3: hello "big" world\ */
static const char *const TRICKY = "hello \"big\" world\\";

static const char *g_self = NULL;
static int g_failed = 0;

static void report(bool ok, const char *name)
{
    std::printf("[%s] %s\n", ok ? " OK " : "FAIL", name);
    if (!ok)
        g_failed++;
}

/* Запуск себя в режиме ребёнка: поработать ms миллисекунд и вернуть code. */
static int start_child(const char *code, const char *ms, pl_process *p)
{
    const char *const args[] = { g_self, "--child", code, ms, NULL };
    return pl_start(args, p);
}

/* Тест 1: запуск фоновый, родитель работает, пока работает ребёнок. */
static void test_background()
{
    pl_process p;
    int code = -1;

    if (start_child("42", "1000", &p) != 0) {
        report(false, "1. запуск в фоне: pl_start вернула ошибку");
        return;
    }

    int iterations = 0;
    int state;
    while ((state = pl_poll(&p, &code)) == 0) {
        iterations++;
        sleep_ms(100);
    }

    char name[128];
    std::snprintf(name, sizeof name,
                  "1. запуск в фоне: итераций %d (нужно > 3), код %d (нужен 42)",
                  iterations, code);
    report(state == 1 && iterations > 3 && code == 42, name);
}

/* Тест 2: pl_wait возвращает код ребёнка. */
static void test_wait()
{
    pl_process p;
    int code = -1;

    if (start_child("7", "300", &p) != 0) {
        report(false, "2. pl_wait: pl_start вернула ошибку");
        return;
    }

    int r = pl_wait(&p, &code);

    char name[128];
    std::snprintf(name, sizeof name, "2. pl_wait: код %d (нужен 7)", code);
    report(r == 0 && code == 7, name);
}

/* Тест 3: аргумент с пробелами и кавычками доходит без искажений. */
static void test_arguments()
{
    pl_process p;
    int code = -1;
    const char *const args[] = { g_self, "--expect", TRICKY, NULL };

    if (pl_start(args, &p) != 0) {
        report(false, "3. аргументы: pl_start вернула ошибку");
        return;
    }

    int r = pl_wait(&p, &code);
    report(r == 0 && code == 0, "3. аргумент с пробелами и кавычками передан без искажений");
}

/* Тест 4: несуществующая программа - ошибка запуска. */
static void test_missing_program()
{
    pl_process p;
    const char *const args[] = { "no_such_program_12345", NULL };

    int r = pl_start(args, &p);
    report(r == -1, "4. несуществующая программа: pl_start вернула -1");
}

/* Тест 5: код возврата 300. */
static void test_big_code()
{
    pl_process p;
    int code = -1;

    if (start_child("300", "0", &p) != 0) {
        report(false, "5. код 300: pl_start вернула ошибку");
        return;
    }

    int r = pl_wait(&p, &code);

#ifdef _WIN32
    const int expected = 300;                 /* Windows: код 32-битный */
#else
    const int expected = 44;                  /* Linux: код 8-битный, 300 % 256 */
#endif

    char name[128];
    std::snprintf(name, sizeof name, "5. код 300: получен %d (нужен %d)", code, expected);
    report(r == 0 && code == expected, name);
}

int main(int argc, char *argv[])
{
    /* Режим ребёнка: поработать N мс и вернуть заданный код. */
    if (argc >= 4 && std::strcmp(argv[1], "--child") == 0) {
        sleep_ms(std::atoi(argv[3]));
        return std::atoi(argv[2]);
    }

    /* Режим проверки аргумента: 0, если аргумент совпал с ожидаемым. */
    if (argc >= 3 && std::strcmp(argv[1], "--expect") == 0)
        return std::strcmp(argv[2], TRICKY) == 0 ? 0 : 1;

#ifdef _WIN32
    SetConsoleOutputCP(CP_UTF8);
#endif

    g_self = argv[0];

    test_background();
    test_wait();
    test_arguments();
    test_missing_program();
    test_big_code();

    std::printf("%s\n", g_failed == 0 ? "Все тесты пройдены" : "Есть непройденные тесты");
    return g_failed == 0 ? 0 : 1;
}
