# myshell

一个面向 Linux 的 C 语言命令行解释器。通过一个小型 Shell 观察进程创建、标准流重定向、信号通知和后台任务回收。支持八个内置命令、外部程序及批处理文件。

[用户手册](readme) · [系统设计](doc/02_系统架构设计.md) · [测试报告](doc/04_项目测试报告.md) · [答辩演示](doc/05_项目答辩与演示指南.md)

## 快速开始

在 Linux 上准备 GCC、GNU Make 和 more。开发仓库里的自动化测试另需 Python 3。只构建程序时，五个根目录文件已经足够。

```sh
make
./myshell
```

出现带当前路径的提示符后，在可写的练习目录中试用以下命令。示例会创建或覆盖 fruit.txt 与 sorted.txt。

```text
echo pear > fruit.txt
echo apple >> fruit.txt
sort < fruit.txt > sorted.txt
cat sorted.txt
sleep 5 &
echo ready
quit
```

cat 按行显示 apple、pear。sleep 在后台计时，下一条 echo 可以立即执行。要批量运行一组指令，请在原终端使用 `./myshell commands.txt`，每行一条命令，读取到文件末尾自动退出。

## 命令速查

| 命令 | 行为 |
| --- | --- |
| `cd [目录]` | 进入指定目录并更新 PWD，省略参数则打印当前目录 |
| `clr` | 清屏并把光标移至左上角 |
| `dir [目录]` | 列出目录内容，默认当前目录 |
| `environ` | 列出环境变量，展示时注意隐藏个人信息 |
| `echo [文字]` | 以单空格连接参数并换行 |
| `help` | 用 more 查看随程序放置的 readme |
| `pause` | 等待回车 |
| `quit` | 退出当前解释器 |

其他命令交给 execvp 查找和执行。用 `printenv shell` 查看解释器真实路径，用 `printenv PWD` 查看工作目录。输入符号 `<`、覆盖符号 `>`、追加符号 `>>` 和末尾的 `&` 都需要与参数用空白分开。

## 调度与资源管理

```mermaid
flowchart LR
    A["终端或批处理文件"] --> B["getline 和分词"]
    B --> C{"命令类型"}
    C -- "前台内置" --> D["保存标准流，执行并恢复"]
    C -- "外部或后台" --> E["fork"]
    E --> F["子进程重定向，执行命令"]
    E --> G["父进程决定是否等待"]
    F -. "SIGCHLD" .-> H["waitpid 循环回收"]
    H --> G
    D --> A
    G --> A
```

父进程保留工作目录和提示符。前台内置命令完成后恢复标准流。外部程序的重定向在子进程中完成。统一的回收逻辑按照 PID 区分前后台，后台结束不会提前放行前台命令。

## 测试

在仓库根目录执行下列命令。测试会用临时目录独立构建，使用伪终端和 /proc 检查分页、等待时间、子进程和描述符。清理默认构建产物可执行 `make clean`。

```sh
make
bash tests/test_shell.sh . --binary ./myshell
python3 -B tests/test_stress.py ./myshell
```

在 VMware Ubuntu 26.04.1 LTS、GCC 15.2.0、Make 4.4.1 环境，开发版、ASan + UBSan 检测版、独立五文件构建和实际 ZIP 解压版分别通过 **50/50** 项。提交版另通过 3 项压力与中断检查。测试报告保留各轮测量值、调试记录和验证边界。

## 仓库导览

| 位置 | 内容 |
| --- | --- |
| [myshell.c](myshell.c) | 入口、交互与批处理主循环 |
| [utility.c](utility.c) | 解析、内置命令、重定向、进程控制 |
| [myshell.h](myshell.h) | 命令结构和公共接口 |
| [makefile](makefile) · [readme](readme) | 默认构建规则与面向用户的纯文本手册 |
| [测试入口](tests/test_shell.sh) · [压力测试](tests/test_stress.py) | 基础用例和补充验证 |
| [打包脚本](scripts/package.py) | 生成并验证仅含五个文件的提交包 |

### 课程资料

1. [需求分析与验收矩阵](doc/01_项目需求分析.md)
2. [系统架构设计](doc/02_系统架构设计.md)
3. [核心代码与操作系统原理](doc/03_核心代码与操作系统原理.md)
4. [项目测试报告](doc/04_项目测试报告.md)
5. [答辩与演示指南](doc/05_项目答辩与演示指南.md)
6. [打包、提交历史与复验](doc/06_项目提交说明.md)

## 使用边界

本实现依赖 Linux 的 /proc 和相关接口，按空格与制表符分词。文件路径不含空格。不支持复杂引号、变量展开、管道、命令替换和完整作业控制。后台任务默认从空设备读取输入，若需输入请显式指定文件。退出前请自行确认需要的后台结果已经写完。
