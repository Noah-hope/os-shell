/* 主程序只控制输入来源、交互提示和每行命令的生命周期。 */
#define _POSIX_C_SOURCE 200809L
#include "myshell.h"

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* 命令文件和标准输入是两个不同的流。外部程序可以读取自己的
 * stdin，但不应继承用于读取后续命令的文件描述符。 */
static FILE *open_batch(const char *path)
{
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        perror(path);
        return NULL;
    }
    FILE *file = fdopen(fd, "r");
    if (!file) {
        perror("fdopen");
        close(fd);
    }
    return file;
}

static int run_loop(FILE *source)
{
    const bool interactive = (source == stdin && isatty(STDIN_FILENO));
    char *line = NULL;
    size_t capacity = 0;
    bool quit = false;
    int status = 0;

    while (!quit) {
        if (interactive) {
            printf("myshell:%s$ ", getenv("PWD"));
            if (fflush(stdout) == EOF) {
                perror("prompt");
                status = 1;
                break;
            }
        }

        /* getline 自动增大缓冲区，也能接受最后一行没有换行的文件。 */
        ssize_t length = getline(&line, &capacity, source);
        if (length < 0) {
            if (ferror(source) || !feof(source)) {
                perror("getline");
                status = 1;
            } else if (interactive) {
                putchar('\n');
            }
            break;
        }
        if (memchr(line, '\0', (size_t)length)) {
            fprintf(stderr, "myshell: unexpected NUL byte\n");
            status = 2;
            continue;
        }

        Command cmd = {0};
        if (!parse_command(line, &cmd)) {
            status = 2;
        } else if (cmd.argc > 0) {
            status = execute_command(&cmd, &quit);
        }
        free(cmd.argv);
    }
    free(line);
    return status;
}

int main(int argc, char **argv)
{
    if (argc > 2) {
        fprintf(stderr, "usage: %s [batchfile]\n", argv[0]);
        return 2;
    }
    /* stdin 可能与子进程共用。关闭预读，避免吃掉下一个程序的输入。 */
    if (setvbuf(stdin, NULL, _IONBF, 0) != 0 || init_shell() != 0)
        return 1;

    FILE *source = argc == 2 ? open_batch(argv[1]) : stdin;
    if (!source)
        return 1;
    int status = run_loop(source);
    if (source != stdin && fclose(source) != 0) {
        perror("batchfile");
        return 1;
    }
    return status;
}
