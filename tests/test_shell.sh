#!/bin/sh
# 可从任意目录执行。第一个可选参数是待验收的五文件目录。
set -eu
here=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
exec python3 -B "$here/test_shell.py" "$@"
