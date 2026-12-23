---
name: add-diag
description: Add or extend a diagnostic item in diaglib-1500k following the library's required workflow (periph/feat code, host sim model, pass + fault-injection tests, docs sync). Use when adding a peripheral or functional diagnosis.
---

# Adding a diagnostic item to diaglib-1500k

Work through these steps in order; every deliverable is mandatory.

1. **Diagnosis code**
   - Register-level logic goes in `diaglib-1500k/src/periph/diag_<periph>.c` (chip-level register tables/reset values live here, never in diag_config.h).
   - Functional-level logic goes in `diaglib-1500k/src/feat/diag_feat_<periph>.c`, declared in `src/feat/diag_feat.h`.
   - Register the item with the scheduler so it gets a `diag_item_info_t` entry: set `kind` (`diag_slice_kind_t`) and `boot_only=1` if it writes any peripheral register — run phase must stay read-only.
   - New board-configuration fields: append at the end of `diag_board_conf_t` only (size-versioned struct); missing item = disabled, not an error.

2. **Host sim model** (required so the check runs without a board)
   - Add/extend a device model in `diaglib-1500k/port/host/sim/sim_<dev>.c` following `sim_dev.h`; it must independently count register writes.

3. **Tests in `diaglib-1500k/main/test_main.c`**
   - Prove both directions: healthy path passes, and fault injection fails with the correct `ERR_*` code (G-section pattern).
   - Keep hard-constraint assertions green: zero run-phase peripheral writes, zero window overruns, RAM workspace restored.
   - Run: `make -C diaglib-1500k -f Makefile.host test` — must exit 0.

4. **Docs sync**
   - Update `diaglib-1500k/docs/代码清单.xlsx`: the new file(s) in 代码清单, and the requirement row(s) in 需求对照 (including the host self-test case name).
   - Add/keep `合同需求: R…` tags in the file header comment blocks.

5. **Style**
   - Format touched C files with `clang-format -i` (config: `diaglib-1500k/.clang-format`); comments in Chinese.
