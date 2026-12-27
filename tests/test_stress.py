"""补充压力测试，不计入 T01–T50。传入已经编译好的 myshell 路径。"""

import argparse
import resource
import subprocess as sp
import tempfile
import time
from pathlib import Path

from test_interactive import Terminal
from test_shell import ENV


def limit_fds():
    resource.setrlimit(resource.RLIMIT_NOFILE, (12, 12))


def check_streams(exe, cwd):
    """低上限下反复覆盖、追加、打开目录失败、写满设备、切换目录。"""
    (cwd / "sub").mkdir()
    (cwd / "data").write_text("one\ntwo\n")
    sequence = ("echo one < data > out\ndir sub >> out\n"
                "echo broken < data > sub\necho broken > /dev/full\ncd .\n")
    r = sp.run([exe], cwd=cwd, env=ENV, input=sequence * 1000 + "cat < out\necho done\n",
               text=True, capture_output=True, timeout=20, preexec_fn=limit_fds)
    assert r.returncode == 0 and r.stdout == "one\ndone\n", r.stderr[-240:]
    assert len(r.stderr.splitlines()) == 2000 and "Too many open files" not in r.stderr
    assert r.stderr.count("Is a directory") == r.stderr.count("No space left") == 1000
    print("PASS 5000 built-ins, fd cap 12, 2000 controlled errors")


def check_batch(exe, cwd):
    # 后台命令有独立输入，后续命令仍由解释器从批处理文件读取。
    batch = cwd / "background.batch"
    batch.write_text("echo a > x\necho b >> x\nsort < x > y &\nsleep 0.3\necho end")
    r = sp.run([exe, batch], cwd=cwd, env=ENV, text=True, capture_output=True, timeout=6)
    assert r.returncode == 0 and r.stdout == "end\n" and not r.stderr
    assert (cwd / "y").read_text() == "a\nb\n"
    print("PASS batch with background redirection")


def check_interrupt(exe, cwd):
    with Terminal(exe, cwd, ENV) as term:
        term.send("sleep 8\n")
        limit = time.monotonic() + 3
        while not any(Path(f"/proc/{pid}/comm").read_text().strip() == "sleep"
                      for pid in term.children()):
            if time.monotonic() > limit:
                raise TimeoutError("foreground program did not start")
            time.sleep(0.01)
        term.send("\x03")
        term.until(f"myshell:{cwd}$ ", timeout=2)
        assert term.command("echo recovered") == "recovered\n"
        term.wait_for_reaping()
    print("PASS Ctrl+C interrupts the foreground job and preserves myshell")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("binary", type=Path)
    args = parser.parse_args()
    if not __debug__:
        parser.error("请勿关闭 Python 断言")
    exe = args.binary.resolve(strict=True)
    with tempfile.TemporaryDirectory(prefix="myshell-stress-") as tmp:
        cwd = Path(tmp)
        check_streams(exe, cwd)
        check_batch(exe, cwd)
        check_interrupt(exe, cwd)


if __name__ == "__main__":
    main()
