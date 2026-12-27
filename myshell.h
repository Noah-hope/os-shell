#ifndef MYSHELL_H
#define MYSHELL_H

#include <stdbool.h>
#include <stddef.h>

/* 指针数组由解析器分配，单词本身借用 getline 的行缓冲区。
 * 因此每条命令执行完只需释放 argv，无需逐个释放参数。 */
typedef struct {
    char **argv;
    size_t argc;
    const char *input;    /* NULL 表示继承标准输入 */
    const char *output;
    bool background;      /* 末尾的 & */
    bool append;          /* 区分 >> 和 > */
} Command;

int init_shell(void);
bool parse_command(char *line, Command *cmd);
int execute_command(const Command *cmd, bool *quit);

#endif
