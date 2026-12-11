# Gate 2 Report: User Mode and Process Management

- **Date:** 2026-12-11
- **Target Phase:** Phase 2 — Processes & System Calls (see `docs/ROADMAP.md`)
- **Build & ISO:** `make clean && make kernel && make iso` (`build/condr.iso`, Limine BIOS/UEFI)
- **Test Runner:** `python3 scripts/test-qemu.py build/condr.iso` + interactive QEMU shell checks (`ver`, `sys`, `ps`, `spawn`, `kill`, `check`, `test`, `kbd-demo`)

## Gate 2 Criteria Check

- [x] **Process lifecycle and resource reclamation:** Implemented process lifecycle states, process termination, exit-status handling, parent-side waiting, and reclamation of process-owned resources. Added regression coverage for orphaned zombie reclamation.

- [x] **Dynamic task management and scheduler integration:** Implemented dynamic task-table management and process-state tracking, including scheduler integration for runnable and blocked tasks.

- [x] **User-mode execution and ELF loading:** Implemented ELF loading and the `spawn(path, argv, envp)` interface, including argument and environment delivery to user programs. Verified with `spawn args alpha beta`, which produced the expected exit status `3`.

- [x] **User memory management and protection:** Implemented `brk`, anonymous `mmap`, user-memory validation, and page-fault handling for invalid user-space accesses. Verified with `spawn mem` (`brk/mmap ok`) and memory-protection test cases.

- [x] **File descriptors and I/O:** Implemented per-process file-descriptor tables and the `open`, `close`, `read`, `write`, and `dup` operations, together with standard input, output, and error descriptors. Verified using `spawn fds`.

- [x] **IPC and blocking operations:** Implemented blocking IPC receive, input and sleep operations, with scheduler integration for waiting tasks. `IPC check: 17 passed`.

- [x] **Signals and interrupt handling:** Implemented basic process signal handling and Ctrl+C support for foreground processes. Verified that Ctrl+C terminates the foreground process with exit status `130` while leaving the shell operational.

- [x] **System-call ABI and return-path validation:** Implemented shared versioned ABI definitions, the `syscall`/`sysret` path, and temporary `int 0x80` compatibility. Added user return-context and memory-permission validation. ABI checks and negative ABI tests passed in CI.

- [x] **Complete automated CI integration:** Kernel compilation, ISO generation, and ABI checks passed. The QEMU integration stage still has a failure in `nvmfs_snapshot_corruption`.

## Attached Screenshots & Evidence

- **Screenshot 1:**
  - Shows the initial system and process-management verification.
  - Documents the kernel environment and process-management state inspected through the interactive shell.
  - ![Gate 2 Screenshot 1](../assets/gate2%281%29.png)

- **Screenshot 2:**
  - Shows user-program execution through the `spawn` interface.
  - Demonstrates argument and environment delivery to a user-mode program using `spawn args alpha beta`.
  - Expected exit status: `3`.
  - ![Gate 2 Screenshot 2](../assets/gate2%282%29.png)

- **Screenshot 3:**
  - Shows user-space memory-management verification.
  - Demonstrates successful `brk` and `mmap` operation through `spawn mem`.
  - Expected test output: `brk/mmap ok`.
  - ![Gate 2 Screenshot 3](../assets/gate2%283%29.png)

- **Screenshot 4:**
  - Shows memory-protection verification.
  - Documents user-space access validation and handling of invalid memory-access test cases.
  - ![Gate 2 Screenshot 4](../assets/gate2%284%29.png)

- **Screenshot 5:**
  - Shows file-descriptor functionality tested from user mode.
  - Demonstrates the `spawn fds` test program and its descriptor operations.
  - ![Gate 2 Screenshot 5](../assets/gate2%285%29.png)

- **Screenshot 6:**
  - Shows IPC verification.
  - Documents the result of the IPC checks: `IPC check: 17 passed`.
  - ![Gate 2 Screenshot 6](../assets/gate2%286%29.png)

- **Screenshot 7:**
  - Shows foreground-process signal handling.
  - Demonstrates Ctrl+C interruption and termination of the foreground process.
  - Expected exit status: `130`.
  - ![Gate 2 Screenshot 7](../assets/gate2%287%29.png)

- **Screenshot 8:**
  - Shows system-call and ABI-related verification.
  - Documents the system-call interface and the corresponding verification performed in QEMU.
  - ![Gate 2 Screenshot 8](../assets/gate2%288%29.png)

- **Screenshot 9:**
  - Shows execution of the kernel test suite using the `test` command.
  - Documents the test output and final completion message: `[test] All tests passed!`.
  - ![Gate 2 Screenshot 9](../assets/gate2%289%29.png)

## CI Verification

The NVMFS snapshot corruption failure identified in the previous CI run has been fixed.

### Root Causes

Two independent issues were identified:

- `nvmfs_snapshot_corruption` used a fixed 64 KiB serialization buffer. Restored built-in files and metadata could increase the serialized snapshot size beyond this capacity.
- `nvmfs::deserialize()` only bounded `stream_bytes`. Corrupting `tag_count` could shift the stream area while still allowing a malformed snapshot to be accepted and replace the live filesystem state.

### Implemented Fixes

- Added `nvmfs::snapshot_size()` to calculate the exact required snapshot capacity.
- Updated the corruption test to allocate a buffer using the calculated snapshot size.
- Strengthened deserialization by requiring an exact snapshot size and canonical contiguous stream offsets.
- Preserved staged node/tag loading so filesystem state is committed only after successful validation.
- Added a valid-snapshot serialization/deserialization round-trip check before corruption testing.

Relevant implementation locations:

- `kernel/fs/nvmfs.cpp:640` — snapshot size calculation.
- `kernel/test/test.cpp:168` — exact-capacity test allocation.
- `kernel/fs/nvmfs.cpp:728` — exact snapshot-size validation.
- `kernel/fs/nvmfs.cpp:753` — canonical stream-offset validation.

### Verification

All verification commands completed successfully:

```bash
make clean && make kernel && make iso && make test
python3 scripts/test-qemu.py build/condr.iso
```

Additional restored-state verification succeeded with:

- 6 extra files.
- 128 metadata tags.

The NVMFS snapshot corruption test now passes with populated filesystem state, including serialization round-trip validation and corruption rejection.

## Notes & Follow-ups

- The fixed-size serialization-buffer limitation was resolved through exact capacity calculation.
- Snapshot deserialization now validates the complete expected layout rather than relying only on the stream-size boundary.
- Staged loading preserves the existing filesystem state until the snapshot has passed validation.
- Valid-snapshot round-trip testing was added before corruption testing.
- Both the kernel test suite and automated QEMU integration suite completed successfully.
- No known Gate 2 verification blockers remain based on the reported test results.

## Verdict

**PASSED** — Phase 2 functionality has been implemented and verified through local QEMU testing, kernel tests, and the automated QEMU integration suite.

The NVMFS snapshot corruption issue identified during the previous CI run has been resolved. Snapshot serialization now uses the exact required capacity, and deserialization enforces strict snapshot-size and stream-layout validation while preserving staged state updates.

All reported verification commands completed successfully.

Gate 2 is **PASSED** — ready to proceed to the next development phase.