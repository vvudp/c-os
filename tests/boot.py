"""Run the QEMU boot smoke test with a bounded process lifetime."""

import argparse
import math
from pathlib import Path
import shlex
import subprocess
import sys


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--timeout", type=float, default=10.0, help="timeout in seconds")
    parser.add_argument("--cpus", type=int, default=1, choices=range(1, 9), help="QEMU hart count")
    parser.add_argument("--user-tests", action="store_true", help="require the user process markers")
    parser.add_argument("--vfs-tests", action="store_true", help="require the VFS marker")
    parser.add_argument("--device-tests", action="store_true", help="require the device core marker")
    parser.add_argument("--trap-tests", action="store_true", help="require trap test markers")
    parser.add_argument("--memory-tests", action="store_true", help="require the page test marker")
    parser.add_argument("--vm-tests", action="store_true", help="require the Sv39 test marker")
    parser.add_argument("--mm-tests", action="store_true", help="require the memory services marker")
    parser.add_argument("--sched-tests", action="store_true", help="require the scheduler markers")
    parser.add_argument("--log", type=Path, required=True, help="QEMU output file")
    parser.add_argument("command", nargs=argparse.REMAINDER, help="QEMU command after --")
    options = parser.parse_args()
    command = options.command
    if command[:1] == ["--"]:
        command = command[1:]
    if not command or not math.isfinite(options.timeout) or options.timeout <= 0:
        parser.error("supply a QEMU command and a finite, positive timeout")

    print(f"Starting QEMU: {shlex.join(command)}", flush=True)
    try:
        with options.log.open("wb") as output:
            result = subprocess.run(command, stdin=subprocess.DEVNULL, stdout=output,
                                    stderr=subprocess.STDOUT, timeout=options.timeout)
    except subprocess.TimeoutExpired:
        print(f"Boot timed out after {options.timeout:g} s. Log: {options.log}", file=sys.stderr)
        return 124
    except OSError as error:
        print(f"Cannot run boot test: {error}", file=sys.stderr)
        return 1

    log = options.log.read_text(encoding="utf-8", errors="replace")
    expected = ["BOOT:ENTRY", "BOOT:PASS"]
    prefixes = ("BOOT:",)
    if options.vfs_tests:
        expected.insert(1, "VFS:PASS")
        prefixes += ("VFS:",)
    if options.user_tests:
        expected[1:1] = ["USER:NORMAL", "USER:EFAULT", "USER:ISOLATION", "USER:RECOVERY",
                         "USER:FORK-EXEC-COW", "USER:MMAP", "USER:SIGNAL", "USER:THREAD",
                         "USER:PREEMPT"]
        prefixes += ("USER:",)
    if options.cpus > 1:
        expected.insert(1, "SMP:PASS")
        prefixes += ("SMP:",)
    if options.sched_tests:
        expected[1:1] = ["SCHED:ROUNDROBIN", "SCHED:PREEMPT", "SCHED:WAIT",
                         "SCHED:SYNC", "SCHED:WORKQUEUE"]
        prefixes += ("SCHED:",)
    if options.trap_tests:
        expected[1:1] = ["TRAP:ILLEGAL", "TRAP:BREAKPOINT", "TRAP:TIMER"]
        prefixes += ("TRAP:",)
    if options.mm_tests:
        expected.insert(1, "MM:SERVICES")
        prefixes += ("MM:",)
    if options.vm_tests:
        expected.insert(1, "VM:SV39")
        prefixes += ("VM:",)
    if options.memory_tests:
        expected.insert(1, "MEM:PAGES")
        prefixes += ("MEM:",)
    if options.device_tests:
        index = next(i for i, line in enumerate(expected)
                     if line == "BOOT:PASS" or line.startswith(("SMP:", "USER:", "VFS:")))
        expected[index:index] = ["DEVICE:TTY", "DEVICE:PASS", "DEVICE:UART"]
        prefixes += ("DEVICE:",)
    boot_lines = [line for line in log.splitlines() if line.startswith(prefixes)]
    if result.returncode != 0 or boot_lines != expected:
        print(f"Boot failed (QEMU status {result.returncode}, markers {boot_lines}). "
              f"Log: {options.log}", file=sys.stderr)
        return 1

    print(f"Boot passed (QEMU status 0, all expected markers). Log: {options.log}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
