"""Drive the ordinary image's interactive shell over the QEMU serial console."""

import argparse
import os
from pathlib import Path
import selectors
import subprocess
import time


def exercise(process, log, timeout):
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

        boot = until(b"cos$ ")
        if b"C-OS: userspace is running" not in boot or b"BOOT:PASS" not in boot:
            raise RuntimeError("init did not complete before the shell prompt")
        commands = [
            (b"mkdir /tmp/smoke", None),
            (b"write /tmp/smoke/file vfs-shell-roundtrip", None),
            (b"ls /tmp/smoke", b"file"),
            (b"cat /tmp/smoke/file", b"vfs-shell-roundtrip"),
            (b"cd /tmp/smoke", None),
            (b"pwd", b"/tmp/smoke"),
            (b"cd file", b"command failed"),
            (b"pwd", b"/tmp/smoke"),
            (b"cat file", b"vfs-shell-roundtrip"),
            (b"/bin/echo external-exec", b"external-exec"),
            (b"missing-program", b"command failed"),
            (b"touch empty", None),
            (b"rm empty", None),
            (b"cd ..", None),
            (b"pwd", b"/tmp"),
            (b"rmdir /tmp/smoke", b"command failed"),
            (b"rm /tmp/smoke/file", None),
            (b"rmdir /tmp/smoke", None),
            (b"cat /tmp/smoke/file", b"command failed"),
        ]
        for command, expected in commands:
            process.stdin.write(command + b"\r")
            process.stdin.flush()
            output = until(b"cos$ ").splitlines()
            if expected is not None and expected not in output:
                raise RuntimeError(f"{command!r} did not produce {expected!r}")
            if expected != b"command failed" and b"command failed" in output:
                raise RuntimeError(f"{command!r} failed")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--timeout", type=float, default=10)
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
            exercise(process, log, args.timeout)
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

    print(f"Shell passed (serial commands, file contents and errors). Log: {args.log}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
