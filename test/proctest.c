#include "proclaunch.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
static void sleep_ms(int ms) {
    Sleep((DWORD)ms);
}
#else
#define _POSIX_C_SOURCE 199309L
#include <time.h>
static void sleep_ms(int ms) {
    struct timespec ts;
    ts.tv_sec = ms / 1000;
    ts.tv_nsec = (ms % 1000) * 1000000L;
    nanosleep(&ts, NULL);
}
#endif

int main(int argc, char *argv[]) {
#ifdef _WIN32
    SetConsoleOutputCP(CP_UTF8);
#endif

    /* Режим ребёнка: стандартная задержка и возврат кода */
    if (argc >= 4 && strcmp(argv[1], "--child") == 0) {
        sleep_ms(atoi(argv[3]));
        return atoi(argv[2]);
    }

    /* Режим ребёнка для Теста 3: проверка передачи сложного аргумента */
    if (argc >= 3 && strcmp(argv[1], "--check-arg") == 0) {
        const char *expected = "hello \"big\" world\\";
        return (strcmp(argv[2], expected) == 0) ? 0 : 1;
    }

    const char *self = argv[0];
    int all_passed = 1;

    /* Тест 1: Фоновый запуск (1 с, код 42) + pl_poll каждые 100 мс */
    {
        const char *args[] = { self, "--child", "42", "1000", NULL };
        pl_process proc;
        int code = -1, iterations = 0, poll_res = 0;

        if (pl_start(args, &proc) == 0) {
            while ((poll_res = pl_poll(&proc, &code)) == 0) {
                iterations++;
                sleep_ms(100);
            }
        }

        if (poll_res == 1 && iterations > 3 && code == 42) {
            printf("[ OK ] Тест 1: фоновый режим (итераций: %d, код: %d)\n", iterations, code);
        } else {
            printf("[FAIL] Тест 1: poll=%d, итераций=%d, код=%d\n", poll_res, iterations, code);
            all_passed = 0;
        }
    }

    /* Тест 2: Ожидание завершения через pl_wait (0.3 с, код 7) */
    {
        const char *args[] = { self, "--child", "7", "300", NULL };
        pl_process proc;
        int code = -1;

        if (pl_start(args, &proc) == 0 && pl_wait(&proc, &code) == 0 && code == 7) {
            printf("[ OK ] Тест 2: pl_wait (код: %d)\n", code);
        } else {
            printf("[FAIL] Тест 2: код=%d\n", code);
            all_passed = 0;
        }
    }

    /* Тест 3: Передача аргумента с пробелами, кавычками и слешем в конце */
    {
        const char *args[] = { self, "--check-arg", "hello \"big\" world\\", NULL };
        pl_process proc;
        int code = -1;

        if (pl_start(args, &proc) == 0 && pl_wait(&proc, &code) == 0 && code == 0) {
            printf("[ OK ] Тест 3: экранирование аргумента\n");
        } else {
            printf("[FAIL] Тест 3: аргумент искажён (код=%d)\n", code);
            all_passed = 0;
        }
    }

    /* Тест 4: Запуск несуществующей программы */
    {
        const char *args[] = { "no_such_program_12345", NULL };
        pl_process proc;

        if (pl_start(args, &proc) == -1) {
            printf("[ OK ] Тест 4: ошибка при запуске несуществующей программы\n");
        } else {
            printf("[FAIL] Тест 4: pl_start не вернула -1\n");
            pl_wait(&proc, NULL);
            all_passed = 0;
        }
    }

    /* Тест 5: Код возврата 300 (обрезание до 8 бит на POSIX vs полный на Windows) */
    {
        const char *args[] = { self, "--child", "300", "10", NULL };
        pl_process proc;
        int code = -1;

#ifdef _WIN32
        int expected_code = 300;
#else
        int expected_code = 44; /* 300 % 256 = 44 */
#endif

        if (pl_start(args, &proc) == 0 && pl_wait(&proc, &code) == 0 && code == expected_code) {
            printf("[ OK ] Тест 5: код возврата 300 -> %d\n", code);
        } else {
            printf("[FAIL] Тест 5: ожидалось %d, получено %d\n", expected_code, code);
            all_passed = 0;
        }
    }

    return all_passed ? 0 : 1;
}
