# AGENTS.md

This file provides guidance to the AI agent when working with code in this repository.

## Project

Repository root == library root — standalone self-diagnosis static library for Loongson LS2K1500 (LoongArch64), Chinese MCUs project (中广核). 目录已去掉一层 `diaglib-1500k/` 嵌套：所有代码、构建与测试都直接位于仓库根目录。 Comments/docs are in Chinese; keep new comments in Chinese.

## Build & test

- Host regression (no board needed, the primary check after any change):
  `make -f Makefile.host test` — compiles and runs all assertions in `main/test_main.c`; exit 0 = all green.
- Same run under sanitizers: `make -f Makefile.host san` (ASan + UBSan, must stay silent).
- Narrowing/sign audit: `make -f Makefile.host strict` (`-Wshadow -Wconversion -Wsign-conversion` per file, zero warnings expected).
- Target static library — locally cross-builds with Arch's `loongarch64-linux-gnu` toolchain (delivered builds use Loongson's `loongarch64-gnu-elf`):
  `cmake -S . -B build-loongarch -DCMAKE_C_COMPILER=loongarch64-linux-gnu-gcc -DCMAKE_ASM_COMPILER=loongarch64-linux-gnu-gcc && cmake --build build-loongarch`
- Board executable (diagnosis static library + main_board linked into ELF/BIN; default minimal bare-metal runtime under `port/board/`):
  `make -f Makefile.board` → `build-board/libdiag1500k.a`, `build-board/diag_board(.bin)`; override `CROSS_COMPILE`/`BOARD_*` for a real BSP.
- `src/asm/*.S` is LoongArch assembly — compiled only in the target build, never in host sim (`DIAG_HOST_SIM=ON` / `-DDIAG_HOST_SIM` excludes it).
- Application entry points: `main/main_host.c` (host sim demo/app, `make -f Makefile.host host`), `main/main_board.c` (board app: boot full diagnosis + periodic `diag_run_step` from idle hook), `main/test_main.c` (regression tests).

## Hard invariants (violations are library defects, checked by test_main.c assertions)

- Run phase (`diag_run_step`, `DIAG_PHASE_RUN`) must be strictly read-only on peripheral registers: zero writes. Any diagnostic slice that writes a register must be marked `boot_only` and only runs in `diag_boot_diag`.
- A single `diag_run_step()` must not exceed the configured time window (`overrun` count must stay 0).
- RAM writes only inside the dedicated `diag_port_t` workspace (backup-modify-restore, content identical afterwards).
- Every functional diagnosis needs proof of both directions in `main/test_main.c` (G section): passes when healthy AND fails with the right `ERR_*` code under fault injection. When adding a peripheral diagnosis, add a host sim device model under `port/host/sim/` and the corresponding pass/fail cases.
- Missing board config item = feature disabled ("缺失"), not a diagnosis error.

## Config layering (don't mix layers)

`include/diaglib/diag_config.h` has three layers: port (`diag_port_t`, OS-dependent), runtime (`diag_config_t`), board (`diag_board_conf_t`, board-dependent). Register addresses/reset values belong in `src/periph/`, never in diag_config.h. `diag_board_conf_t` is versioned by a leading `size` field — append new fields at the end only.

## Docs sync

- `docs/代码清单.xlsx` (需求对照/代码清单) must be updated in the same change whenever a diagnosis item, requirement mapping, or host test case is added/removed.

## Style

- `.clang-format` (LLVM-based, Allman braces, 4-space indent, column 140, aligned consecutive assignments/declarations/macros) — format C with it.
- File headers use the `Filename / Purpose / 合同需求` comment block; keep/extend the `合同需求: R…` requirement tags when touching files, they map to `docs/代码清单.xlsx` 「需求对照」.
- Commits: direct to `master` (no PR flow), concise Chinese messages, e.g. `功能级诊断收尾至 100%：接入调度、写明硬件前提`.
