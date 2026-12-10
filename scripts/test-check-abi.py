#!/usr/bin/env python3
"""Negative regression tests for scripts/check-abi.py.

Each case copies the four ABI inputs into a temporary project tree, mutates one
file, and verifies that the checker fails for the intended reason. The real
project must still pass. No working-tree file is modified.
"""

from __future__ import annotations

import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[1]
CHECKER = REPO_ROOT / "scripts" / "check-abi.py"

FILES = [
    Path("include/condr/syscall.h"),
    Path("include/condr/syscall.inc"),
    Path("docs/USER_MODE.md"),
    Path("kernel/arch/x86_64/cpu/syscall.cpp"),
]


def prepare_tree(root: Path) -> None:
    for relative in FILES:
        source = REPO_ROOT / relative
        destination = root / relative
        destination.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(source, destination)


def run_checker(root: Path) -> subprocess.CompletedProcess[str]:
    return subprocess.run(
        [sys.executable, str(CHECKER), "--root", str(root)],
        capture_output=True,
        text=True,
    )


def replace_once(path: Path, old: str, new: str) -> None:
    text = path.read_text(encoding="utf-8")
    if old not in text:
        raise AssertionError(f"mutation anchor not found in {path}: {old!r}")
    path.write_text(text.replace(old, new, 1), encoding="utf-8")


def expect_failure(name: str, mutate, expected: str) -> None:
    with tempfile.TemporaryDirectory(prefix="condr-abi-") as temporary:
        root = Path(temporary)
        prepare_tree(root)
        mutate(root)
        result = run_checker(root)
        if result.returncode == 0:
            raise AssertionError(f"{name}: checker unexpectedly passed")
        output = result.stdout + result.stderr
        if expected not in output:
            raise AssertionError(
                f"{name}: checker failed without {expected!r}\n{output}")
        print(f"ABI negative test passed: {name}")


def case_missing_branch(root: Path) -> None:
    replace_once(
        root / "kernel/arch/x86_64/cpu/syscall.cpp",
        "if (registers->rax == SYS_DUP) {",
        "// SYS_DUP is intentionally missing\n    if (false) {",
    )


def case_duplicate_id(root: Path) -> None:
    replace_once(
        root / "include/condr/syscall.h",
        "#define SYS_DUP                  19",
        "#define SYS_DUP                  18",
    )


def case_comment_only(root: Path) -> None:
    replace_once(
        root / "kernel/arch/x86_64/cpu/syscall.cpp",
        "if (registers->rax == SYS_KILL) {",
        "// SYS_KILL in a comment must not count\n    if (false) {",
    )


def case_nasm_mismatch(root: Path) -> None:
    replace_once(
        root / "include/condr/syscall.inc",
        "%define SYS_READ 17",
        "%define SYS_READ 18",
    )


def case_docs_mismatch(root: Path) -> None:
    replace_once(
        root / "docs/USER_MODE.md",
        "| `SYS_READ` | 17 |",
        "| `SYS_READ` | 18 |",
    )


def case_duplicate_branch(root: Path) -> None:
    path = root / "kernel/arch/x86_64/cpu/syscall.cpp"
    text = path.read_text(encoding="utf-8")
    text += ("\nstatic void duplicate_probe() {\n"
             "    if (registers->rax == SYS_READ) { }\n"
             "}\n")
    path.write_text(text, encoding="utf-8")


def main() -> int:
    with tempfile.TemporaryDirectory(prefix="condr-abi-real-") as temporary:
        root = Path(temporary)
        prepare_tree(root)
        result = run_checker(root)
        if result.returncode != 0:
            raise AssertionError(
                "real project failed ABI check:\n" + result.stdout + result.stderr)
    print("ABI positive test passed: real project tree")

    expect_failure("missing dispatch branch", case_missing_branch, "SYS_DUP")
    expect_failure("duplicate syscall ID", case_duplicate_id, "duplicate syscall ID 18")
    expect_failure("comment-only syscall name", case_comment_only, "SYS_KILL")
    expect_failure("header/NASM mismatch", case_nasm_mismatch, "syscall.inc is stale")
    expect_failure("documentation ID mismatch", case_docs_mismatch, "SYS_READ")
    expect_failure("duplicate dispatch branch", case_duplicate_branch,
                   "duplicate branches")
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except AssertionError as error:
        print(f"ABI checker test failed: {error}", file=sys.stderr)
        sys.exit(1)
