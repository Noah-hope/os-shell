"""给 myshell 独立的控制终端，直接观察它的输出和 Linux 进程状态。"""

import errno
import fcntl
import os
import pty
import select
import signal
import struct
import termios
import time
from pathlib import Path


class Terminal:
    def __init__(self, exe, cwd, env):
        self.pid, self.fd = pty.fork()
        if self.pid == 0:
            try:
                os.chdir(cwd)
                # 关闭本地回显，避免把输入的 echo 命令误判为程序输出。
                attrs = termios.tcgetattr(0)
                attrs[3] &= ~termios.ECHO
                termios.tcsetattr(0, termios.TCSANOW, attrs)
                size = struct.pack("HHHH", 12, 100, 0, 0)
                fcntl.ioctl(0, termios.TIOCSWINSZ, size)
                os.execve(exe, [str(exe)], env)
            finally:
                os._exit(126)
        self.proc = Path(f"/proc/{self.pid}")
        self.cwd = Path(cwd)

    def __enter__(self):
        try:
            self.until(f"myshell:{self.cwd}$ ")
        except BaseException:
            self.close()
            raise
        return self

    def __exit__(self, exc_type, *_):
        # 正常场景用 quit，使程序有机会释放资源并完成动态检查。
        try:
            if exc_type is None and self.pid is not None:
                assert self.finish("quit\n") == 0
        finally:
            self.close()

    def close(self):
        # 仅清理本测试通过 pty.fork 创建的独立进程组。
        if self.pid is not None:
            try:
                os.killpg(self.pid, signal.SIGKILL)
            except ProcessLookupError:
                pass
            os.waitpid(self.pid, 0)
            self.pid = None
        os.close(self.fd)

    def send(self, data):
        os.write(self.fd, data.encode())

    def until(self, text, timeout=4):
        """同时限制总时间和等待间隔，避免程序崩溃时测试一直阻塞。"""
        limit = time.monotonic() + timeout
        out = bytearray()
        while text.encode() not in out:
            remaining = limit - time.monotonic()
            if remaining <= 0 or not select.select([self.fd], [], [], remaining)[0]:
                raise TimeoutError((text, out[-160:]))
            try:
                part = os.read(self.fd, 8192)
            except OSError as exc:
                if exc.errno != errno.EIO:
                    raise
                part = b""
            if not part:
                raise RuntimeError(("terminal closed", out[-160:]))
            out.extend(part)
        return out.decode(errors="replace").replace("\r", "")

    def command(self, line, cwd=None):
        self.send(line + "\n")
        if cwd is not None:
            self.cwd = Path(cwd)
        out = self.until(f"myshell:{self.cwd}$ ")
        return out.rsplit("myshell:", 1)[0]

    def children(self):
        path = self.proc / "task" / str(self.pid) / "children"
        return (path.read_text()).split()

    def wait_for_reaping(self, timeout=3):
        limit = time.monotonic() + timeout
        while self.children():
            if time.monotonic() >= limit:
                raise TimeoutError(("remaining children", self.children()))
            time.sleep(0.015)

    def finish(self, data):
        self.send(data)
        limit = time.monotonic() + 4
        while time.monotonic() < limit:
            pid, status = os.waitpid(self.pid, os.WNOHANG)
            if pid:
                self.pid = None
                return os.waitstatus_to_exitcode(status)
            time.sleep(0.01)
        raise TimeoutError("shell did not exit")
