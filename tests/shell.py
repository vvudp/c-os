"""Drive the interactive shell and optional development tools over QEMU serial."""

import argparse
import os
from pathlib import Path
import selectors
import subprocess
import time


def development_tools(send, until, expect):
    expect(b"cd /tmp\r", next_cwd=b"/tmp")
    expect(b"man vim\r", b"VIM(1) - edit a text file")
    expect(b"man cc\r", b"CC(1) - compile and link C programs with TinyCC")
    expect(b"cc -v\r", b"TinyCC 0.9.28rc (C-OS RV64)")

    def edit(keys, marker):
        send(b"vim hello.c\r")
        # Wait for Vim to finish drawing and restore the cursor before typing.
        screen = until(b"\x1b[?25h")
        if marker not in screen:
            raise RuntimeError(f"unexpected Vim buffer: {screen[-400:]!r}")
        if b" written" not in expect(keys + b":wq\r"):
            raise RuntimeError("Vim did not confirm the write")

    def success(command, expected=None):
        output = expect(command + b"\r", expected)
        if b"command failed" in output or b"cannot execute" in output or b"error:" in output:
            raise RuntimeError(f"{command!r} failed: {output[-200:]!r}")

    success(b"cc /examples/hello.c -o example")
    success(b"./example", b"Hello, C-OS! 6 * 7 = 42")
    if b"could not write" not in expect(b"cc /examples/hello.c -o /missing/example\r",
                                       b"cc: command failed"):
        raise RuntimeError("missing output path diagnostic")

    source = (b"#include <stdio.h>\r"
              b"int main(int argc, char **argv) {\r"
              b'    printf("%s = %d\\n", argv[1], 6 * 7);\r'
              b"    return argc != 2;\r}")
    edit(b"i" + source + b"\x1b", b'"hello.c" [New]')
    if source.replace(b"\r", b"\r\n") + b"\r\n" not in expect(b"cat hello.c\r"):
        raise RuntimeError("saved source differs from the typed text")
    success(b"cc hello.c -o hello")
    success(b"./hello result", b"result = 42")
    edit(b":%s/6/8/\r", b"#include <stdio.h>")
    success(b"cc -o hello hello.c")
    success(b"./hello edited", b"edited = 56")
    send(b"vim hello.c\r")
    until(b"\x1b[?25h")
    expect(b"iunsaved\x1b:q!\r")
    expect(b"cc hello.c -o hello.c\r", b"cc: command failed")
    if source.replace(b"6 * 7", b"8 * 7").replace(b"\r", b"\r\n") not in expect(b"cat hello.c\r"):
        raise RuntimeError("discarding an edit or rejecting -o overwrote the source")

    # A diagnostic must not replace the last successful build.
    for source, diagnostic in [
        (b"int main(){oops;}", b"undeclared"),
        (b"int main(){double x=0;}", b"floating point is unsupported"),
        (b"int f(void); int main(){return f();}", b"unresolved reference"),
    ]:
        expect(b"write bad.c " + source + b"\r")
        if diagnostic not in expect(b"cc bad.c -o hello\r", b"cc: command failed"):
            raise RuntimeError(f"missing diagnostic {diagnostic!r}")
        success(b"./hello preserved", b"preserved = 56")

    success(b"write add.c int add(int a,int b){return a+b;}")
    send(b"vim main.c\r")
    until(b"\x1b[?25h")
    expect(b"i#include <stdio.h>\r#include <stdlib.h>\rint add(int,int);\r"
           b"int main(){int *p=malloc(sizeof(*p));if(!p)return 1;\r"
           b'*p=add(3,4);if(*p==7)puts("linked");free(p);return 0;}\x1b:wq\r')
    success(b"cc main.c add.c")
    success(b"./a.out", b"linked")

    # Cross the ordinary image's limit, then deliberately exceed the dev limit.
    success(b"write large.c char a[70000]={42}; int main(){return a[0]!=42 || a[69999]!=0;}")
    success(b"cc large.c -o large")
    success(b"./large")
    success(b"write large.c char a[2100000]={1}; int main(){return 0;}")
    if b"incomplete output" not in expect(b"cc large.c -o oversized\r", b"cc: command failed"):
        raise RuntimeError("missing diagnostic for oversized ELF")
    if b"oversized" in expect(b"ls\r").splitlines():
        raise RuntimeError("compiler left a truncated executable")
    expect(b"cd /\r", next_cwd=b"/")


