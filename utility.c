#define _GNU_SOURCE
#include "myshell.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

/* Linux 的 /proc/self/exe 指向当前可执行文件，不受 argv[0] 是相对
 * 路径、符号链接还是经 PATH 查找的短名称影响。setenv 会复制值。 */
int init_shell(void)
{
    char *exe = realpath("/proc/self/exe", NULL);
    if (!exe) {
        perror("/proc/self/exe");
        return 1;
    }
    char *cwd = getcwd(NULL, 0);
    int failed = !cwd || setenv("shell", exe, 1) || setenv("PWD", cwd, 1);
    if (failed)
        perror("shell environment");
    free(cwd);
    free(exe);
    return failed;
}

bool parse_command(char *line, Command *cmd)
{
    /* 每两个单词之间至少一个空白，预留最后一个 NULL 给 execvp。
     * strtok_r 原地插入 NUL，连续空格、制表符和 CRLF 均可处理。 */
    cmd->argv = calloc(strlen(line) / 2 + 2, sizeof(*cmd->argv));
    if (!cmd->argv) {
        perror("calloc");
        return false;
    }
    const char *delim = " \t\r\n";
    char *save = NULL;
    for (char *word = strtok_r(line, delim, &save); word;
         word = strtok_r(NULL, delim, &save)) {
        cmd->argv[cmd->argc++] = word;
    }
    return true;
}

/* 在父进程内切换目录。如果新路径无法取得或者更新 PWD 失败，
 * 通过保存的目录描述符回退，不能让提示符与工作目录不一致。 */
static int change_directory(const Command *cmd)
{
    if (cmd->argc == 1)
        return puts(getenv("PWD")) == EOF;
    if (cmd->argc != 2) {
        fprintf(stderr, "usage: cd [directory]\n");
        return 2;
    }

    int old = open(".", O_PATH | O_DIRECTORY | O_CLOEXEC);
    if (old < 0) {
        perror("cd");
        return 1;
    }
    int status = 0;
    if (chdir(cmd->argv[1]) < 0) {
        perror(cmd->argv[1]);
        status = 1;
    } else {
        char *path = getcwd(NULL, 0);
        if (!path || setenv("PWD", path, 1) < 0) {
            perror("cd: PWD");
            if (fchdir(old) < 0)
                perror("cd: restore");
            status = 1;
        }
        free(path);
    }
    close(old);
    return status;
}

static int list_directory(const char *path)
{
    struct dirent **items;
    int count = scandir(path, &items, NULL, alphasort);
    if (count < 0) {
        perror(path);
        return 1;
    }
    /* scandir 为每一项单独分配内存，过滤掉的条目也要释放。 */
    for (int i = 0; i < count; ++i) {
        const char *name = items[i]->d_name;
        if (strcmp(name, ".") && strcmp(name, ".."))
            puts(name);
        free(items[i]);
    }
    free(items);
    return 0;
}

static int pause_shell(void)
{
    fputs("Press Enter to continue...", stdout);
    fflush(stdout);
    int ch;
    do {
        ch = getchar();
    } while (ch != '\n' && ch != EOF);
    return ferror(stdin) != 0;
}

/* fork 复制地址空间，也会复制尚未刷出的 stdio 缓冲区。先刷新，
 * 子进程失败时再用 _exit，保证父进程的输出不会重复出现。 */
static int launch(char *const argv[], const char *input)
{
    if (fflush(stdout) == EOF) {
        perror("stdout");
        return 1;
    }
    pid_t pid = fork();
    if (pid < 0) {
        perror("fork");
        return 1;
    }
    if (pid == 0) {
        if (input) {
            int fd = open(input, O_RDONLY);
            if (fd < 0 || dup2(fd, STDIN_FILENO) < 0) {
                perror(input);
                _exit(1);
            }
            if (fd != STDIN_FILENO)
                close(fd);
        }
        execvp(argv[0], argv);
        int code = errno == ENOENT ? 127 : 126;
        perror(argv[0]);
        _exit(code);
    }

    /* 等待指定的前台进程，若被信号打断就重试。 */
    int status;
    while (waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR) {
            perror("waitpid");
            return 1;
        }
    }
    return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
}

/* 手册与可执行文件一同提交。取出绝对路径的目录部分，
 * 即使启动后执行过 cd，也不依赖当前目录或同名文件。 */
static int show_help(void)
{
    const char *exe = getenv("shell");
    size_t prefix = (size_t)(strrchr(exe, '/') - exe) + 1;
    char *path = malloc(prefix + sizeof("readme"));
    if (!path) {
        perror("help");
        return 1;
    }
    memcpy(path, exe, prefix);
    memcpy(path + prefix, "readme", sizeof("readme"));
    /* more 会先读非终端 stdin，再读文件参数。管道模式下让它
     * 只读手册，不能把后续命令当成需要分页的文本。 */
    bool terminal = isatty(STDIN_FILENO);
    char *args[] = {"more", terminal ? path : NULL, NULL};
    int status = launch(args, terminal ? NULL : path);
    free(path);
    return status;
}

int execute_command(const Command *cmd, bool *quit)
{
    const char *name = cmd->argv[0];
    if (!strcmp(name, "cd"))
        return change_directory(cmd);
    if (!strcmp(name, "dir")) {
        if (cmd->argc > 2) {
            fprintf(stderr, "usage: dir [directory]\n");
            return 2;
        }
        return list_directory(cmd->argc == 2 ? cmd->argv[1] : ".");
    }
    if (!strcmp(name, "echo")) {
        for (size_t i = 1; i < cmd->argc; ++i) {
            if (i > 1)
                putchar(' ');
            fputs(cmd->argv[i], stdout);
        }
        return putchar('\n') == EOF;
    }
    if (!strcmp(name, "environ")) {
        for (char **p = environ; *p; ++p)
            puts(*p);
        return 0;
    }
    if (!strcmp(name, "clr"))
        return fputs("\033[2J\033[H", stdout) == EOF;
    if (!strcmp(name, "pause"))
        return pause_shell();
    if (!strcmp(name, "quit")) {
        *quit = true;
        return 0;
    }
    if (!strcmp(name, "help"))
        return show_help();
    return launch(cmd->argv, NULL);
}
