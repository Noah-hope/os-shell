"""用例 T01–T50。构建与数据均置于临时目录，默认只读取五个提交文件。"""

import argparse
import json
import os
import select
import shutil
import subprocess as sp
import sys
import tempfile
import time
import traceback
from contextlib import contextmanager
from pathlib import Path

from test_interactive import Terminal

HERE = Path(__file__).resolve().parent
FILES = ["makefile", "myshell.c", "utility.c", "myshell.h", "readme"]
# 不把运行者的真实环境（特别是凭据）带入 environ 用例或日志。
ENV = {"PATH": "/usr/bin:/bin", "LC_ALL": "C.UTF-8", "TERM": "xterm",
       "DEMO_VAR": "student", "ASAN_OPTIONS": "detect_leaks=1:abort_on_error=1",
       "UBSAN_OPTIONS": "halt_on_error=1:print_stacktrace=1"}
results = []


@contextmanager
def case(number, name):
    record = {"id": f"T{number:02d}", "name": name}
    try:
        yield record
    except Exception as error:
        record.update(status="FAIL", error=str(error))
        traceback.print_exc()
    else:
        record["status"] = "PASS"
    results.append(record)
    print(record["id"], record["status"], name, record.get("observed", ""), flush=True)


def run(argv, cwd, data="", timeout=8):
    result = sp.run(argv, cwd=cwd, input=data, env=ENV, text=True,
                    capture_output=True, timeout=timeout)
    if any(x in result.stderr for x in ("Sanitizer", "runtime error:")):
        raise RuntimeError(result.stderr[:1500])
    return result


def copy_sources(source, dest):
    dest.mkdir()
    for name in FILES:
        shutil.copyfile(source / name, dest / name)


def build_tests(source, work):
    build = work / "build"
    copy_sources(source, build)
    binary = build / "myshell"
    with case(1, "默认构建"):
        r = run(["make"], build)
        assert r.returncode == 0 and os.access(binary, os.X_OK), r.stderr
    with case(2, "清除构建产物"):
        assert run(["make", "clean"], build).returncode == 0
        assert set(p.name for p in build.iterdir()) == set(FILES)
    with case(3, "增量构建与头文件依赖"):
        assert run(["make"], build).returncode == 0
        assert run(["make", "-q"], build).returncode == 0
        old = binary.stat().st_mtime_ns
        time.sleep(0.03)
        (build / "myshell.h").touch()
        assert run(["make", "-q"], build).returncode == 1
        assert run(["make"], build).returncode == 0
        assert binary.stat().st_mtime_ns > old
    with case(4, "独立五文件目录"):
        clean = work / "clean"
        copy_sources(source, clean)
        assert sorted(p.name for p in clean.iterdir()) == sorted(FILES)
        assert run(["make"], clean).returncode == 0
        r = run(["./myshell"], clean, "echo ready\nquit\n")
        assert r.returncode == 0 and r.stdout == "ready\n"
    with case(5, "严格编译无警告"):
        flags = "CFLAGS=-std=c11 -Wall -Wextra -Wpedantic -Werror -O2"
        r = run(["make", "-B", flags], build)
        assert r.returncode == 0 and not r.stderr, r.stderr
    return binary


