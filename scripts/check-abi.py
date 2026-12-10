#!/usr/bin/env python3
"""Validate the C.O.N.D.R syscall ABI against its single source of truth.

Checks:
  * syscall IDs are unique, explicit and match the frozen baseline;
  * reserved IDs are not assigned;
  * the kernel dispatcher contains a real branch for every implemented ID;
  * dispatcher names only come from active code (comments are ignored);
  * docs/USER_MODE.md documents every implemented ID with the same number;
  * include/condr/syscall.inc (NASM mirror) matches the shared header.

Run with --write to regenerate the NASM mirror from include/condr/syscall.h.
The --root option is used by the regression tests to validate mutated copies
of the project without touching the working tree.
"""

from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[1]

# Frozen IDs. Existing programs depend on these exact numbers.
BASELINE = {
    "SYS_WRITE": 1,
    "SYS_EXIT": 2,
    "SYS_SERVICE_REGISTER": 3,
    "SYS_SERVICE_CONNECT": 4,
    "SYS_SERVICE_ACCEPT": 5,
    "SYS_IPC_SEND": 6,
    "SYS_IPC_RECEIVE": 7,
    "SYS_READ_CHAR": 8,
    "SYS_KBD_FOCUS": 9,
    "SYS_WAIT": 10,
    "SYS_SLEEP_MS": 11,
    "SYS_SPAWN": 12,
    "SYS_BRK": 13,
    "SYS_MMAP": 14,
    "SYS_OPEN": 15,
    "SYS_CLOSE": 16,
    "SYS_READ": 17,
    "SYS_FD_WRITE": 18,
    "SYS_DUP": 19,
    "SYS_KILL": 20,
}

META_NAMES = {
    "SYS_INVALID_ID",
    "SYS_ID_FIRST",
    "SYS_ID_LAST_ASSIGNED",
    "SYS_ID_RESERVED_FIRST",
    "SYS_ID_RESERVED_LAST",
}

DEFINE_RE = re.compile(r"^\s*#define\s+([A-Z][A-Z0-9_]*)\s+(.+?)\s*$")
NUMERIC_RE = re.compile(r"^[0-9A-Za-z_()<>\s+\-*/|&~]+$")
# Matches the actual dispatch comparisons, not identifiers in comments.
BRANCH_RE = re.compile(
    r"\brax\s*==\s*(SYS_[A-Z0-9_]+)|\bcase\s+(SYS_[A-Z0-9_]+)\s*:"
)


def strip_comments(text: str) -> str:
    text = re.sub(r"/\*.*?\*/", " ", text, flags=re.DOTALL)
    text = re.sub(r"//[^\n]*", " ", text)
    return text


def load_defines(path: Path) -> dict[str, int]:
    text = strip_comments(path.read_text(encoding="utf-8"))
    text = text.replace("\\\n", " ")

    values: dict[str, int] = {}
    for line in text.splitlines():
        match = DEFINE_RE.match(line)
        if not match:
            continue
        name, raw = match.group(1), match.group(2).strip()
        if not NUMERIC_RE.match(raw):
            continue
        try:
            value = eval(raw, {"__builtins__": {}}, dict(values))
        except Exception:
            continue
        if not isinstance(value, int):
            continue
        try:
            value = int(value)
        except (TypeError, ValueError):
            continue
        values[name] = value
    return values


def syscall_ids(values: dict[str, int]) -> dict[str, int]:
    return {
        name: value
        for name, value in values.items()
        if name.startswith("SYS_") and name not in META_NAMES
    }


def render_nasm(values: dict[str, int]) -> str:
    lines = [
        "; Generated from include/condr/syscall.h by scripts/check-abi.py.",
        "; Do not edit by hand; run scripts/check-abi.py --write after changing",
        "; the shared header.",
        "",
    ]
    for name in sorted(values):
        lines.append(f"%define {name} {values[name]}")
    lines.append("")
    return "\n".join(lines)


def dispatcher_branches(text: str) -> list[tuple[str, int]]:
    stripped = strip_comments(text)
    branches: list[tuple[str, int]] = []
    for match in BRANCH_RE.finditer(stripped):
        name = match.group(1) or match.group(2)
        if not name:
            continue
        line_start = stripped.rfind("\n", 0, match.start()) + 1
        indent = len(stripped[line_start:match.start()]) - len(
            stripped[line_start:match.start()].lstrip())
        branches.append((name, indent))
    return branches


def check_dispatcher(path: Path, values: dict[str, int], errors: list[str]) -> None:
    text = strip_comments(path.read_text(encoding="utf-8"))
    if re.search(r"(?:constexpr|#define)\s+[^;\n]*\bSYS_", text):
        errors.append("syscall.cpp defines syscall IDs locally; include the shared header")

    if re.search(r"\brax\s*==\s*\d", text):
        errors.append("dispatcher compares raw syscall numbers instead of SYS_* IDs")

    branches = dispatcher_branches(text)
    seen: set[tuple[str, int]] = set()
    duplicates: set[str] = set()
    for name, indent in branches:
        # A syscall may have a nested follow-up comparison at deeper
        # indentation; only two branches at the same dispatch level are a
        # duplicate. The negative test appends a same-indent comparison.
        key = (name, indent)
        if key in seen:
            duplicates.add(name)
        seen.add(key)

    names = {name for name, _ in branches}
    if duplicates:
        errors.append(
            "dispatcher contains duplicate branches for: " + ", ".join(sorted(duplicates)))

    expected = set(syscall_ids(values))
    missing = sorted(expected - names)
    if missing:
        errors.append("dispatcher has no branch for IDs: " + ", ".join(missing))
    unknown = sorted(names - expected)
    if unknown:
        errors.append("dispatcher uses undefined IDs: " + ", ".join(unknown))


