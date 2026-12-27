#define _GNU_SOURCE
#include "myshell.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

/* 只有这里调用 waitpid。处理器同时回收前后台子进程，主循环
 * 通过两个原子变量取得当前前台任务的状态，避免两个等待者竞争。 */
static volatile sig_atomic_t foreground_pid;
static volatile sig_atomic_t foreground_status;

static void reap_children(int signo)
{
    (void)signo;
    int saved_errno = errno;
    /* 多个子进程可能只触发一次通知，因此每次都要取完已退出者。
     * WNOHANG 保证处理器不会在仍然运行的子进程上阻塞。 */
    for (;;) {
        int status;
        pid_t pid = waitpid(-1, &status, WNOHANG);
        if (pid < 0 && errno == EINTR)
            continue;
        if (pid <= 0)
            break;
        if (pid == foreground_pid) {
            foreground_status = status;
            foreground_pid = 0;
        }
    }
    errno = saved_errno;
}

static int configure_signals(void)
{
    struct sigaction action = {0};
    action.sa_handler = reap_children;
    action.sa_flags = SA_RESTART | SA_NOCLDSTOP;
    sigemptyset(&action.sa_mask);
    sigset_t set;
    sigemptyset(&set);
    sigaddset(&set, SIGCHLD);
    if (sigaction(SIGCHLD, &action, NULL) < 0 ||
        sigprocmask(SIG_UNBLOCK, &set, NULL) < 0)
        return -1;

    /* 交互时 Ctrl+C 可以结束前台程序，但应保留解释器。 */
    if (isatty(STDIN_FILENO)) {
        action.sa_handler = SIG_IGN;
        action.sa_flags = 0;
        if (sigaction(SIGINT, &action, NULL) < 0 ||
            sigaction(SIGQUIT, &action, NULL) < 0)
            return -1;
    }
    return 0;
}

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
    if (!failed && configure_signals() < 0) {
        perror("signal setup");
        return 1;
    }
    return failed;
}

