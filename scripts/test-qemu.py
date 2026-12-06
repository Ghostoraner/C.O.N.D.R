#!/usr/bin/env python3
import os
import re
import socket
import subprocess
import sys
import tempfile
import time
from pathlib import Path


QEMU = os.environ.get("QEMU", "qemu-system-x86_64")


def read_log(path):
    try:
        return path.read_text(errors="replace")
    except FileNotFoundError:
        return ""


def wait_for_log(process, path, text, timeout=20, start=0):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        log = read_log(path)
        if text in log[start:]:
            return log
        if process.poll() is not None:
            raise RuntimeError(f"QEMU exited early while waiting for {text!r}\n{log}")
        time.sleep(0.05)
    raise RuntimeError(f"timed out waiting for {text!r}\n{read_log(path)}")


def monitor_command(monitor, command):
    monitor.sendall((command + "\n").encode())
    response = bytearray()
    deadline = time.monotonic() + 3
    while time.monotonic() < deadline:
        try:
            chunk = monitor.recv(4096)
        except TimeoutError:
            continue
        if not chunk:
            break
        response.extend(chunk)
        if response.rstrip().endswith(b"(qemu)"):
            return response.decode(errors="replace")
    raise RuntimeError(f"QEMU monitor timed out for {command!r}: {response!r}")


def send_line(monitor, line):
    special = {" ": "spc", "-": "minus"}
    for character in line:
        key = special.get(character, character)
        monitor_command(monitor, f"sendkey {key} 35")
        time.sleep(0.025)
    monitor_command(monitor, "sendkey ret 35")


def send_keys(monitor, keys):
    for character in keys:
        monitor_command(monitor, f"sendkey {character} 35")
        time.sleep(0.05)


def send_combo(monitor, keys):
    monitor_command(monitor, f"sendkey {keys} 35")
    time.sleep(0.1)


def spawn_expect(monitor, process, log, command, marker, status, timeout=30):
    send_line(monitor, command)
    text = wait_for_log(process, log, marker, timeout=timeout)
    start = text.index(marker) + len(marker)
    expected = f"exit status={status}"
    text = wait_for_log(process, log, expected, timeout=timeout, start=start)
    start = text.index(expected, start) + len(expected)
    wait_for_log(process, log, "condr:/# ", timeout=timeout, start=start)


