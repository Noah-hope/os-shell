#!/usr/bin/env python3
"""在 Windows 或 Linux 上打包，并逐字节验证五个课程文件。"""

import argparse
import hashlib
import shutil
import tempfile
from pathlib import Path
from zipfile import ZIP_DEFLATED, ZipFile, ZipInfo

ROOT = Path(__file__).resolve().parents[1]
FILES = ("makefile", "myshell.c", "utility.c", "myshell.h", "readme")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, default=ROOT, help="输出根目录")
    dest = parser.parse_args().output.resolve()
    source_names = {p.name for p in ROOT.iterdir() if p.is_file() and not p.is_symlink()}
    if not set(FILES) <= source_names:
        parser.error("缺少源文件或文件名大小写不符")
    dest.mkdir(parents=True, exist_ok=True)
    folder = dest / "submission"
    archive = dest / "myshell_submission.zip"
    if folder.exists() or archive.exists():
        parser.error("已存在交付文件，请用 --output 选择一个新目录")

    data = {name: (ROOT / name).read_bytes() for name in FILES}
    for name, content in data.items():
        content.decode("utf-8")
        if not content or b"\r" in content or b"\0" in content or content.startswith(b"\xef\xbb\xbf"):
            parser.error(f"{name} 应使用非空的 UTF-8 无 BOM 文本与 LF 换行")

    # 用固定顺序、时间戳和权限打包，不写入机器路径和宿主系统属性。
    with tempfile.TemporaryDirectory(dir=dest) as tmp:
        staging = Path(tmp)
        zipped = staging / archive.name
        with ZipFile(zipped, "x") as out:
            for name, content in data.items():
                info = ZipInfo(name)
                info.create_system = 3
                info.external_attr = 0o100644 << 16
                out.writestr(info, content, compress_type=ZIP_DEFLATED)
        unpacked = staging / "checked"
        with ZipFile(zipped) as check:
            if tuple(check.namelist()) != FILES or check.testzip() is not None:
                raise ValueError("ZIP 清单或 CRC 校验失败")
            check.extractall(unpacked)
        for name, content in data.items():
            if (unpacked / name).read_bytes() != content:
                raise ValueError(f"解压内容与源码不一致：{name}")
        shutil.copytree(unpacked, folder)
        with archive.open("xb") as output:
            output.write(zipped.read_bytes())
    print(archive)
    print("SHA-256", hashlib.sha256(archive.read_bytes()).hexdigest())


if __name__ == "__main__":
    main()