def functional_tests(exe, d):
    def shell(data, *args):
        return run([exe, *args], d, data)

    def ok(data):
        r = shell(data)
        assert r.returncode == 0 and not r.stderr, (r.returncode, r.stderr[:200])
        return r.stdout

    def tty():
        return Terminal(exe, d, ENV)

    sub = d / "sub"
    sub.mkdir()
    (sub / "entry").touch()
    with case(6, "切换目录与提示符"), tty() as term:
        term.command("cd sub", sub)
        assert term.command("pwd") == f"{sub}\n"
        term.command("cd .")
        term.command("cd ..", d)
        term.command(f"cd {sub}", sub)
    with case(7, "无参 cd"):
        assert ok("cd\n") == f"{d}\n"
    with case(8, "错误路径不改变目录"):
        r = shell("cd missing\npwd\n")
        assert "missing" in r.stderr and r.stdout == f"{d}\n"
    with case(9, "PWD 成功更新，失败保持"):
        r = shell("cd sub\nprintenv PWD\ncd missing\nprintenv PWD\n")
        assert r.stdout == f"{sub}\n" * 2 and r.stderr
    with case(10, "清屏"), tty() as term:
        assert term.command("clr") == "\x1b[2J\x1b[H"
    with case(11, "指定目录与默认目录"):
        assert ok("dir sub\ncd sub\ndir\n") == "entry\nentry\n"
        assert shell("dir no-such-dir\n").returncode != 0
    with case(12, "环境列表"):
        env = ok("environ\n").splitlines()
        assert {"DEMO_VAR=student", f"PWD={d}", f"shell={exe}"} <= set(env)
    with case(13, "回显参数与空行"):
        assert ok("echo hello world\necho\n") == "hello world\n\n"
    with case(14, "more 分页与退出"), tty() as term:
        term.send("help\n")
        assert "myshell 用户手册" in term.until("--More--")
        pids = term.children()
        assert any(Path(f"/proc/{p}/comm").read_text().strip() == "more" for p in pids)
        term.send("q")
        term.until(f"myshell:{d}$ ")
    with case(15, "异地启动，切换目录后查看手册"):
        text = ok("cd sub\nhelp\necho after-help\n")
        assert "myshell 用户手册" in text and text.endswith("after-help\n")
    with case(16, "等待回车"), tty() as term:
        term.send("pause\n")
        assert "$ " not in term.until("Press Enter to continue...")
        assert not select.select([term.fd], [], [], 0.15)[0], "pause returned early"
        term.send("\n")
        term.until(f"myshell:{d}$ ")
        assert term.command("echo back") == "back\n"
    with case(17, "quit 正常退出"), tty() as term:
        assert term.finish("quit\n") == 0
        assert ok("quit\necho unreachable\n") == ""
    with case(18, "外部命令和退出码"):
        assert ok("pwd\n") == f"{d}\n" and shell("false\n").returncode == 1
    with case(19, "外部多参数"):
        assert ok("/bin/echo a b c\n") == "a b c\n"
    with case(20, "无效命令后继续"):
        r = shell("no-such-command-xyz\necho recovered\n")
        assert "no-such-command-xyz" in r.stderr and r.stdout == "recovered\n"
        assert shell("no-such-command-xyz\n").returncode == 127
    with case(21, "前台等待") as result:
        start = time.monotonic()
        assert ok("sleep 0.3\necho done\n") == "done\n"
        delta = time.monotonic() - start
        result["observed"] = f"{delta:.3f} s"
        assert delta >= 0.28
    with case(22, "外部程序继承环境"):
        assert ok("printenv DEMO_VAR\n") == "student\n"
    with case(23, "符号链接启动及 shell 变量"):
        alias = d / "alias"
        alias.symlink_to(exe)
        r = run([alias], d, "printenv shell\ncd sub\nprintenv shell\n")
        assert r.stdout == f"{exe}\n" * 2

    (d / "in").write_text("pear\napple\n")
    with case(24, "输入重定向"):
        assert ok("cat < in\n") == "pear\napple\n"
    with case(25, "创建和覆盖"):
        assert ok("/bin/echo original > out\n/bin/echo new > out\n") == ""
        assert (d / "out").read_text() == "new\n"
    with case(26, "创建和追加"):
        assert ok("/bin/echo one >> log\n/bin/echo two >> log\n") == ""
        assert (d / "log").read_text() == "one\ntwo\n"
    with case(27, "输入输出组合"):
        assert ok("sort < in > sorted\n") == ""
        assert (d / "sorted").read_text() == "apple\npear\n"
    with case(28, "dir 重定向"):
        assert ok("dir sub > listing\n") == ""
        assert (d / "listing").read_text() == "entry\n"
    with case(29, "echo 重定向"):
        assert ok("echo one > msg\necho two >> msg\n") == ""
        assert (d / "msg").read_text() == "one\ntwo\n"
    with case(30, "标准流恢复"), tty() as term:
        assert term.command("echo hidden < in > saved") == ""
        assert term.command("echo visible") == "visible\n"
        assert (d / "saved").read_text() == "hidden\n"
    with case(31, "缺少输入文件时保留输出"):
        (d / "keep").write_text("intact")
        r = shell("cat < missing > keep\necho ready\n")
        assert "missing" in r.stderr and r.stdout == "ready\n"
        assert (d / "keep").read_text() == "intact"
    with case(32, "缺失文件名及语法错误"):
        for line in ("echo >", "cat < >> x", "dir >> &", "cat < in < in",
                     "echo > x > y", "> x", "&", "sleep 1 & bad"):
            r = shell(line + "\n")
            assert r.returncode == 2 and r.stderr, line
        assert not (d / "x").exists()
    with case(33, "打开及写出错误后恢复"):
        r = shell("echo bad < in > sub\necho bad > /dev/full\necho recovered\n")
        assert len(r.stderr.splitlines()) == 2 and r.stdout == "recovered\n"
    with case(34, "后台立即返回") as result, tty() as term:
        start = time.monotonic()
        term.command("sleep 1 &")
        delay = time.monotonic() - start
        result["observed"] = f"{delay * 1000:.2f} ms"
        assert delay < 0.65 and term.children()
        assert term.command("echo ready") == "ready\n"
        term.wait_for_reaping()
    with case(35, "多个后台任务"), tty() as term:
        for _ in range(3):
            term.command("sleep 0.5 &")
        assert len(term.children()) == 3
        term.wait_for_reaping()
    with case(36, "空闲等待时回收子进程") as result, tty() as term:
        term.command("sleep 0.25 &")
        pids = term.children()
        assert pids
        for _ in range(20):
            term.command("true &")
        # 不再向终端写入，直接读取 /proc，僵尸也会留在 children 中。
        term.wait_for_reaping()
        assert all(not Path(f"/proc/{pid}").exists() for pid in pids)
        result["observed"] = "0 children"
    with case(37, "后台先退出不影响前台等待") as result, tty() as term:
        term.command("sleep 0.1 &")
        start = time.monotonic()
        term.command("sleep 0.4")
        elapsed = time.monotonic() - start
        result["observed"] = f"{elapsed:.3f} s"
        assert elapsed >= 0.38 and not term.children()
    with case(38, "后台输入输出与键盘隔离"), tty() as term:
        term.command("sort < in > bg &")
        term.command("cat &")
        term.wait_for_reaping()
        assert (d / "bg").read_text() == "apple\npear\n"
        assert term.command("echo still-here") == "still-here\n"

    batch = d / "commands"
    with case(39, "批处理内外命令及重定向"):
        r = shell("", HERE / "batch_test.txt")
        assert r.returncode == 0 and r.stdout == "begin\napple\npear\nend\n"
        assert not r.stderr
    with case(40, "批处理 EOF 与无末尾换行"):
        batch.write_bytes(b"\r\necho final")
        r = shell("echo stdin\n", batch)
        assert r.returncode == 0 and r.stdout == "final\n"
    with case(41, "批处理文件不存在"):
        r = shell("", "does-not-exist")
        assert r.returncode != 0 and "does-not-exist" in r.stderr
    with case(42, "批处理中错误恢复"):
        batch.write_text("not-a-real-tool-xyz\necho next\n")
        r = shell("", batch)
        assert r.returncode == 0 and r.stdout == "next\n" and r.stderr
    with case(43, "终端启动批处理无提示符"):
        batch.write_text("echo one\necho two\n")
        # 提供真实的终端 stdin，排除仅因为输入是管道而没有提示符。
        import pty
        master, slave = pty.openpty()
        try:
            r = sp.run([exe, batch], cwd=d, env=ENV, stdin=slave, text=True,
                       capture_output=True, timeout=4)
            assert r.stdout == "one\ntwo\n" and not r.stderr and r.returncode == 0
        finally:
            os.close(slave)
            os.close(master)
    with case(44, "空行"):
        assert ok("\n \t \n\n") == ""
    with case(45, "连续空格"):
        assert ok("  echo   a    b    \n") == "a b\n"
    with case(46, "制表符"):
        assert ok("echo\tA\t\tB\t>\ttabs\ncat\t<\ttabs\n") == "A B\n"
    with case(47, "长行与大量参数"):
        word = "x" * 65536
        args = " ".join(["a"] * 4096)
        assert ok(f"echo {word}\necho {args}\n") == word + "\n" + args + "\n"
    with case(48, "连续命令"):
        assert ok("echo tick\ntrue\n" * 200) == "tick\n" * 200
    with case(49, "描述符计数稳定") as result, tty() as term:
        def fds():
            return len(list((term.proc / "fd").iterdir()))
        before = fds()
        for _ in range(100):
            term.command("echo again < in > repeated")
            term.command("dir sub >> repeated")
        after = fds()
        result["observed"] = f"{before} -> {after}"
        assert before == after
    with case(50, "终端 Ctrl+D 退出"), tty() as term:
        assert term.finish("\x04") == 0


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path, nargs="?", default=HERE.parent)
    parser.add_argument("--binary", type=Path, help="直接测试已从指定源码编译的程序")
    parser.add_argument("--report", type=Path, help="写入本次 JSON 结果")
    args = parser.parse_args()
    if not __debug__:
        parser.error("测试需要启用 Python 断言，请勿使用 -O")
    with tempfile.TemporaryDirectory(prefix="myshell-test-") as base:
        work = Path(base)
        exe = build_tests(args.source.resolve(), work)
        run_dir = work / "data"
        run_dir.mkdir()
        if args.binary:
            exe = args.binary.resolve(strict=True)
        functional_tests(exe, run_dir)
    passed = sum(row["status"] == "PASS" for row in results)
    if args.report:
        args.report.write_text(json.dumps(results, ensure_ascii=False, indent=2) + "\n")
    print(f"PASS {passed}  FAIL {len(results) - passed}  TOTAL {len(results)}")
    ids = [row["id"] for row in results]
    return 0 if passed == 50 and ids == [f"T{i:02d}" for i in range(1, 51)] else 1


if __name__ == "__main__":
    sys.exit(main())