def start_qemu(iso, disk, serial_path, monitor_path):
    command = [
        QEMU, "-M", "q35", "-m", "512M", "-smp", "1",
        "-cdrom", str(iso), "-boot", "d",
        "-drive", f"if=none,id=condr-data,format=raw,file={disk}",
        "-device", "virtio-blk-pci,disable-modern=on,drive=condr-data",
        "-display", "none", "-serial", f"file:{serial_path}",
        "-monitor", f"unix:{monitor_path},server,nowait",
        "-no-reboot", "-no-shutdown",
    ]
    process = subprocess.Popen(command, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    monitor = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    monitor.settimeout(0.2)
    deadline = time.monotonic() + 10
    while time.monotonic() < deadline:
        try:
            monitor.connect(str(monitor_path))
            break
        except (FileNotFoundError, ConnectionRefusedError):
            if process.poll() is not None:
                raise RuntimeError("QEMU exited before the monitor became available")
            time.sleep(0.05)
    else:
        process.terminate()
        raise RuntimeError("QEMU monitor did not become available")

    greeting = bytearray()
    deadline = time.monotonic() + 10
    while b"(qemu)" not in greeting:
        if time.monotonic() >= deadline:
            process.terminate()
            raise RuntimeError("QEMU monitor did not send its greeting")
        try:
            chunk = monitor.recv(4096)
        except TimeoutError:
            if process.poll() is not None:
                raise RuntimeError("QEMU exited before the monitor greeting")
            continue
        except OSError as error:
            process.terminate()
            raise RuntimeError(f"QEMU monitor failed before its greeting: {error}") from error
        if not chunk:
            process.terminate()
            raise RuntimeError("QEMU monitor closed before its greeting")
        greeting.extend(chunk)
    return process, monitor


def stop_qemu(process, monitor):
    try:
        monitor_command(monitor, "quit")
    except (OSError, RuntimeError):
        process.terminate()
    try:
        process.wait(timeout=5)
    except subprocess.TimeoutExpired:
        process.kill()
        process.wait()
    monitor.close()


def main():
    iso = Path(sys.argv[1] if len(sys.argv) > 1 else "build/condr.iso").resolve()
    if not iso.is_file():
        raise RuntimeError(f"ISO not found: {iso}")

    with tempfile.TemporaryDirectory(prefix="condr-test-") as temp_dir:
        root = Path(temp_dir)
        disk = root / "data.img"
        disk.write_bytes(bytes(4 * 1024 * 1024))
        log = root / "serial.log"
        monitor_path = root / "monitor.sock"

        process, monitor = start_qemu(iso, disk, log, monitor_path)
        try:
            wait_for_log(process, log, "C.O.N.D.R user-mode IPC: pong")
            wait_for_log(process, log, "condr:/# ")

            # Ctrl+C with no foreground process must be swallowed by the
            # keyboard layer and leave the shell fully usable.
            send_combo(monitor, "ctrl-c")
            send_line(monitor, "ver")
            wait_for_log(process, log, "C.O.N.D.R. 0.1-dev x86_64")

            # Ctrl+C must signal only the shell's foreground child. The target
            # parks in sleep_ms, so this also proves the wakeup path works.
            send_line(monitor, "spawn sig-target")
            wait_for_log(process, log, "spawned pid=")
            time.sleep(0.3)
            send_combo(monitor, "ctrl-c")
            wait_for_log(process, log, "exit status=130", timeout=30)
            wait_for_log(process, log, "condr:/# ", timeout=30)

            # Storage-backed spawn coverage: load the built-in args ELF from
            # NVMFS and verify that argv/envp were copied onto the System V
            # stack. The program exits with argc, which the shell collects with
            # wait().
            send_line(monitor, "spawn args alpha beta")
            spawn_log = wait_for_log(process, log, "exit status=3")
            if "spawn: pid=" not in spawn_log:
                raise RuntimeError(f"spawn did not report the child pid\n{spawn_log}")
            for expected in ("alpha", "beta", "PATH=/"):
                if expected not in spawn_log:
                    raise RuntimeError(f"spawn lost initial-stack entry {expected!r}\n{spawn_log}")

            # Syscalls 13/14 coverage: the mem program grows the brk heap and
            # touches anonymous mmap pages, which exercises the user page-fault
            # path. Wait for the success marker first, then independently wait
            # for the shell to reap the child with status 0; the child must not
            # merely print the marker and hang or die later.
            send_line(monitor, "spawn mem")
            mem_marker = "C.O.N.D.R user memory: brk/mmap ok"
            mem_log = wait_for_log(process, log, mem_marker, timeout=30)
            marker_end = mem_log.index(mem_marker) + len(mem_marker)
            mem_log = wait_for_log(process, log, "exit status=0",
                                   timeout=30, start=marker_end)
            mem_status_end = mem_log.index("exit status=0", marker_end) + len("exit status=0")
            wait_for_log(process, log, "condr:/# ", timeout=30, start=mem_status_end)

            # Real Ring 3 execution tests: PROT_EXEC runs, while instruction
            # fetch from PROT_READ/PROT_NONE and writes/reads to forbidden
            # mappings must fault with status 128 + 14 without killing QEMU.
            spawn_expect(monitor, process, log, "spawn exec",
                         "C.O.N.D.R user exec: PROT_EXEC ok", 0)
            spawn_expect(monitor, process, log, "spawn exec read",
                         "C.O.N.D.R user exec: trying PROT_READ", 142)
            spawn_expect(monitor, process, log, "spawn exec none",
                         "C.O.N.D.R user exec: trying PROT_NONE", 142)
            spawn_expect(monitor, process, log, "spawn exec write",
                         "C.O.N.D.R user exec: trying write to PROT_READ", 142)
            spawn_expect(monitor, process, log, "spawn exec prnone",
                         "C.O.N.D.R user exec: trying read from PROT_NONE", 142)
            if process.poll() is not None:
                raise RuntimeError("QEMU exited after a user protection fault")

            # Syscall 8 coverage: launch the keyboard demo on demand. It takes
            # focus, reads five characters one at a time and echoes them back.
            send_line(monitor, "kbd-demo")
            wait_for_log(process, log, "kbd-demo: ready")
            send_keys(monitor, "hello")
            wait_for_log(process, log, "kbd-demo: done")
            wait_for_log(process, log, "condr:/# ")

            send_line(monitor, "touch persisted")
            text = wait_for_log(process, log, "created: ")
            match = re.search(r"created: ([0-9a-f]{6})", text)
            if not match:
                raise RuntimeError(f"NVMFS did not print a six-character ID\n{text}")
            object_id = match.group(1)

            send_line(monitor, f"put {object_id} persistent")
            wait_for_log(process, log, "stream written: 10 bytes")
            send_line(monitor, "sync")
            wait_for_log(process, log, "NVMFS snapshot committed")
            stop_qemu(process, monitor)

        except Exception:
            stop_qemu(process, monitor)
            raise

        log.write_text("")
        process, monitor = start_qemu(iso, disk, log, monitor_path)
        try:
            wait_for_log(process, log, "[store] restored snapshot generation")
            wait_for_log(process, log, "C.O.N.D.R user-mode IPC: pong")
            wait_for_log(process, log, "condr:/# ")
            send_line(monitor, f"get {object_id}")
            restored = wait_for_log(process, log, "persistent")
            if "user-mode IPC: pong" not in restored:
                raise RuntimeError(f"Ring 3 IPC smoke test failed\n{restored}")
            send_line(monitor, "check")
            checks = wait_for_log(process, log, "IPC check: 17 passed")
            if "NVMFS check: 6 passed" not in checks:
                raise RuntimeError(f"NVMFS self-test failed\n{checks}")
            send_line(monitor, "test")
            wait_for_log(process, log, "[test] All tests passed!", timeout=120)

            # Deliberate kernel-stack exhaustion must be reported through the
            # double-fault IST handler and halt the machine, not reset it.
            send_line(monitor, "ist-test")
            wait_for_log(process, log, "*** C.O.N.D.R. PANIC ***")
            time.sleep(0.5)
            fault = read_log(log)
            if "Double Fault" not in fault:
                raise RuntimeError(f"stack overflow did not report a double fault\n{fault}")
            if ("Registers:" not in fault or "Call stack:" not in fault
                    or "stack_overflow_trap" not in fault):
                raise RuntimeError(f"panic report lacks registers, stack or symbols\n{fault}")
            if process.poll() is not None:
                raise RuntimeError("QEMU exited after the double fault (possible reset)")
            if fault.count("kernel booting") != 1:
                raise RuntimeError("machine rebooted after the double fault")
            print(f"QEMU integration passed: short ID {object_id}, IPC, Ctrl+C foreground "
                  "SIGINT, disk restore, double-fault IST, and symbol-resolved panic")
        finally:
            stop_qemu(process, monitor)


if __name__ == "__main__":
    try:
        main()
    except Exception as error:
        print(f"QEMU integration failed: {error}", file=sys.stderr)
        sys.exit(1)