def check_docs(path: Path, values: dict[str, int], errors: list[str]) -> None:
    text = path.read_text(encoding="utf-8")
    documented: dict[str, int] = {}
    row_re = re.compile(r"^\|\s*`?(SYS_[A-Z0-9_]+)`?\s*\|\s*(\d+)\s*\|", re.MULTILINE)
    for name, raw in row_re.findall(text):
        documented[name] = int(raw)
    expected = syscall_ids(values)
    for name, value in expected.items():
        if name not in documented:
            errors.append(f"USER_MODE.md does not document {name}")
        elif documented[name] != value:
            errors.append(
                f"USER_MODE.md documents {name} as {documented[name]}, header has {value}")
    for name in documented:
        if name not in expected:
            errors.append(f"USER_MODE.md documents unknown syscall {name}")


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--root", type=Path, default=REPO_ROOT,
                        help="project root to validate (defaults to this repository)")
    parser.add_argument("--write", action="store_true",
                        help="regenerate include/condr/syscall.inc")
    args = parser.parse_args()

    root = args.root.resolve()
    header = root / "include" / "condr" / "syscall.h"
    nasm_inc = root / "include" / "condr" / "syscall.inc"
    doc = root / "docs" / "USER_MODE.md"
    dispatch = root / "kernel" / "arch" / "x86_64" / "cpu" / "syscall.cpp"

    errors: list[str] = []
    if not header.is_file():
        print(f"ABI CHECK FAILED: missing header {header}", file=sys.stderr)
        return 1
    values = load_defines(header)
    ids = syscall_ids(values)

    if not ids:
        errors.append("no syscall IDs found in the shared header")

    for name in ("SYSCALL_ABI_VERSION_MAJOR", "SYSCALL_ABI_VERSION_MINOR",
                 "SYSCALL_ABI_VERSION"):
        if name not in values:
            errors.append(f"missing ABI version definition {name}")
    if values.get("SYSCALL_ABI_VERSION_MAJOR") != 1:
        errors.append("SYSCALL_ABI_VERSION_MAJOR changed from 1")
    if values.get("SYSCALL_ABI_VERSION_MINOR") != 0:
        errors.append("SYSCALL_ABI_VERSION_MINOR changed from 0")
    if values.get("SYS_INVALID_ID") != 0:
        errors.append("SYS_INVALID_ID must remain 0")
    if values.get("SYS_ID_FIRST") != 1:
        errors.append("SYS_ID_FIRST must remain 1")

    seen: dict[int, str] = {}
    for name, value in ids.items():
        if value in seen:
            errors.append(f"duplicate syscall ID {value}: {seen[value]} and {name}")
        seen[value] = name
        if not (values.get("SYS_ID_FIRST", 1)
                <= value <= values.get("SYS_ID_LAST_ASSIGNED", 20)):
            errors.append(f"{name}={value} is outside the implemented ID range")

    for name, expected in BASELINE.items():
        if name not in values:
            errors.append(f"missing baseline syscall {name}")
        elif values[name] != expected:
            errors.append(f"{name} changed from {expected} to {values[name]}")

    extra = sorted(name for name in ids if name not in BASELINE)
    if extra:
        errors.append("syscall IDs are missing a baseline entry: " + ", ".join(extra))

    reserved_first = values.get("SYS_ID_RESERVED_FIRST", 21)
    reserved_last = values.get("SYS_ID_RESERVED_LAST", 63)
    if values.get("SYS_ID_LAST_ASSIGNED", 20) >= reserved_first:
        errors.append("assigned and reserved syscall ID ranges overlap")
    for name, value in ids.items():
        if reserved_first <= value <= reserved_last:
            errors.append(f"{name}={value} reuses a reserved ID")

    if dispatch.is_file():
        check_dispatcher(dispatch, values, errors)
    else:
        errors.append(f"missing dispatcher {dispatch}")

    if doc.is_file():
        check_docs(doc, values, errors)
    else:
        errors.append(f"missing documentation {doc}")

    rendered = render_nasm(values)
    if args.write:
        nasm_inc.parent.mkdir(parents=True, exist_ok=True)
        nasm_inc.write_text(rendered, encoding="utf-8")
        print(f"wrote {nasm_inc.relative_to(root)}")
    elif not nasm_inc.is_file():
        errors.append(f"missing {nasm_inc}; run scripts/check-abi.py --write")
    elif nasm_inc.read_text(encoding="utf-8") != rendered:
        errors.append(
            "include/condr/syscall.inc is stale; run scripts/check-abi.py --write")

    if errors:
        for error in errors:
            print(f"ABI CHECK FAILED: {error}", file=sys.stderr)
        return 1

    version = f"{values['SYSCALL_ABI_VERSION_MAJOR']}.{values['SYSCALL_ABI_VERSION_MINOR']}"
    print(f"ABI check passed: {len(ids)} syscalls, version {version}, "
          f"IDs {values['SYS_ID_FIRST']}-{values['SYS_ID_LAST_ASSIGNED']}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