static bool is_redirect(const char *s)
{
    return !strcmp(s, "<") || !strcmp(s, ">") || !strcmp(s, ">>");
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
        if (!strcmp(word, "&")) {
            if (!cmd->argc || strtok_r(NULL, delim, &save)) {
                fprintf(stderr, "myshell: & must follow a command and come last\n");
                return false;
            }
            cmd->background = true;
            break;
        }
        if (!is_redirect(word)) {
            cmd->argv[cmd->argc++] = word;
            continue;
        }
        /* 文件名属于重定向语法，不能传给被调用程序。
         * 在打开任何文件前先验证整行，避免语法错误意外截断文件。 */
        char *path = strtok_r(NULL, delim, &save);
        if (!path || is_redirect(path) || !strcmp(path, "&")) {
            fprintf(stderr, "myshell: missing filename after %s\n", word);
            return false;
        }
        bool input = word[0] == '<';
        const char **slot = input ? &cmd->input : &cmd->output;
        if (*slot) {
            fprintf(stderr, "myshell: duplicate redirection: %s\n", word);
            return false;
        }
        *slot = path;
        if (!input)
            cmd->append = word[1] == '>';
    }
    if (!cmd->argc && (cmd->input || cmd->output)) {
        fprintf(stderr, "myshell: missing command\n");
        return false;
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

/* dup2 成功后，目标描述符也指向同一打开文件，此时关闭临时
 * 描述符不会关闭目标。新文件的实际权限还受当前 umask 限制。 */
static int redirect_fd(const char *path, int target, int flags)
{
    int fd = open(path, flags, 0666);
    if (fd < 0) {
        perror(path);
        return -1;
    }
    if (fd == target)
        return 0;
    int result = dup2(fd, target);
    if (result < 0)
        perror("dup2");
    close(fd);
    return result < 0 ? -1 : 0;
}

static int redirect_io(const Command *cmd)
{
    /* 先处理输入，源文件打不开时不应截断已有的输出文件。 */
    if (cmd->input && redirect_fd(cmd->input, STDIN_FILENO, O_RDONLY) < 0)
        return -1;
    int flags = O_WRONLY | O_CREAT | (cmd->append ? O_APPEND : O_TRUNC);
    if (cmd->output && redirect_fd(cmd->output, STDOUT_FILENO, flags) < 0)
        return -1;
    return 0;
}

typedef enum { CD, DIR_LIST, ECHO, ENVIRON, CLR, PAUSE, QUIT, HELP, EXTERNAL } Builtin;

static Builtin identify(const char *name)
{
    static const char *const names[] = {
        [CD] = "cd", [DIR_LIST] = "dir", [ECHO] = "echo", [ENVIRON] = "environ",
        [CLR] = "clr", [PAUSE] = "pause", [QUIT] = "quit", [HELP] = "help"
    };
    for (int i = 0; i < EXTERNAL; ++i)
        if (!strcmp(name, names[i]))
            return (Builtin)i;
    return EXTERNAL;
}

static int run_builtin(Builtin which, const Command *cmd, bool *quit);

static _Noreturn void run_child(const Command *cmd, Builtin which, const sigset_t *old)
{
    struct sigaction action = {0};
    sigemptyset(&action.sa_mask);
    action.sa_handler = cmd->background ? SIG_IGN : SIG_DFL;
    if (sigaction(SIGINT, &action, NULL) < 0 ||
        sigaction(SIGQUIT, &action, NULL) < 0 ||
        sigprocmask(SIG_SETMASK, old, NULL) < 0) {
        perror("child signals");
        _exit(1);
    }

    /* 后台程序不能抢读下一条命令。显式的 < 文件优先。 */
    if (cmd->background && !cmd->input &&
        redirect_fd("/dev/null", STDIN_FILENO, O_RDONLY) < 0)
        _exit(1);
    if (redirect_io(cmd) != 0)
        _exit(1);

    if (which != EXTERNAL) {
        /* 带 & 的内置命令在独立副本中执行，cd、quit 不影响父进程。 */
        bool quit = false;
        int status = run_builtin(which, cmd, &quit);
        if (fflush(stdout) == EOF || ferror(stdout))
            status = 1;
        _exit(status);
    }

    execvp(cmd->argv[0], cmd->argv);
    int code = errno == ENOENT ? 127 : 126;
    perror(cmd->argv[0]);
    _exit(code);
}

static int launch(const Command *cmd, Builtin which)
{
    /* fork 会复制 stdio 缓冲。先刷新，子进程失败时用 _exit。 */
    if (fflush(stdout) == EOF) {
        perror("stdout");
        return 1;
    }

    /* 先阻塞通知，再 fork 和登记 PID。即使子进程立刻退出，
     * 处理器也不会在登记之前回收它并丢失退出状态。 */
    sigset_t blocked, old;
    sigemptyset(&blocked);
    sigaddset(&blocked, SIGCHLD);
    if (sigprocmask(SIG_BLOCK, &blocked, &old) < 0) {
        perror("sigprocmask");
        return 1;
    }

    pid_t pid = fork();
    int result = 0;
    if (pid < 0) {
        perror("fork");
        result = 1;
    } else if (pid == 0) {
        run_child(cmd, which, &old);
    } else if (!cmd->background) {
        foreground_pid = pid;
        /* 原子地解除阻塞并休眠，避免“检查后、休眠前”错过信号。
         * 后台进程也能唤醒这里，但只有前台 PID 被清零后才返回。 */
        while (foreground_pid)
            sigsuspend(&old);
        int status = foreground_status;
        result = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
    }
    if (sigprocmask(SIG_SETMASK, &old, NULL) < 0) {
        perror("sigprocmask");
        return 1;
    }
    return result;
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
    Command pager = {.argv = args, .input = terminal ? NULL : path};
    int status = launch(&pager, EXTERNAL);
    free(path);
    return status;
}

static int run_builtin(Builtin which, const Command *cmd, bool *quit)
{
    switch (which) {
    case CD:
        return change_directory(cmd);
    case DIR_LIST:
        if (cmd->argc > 2) {
            fprintf(stderr, "usage: dir [directory]\n");
            return 2;
        }
        return list_directory(cmd->argc == 2 ? cmd->argv[1] : ".");
    case ECHO:
        for (size_t i = 1; i < cmd->argc; ++i) {
            if (i > 1)
                putchar(' ');
            fputs(cmd->argv[i], stdout);
        }
        return putchar('\n') == EOF;
    case ENVIRON:
        for (char **p = environ; *p; ++p)
            puts(*p);
        return 0;
    case CLR:
        return fputs("\033[2J\033[H", stdout) == EOF;
    case PAUSE:
        return pause_shell();
    case QUIT:
        *quit = true;
        return 0;
    case HELP:
        return show_help();
    default:
        return 1;
    }
}

/* 即使输入重定向成功、输出重定向失败，也从同一出口恢复。
 * 备份设置 close-on-exec，防止传给 help 启动的 more。 */
static int restore_fd(int backup, int target)
{
    if (backup < 0)
        return 0;
    int rc = dup2(backup, target);
    if (rc < 0)
        perror("restore");
    close(backup);
    return rc < 0;
}

int execute_command(const Command *cmd, bool *quit)
{
    Builtin which = identify(cmd->argv[0]);
    if (which == EXTERNAL || cmd->background)
        return launch(cmd, which);

    int input = -1, output = -1, status = 1;
    if (cmd->input)
        input = fcntl(STDIN_FILENO, F_DUPFD_CLOEXEC, 3);
    if (cmd->output)
        output = fcntl(STDOUT_FILENO, F_DUPFD_CLOEXEC, 3);
    if ((cmd->input && input < 0) || (cmd->output && output < 0)) {
        perror("backup");
    } else if (redirect_io(cmd) == 0) {
        status = run_builtin(which, cmd, quit);
        /* 在恢复终端之前写完文件，包括重定向文件的延迟写错误。 */
        if (fflush(stdout) == EOF || ferror(stdout)) {
            perror("stdout");
            clearerr(stdout);
            status = 1;
        }
    }
    if (restore_fd(output, STDOUT_FILENO))
        status = 1;
    if (restore_fd(input, STDIN_FILENO))
        status = 1;
    if (cmd->input)
        clearerr(stdin);
    return status;
}