def exercise(process, log, timeout, development):
    deadline = time.monotonic() + timeout
    pending = bytearray()
    with selectors.DefaultSelector() as selector:
        selector.register(process.stdout, selectors.EVENT_READ)

        def until(marker):
            while marker not in pending:
                remaining = deadline - time.monotonic()
                if remaining <= 0 or not selector.select(remaining):
                    raise RuntimeError(f"timed out waiting for {marker!r}")
                data = os.read(process.stdout.fileno(), 4096)
                if not data:
                    raise RuntimeError(f"QEMU exited while waiting for {marker!r}")
                log.write(data)
                log.flush()
                pending.extend(data)
            end = pending.index(marker) + len(marker)
            message = bytes(pending[:end])
            del pending[:end]
            return message

        cwd = b"/"

        def prompt():
            label = cwd if len(cwd) <= 32 else b"..." + cwd[-29:]
            return b"cos:" + label + b"$ "

        def send(data):
            process.stdin.write(data)
            process.stdin.flush()

        def expect(data, line=None, next_cwd=None):
            nonlocal cwd
            send(data)
            if next_cwd is not None:
                cwd = next_cwd
            output = until(prompt())
            lines = output.splitlines()
            if line is not None and line not in lines:
                raise RuntimeError(f"{data!r} did not produce {line!r}: {lines[-5:]!r}")
            return output

        boot = until(prompt())
        if b"C-OS: userspace is running" not in boot or b"BOOT:PASS" not in boot:
            raise RuntimeError("init did not complete before the shell prompt")
        expect(b"cd -\r", b"cd: no previous directory")
        commands = [
            (b"mkdir /tmp/smoke", None, None),
            (b"write /tmp/smoke/file vfs-shell-roundtrip", None, None),
            (b"ls /tmp/smoke", b"file", None),
            (b"cat /tmp/smoke/file", b"vfs-shell-roundtrip", None),
            (b"cd /tmp/smoke", None, b"/tmp/smoke"),
            (b"pwd", b"/tmp/smoke", None),
            (b"cd file", b"cd: not a directory", None),
            (b"pwd", b"/tmp/smoke", None),
            (b"cd -", b"/", b"/"),
            (b"cd -", b"/tmp/smoke", b"/tmp/smoke"),
            (b"cat file", b"vfs-shell-roundtrip", None),
            (b"/bin/echo external-exec", b"external-exec", None),
            (b"missing-program", b"missing-program: cannot execute program", None),
            (b"touch empty", None, None),
            (b"rm empty", None, None),
            (b"cd ..", None, b"/tmp"),
            (b"pwd", b"/tmp", None),
            (b"rmdir /tmp/smoke", b"rmdir: directory not empty", None),
            (b"rm /tmp/smoke/file", None, None),
            (b"rmdir /tmp/smoke", None, None),
            (b"cat /tmp/smoke/file", b"cat: no such file or directory", None),
        ]
        for command, expected, next_cwd in commands:
            output = expect(command + b"\r", expected, next_cwd)
            if expected is None and any(line.startswith(command.split()[0] + b": ")
                                        for line in output.splitlines()):
                raise RuntimeError(f"{command!r} failed")

        long_name = b"terminal-workspace-" + b"x" * 35
        long_path = b"/tmp/" + long_name
        expect(b"mkdir " + long_name + b"\r")
        expect(b"cd " + long_name + b"\r", next_cwd=long_path)
        expect(b"pwd\r", long_path)
        expect(b"echo " + b"y" * 60 + b"\x01\x05\r", b"y" * 60)
        expect(b"cd -\r", b"/tmp", b"/tmp")
        expect(b"rmdir " + long_name + b"\r")
        if b"\x1b[2J\x1b[H" not in expect(b"clear\r"):
            raise RuntimeError("clear did not clear the screen")

        expect(b"echo ait\x1b[D\x1b[Dw\r", b"awit")
        expect(b"echo Xdelete\x01\x1b[1;5C\x1b[3~\r", b"delete")
        expect(b"echo throw\x17keep\r", b"keep")
        expect(b"discard\x15echo cleared\r\n", b"cleared")
        expect(b"echo kept suffix\x1b[1;5D\x0b\r", b"kept ")
        send(b"touch /tmp/cancelled\x03")
        if b"^C\r\n" not in until(prompt()):
            raise RuntimeError("Ctrl+C did not cancel the line")
        expect(b"cat /tmp/cancelled\r", b"cat: no such file or directory")

        expect(b"echo recalled\r", b"recalled")
        expect(b"\x1b[A\r", b"recalled")
        expect(b"echo draft\x10\x0e\r", b"draft")
        send(b"history\r")
        history_lines = until(prompt()).splitlines()
        recalled = [line for line in history_lines if line.endswith(b"  echo recalled")]
        if len(recalled) != 1 or not recalled[0].split()[0].isdigit():
            raise RuntimeError("history did not show a single numbered entry for the repeated command")
        expect(b"man history\r", b"HISTORY(1) - show commands from this shell session")
        expect(b"man tty\r", b"TTY(4) - serial terminal")
        expect(b"man --list\r", b"history")
        expect(b"man missing-page\r", b"No manual page for the requested topic.")
        expect(b"ls /dev\r", b"ttyS0")

        send(b"echo redraw\x0c")
        if b"\x1b[2J\x1b[H" not in until(prompt()):
            raise RuntimeError("Ctrl+L did not clear the screen")
        expect(b"\r", b"redraw")
        if development:
            development_tools(send, until, expect)
        send(b"\x04")
        until(b"\r\n")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--timeout", type=float, default=10)
    parser.add_argument("--development", action="store_true")
    parser.add_argument("--log", required=True, type=Path)
    parser.add_argument("command", nargs=argparse.REMAINDER)
    args = parser.parse_args()
    command = args.command[1:] if args.command[:1] == ["--"] else args.command
    if args.timeout <= 0 or not command:
        parser.error("a positive timeout and a QEMU command are required")

    with args.log.open("wb") as log, subprocess.Popen(
        command, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT
    ) as process:
        try:
            exercise(process, log, args.timeout, args.development)
        except (OSError, RuntimeError) as error:
            print(f"Shell test failed: {error}. Log: {args.log}")
            return 1
        finally:
            process.terminate()
            try:
                process.wait(timeout=1)
            except subprocess.TimeoutExpired:
                process.kill()
                process.wait()

    if args.development:
        print("Development tools passed (Vim, native C compilation, linking and execution).")
    print(f"Shell passed (serial commands, file contents, editing, history and manuals). Log: {args.log}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
