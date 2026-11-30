# Golden frames

Reference images for tests that check what the application presents.
`tests/golden_frame.h` / `tests/golden_frame.c` hold the harness; the
`test_golden_frame` test covers the harness itself.

## The gate

The gate is `pixi run test`. It configures `_build` with
`-DWITH_ANI=1 -DWITH_POCO=1` (Ninja), builds and installs into `_install`, then
runs `ctest --test-dir _build --output-on-failure`. That run covers:

| Directory                                            | Tests |
|------------------------------------------------------|-------|
| `poco/test/` (`POCO_BUILD_TESTS ON`)                 | 161   |
| `poco/` (`poco_generic_hello`)                       | 1     |
| `src/` and `src/test/` (adapter, registration, softmenu) | 14 |
| `src/poekit/` (POE module tests: `poco_colorutl*`, `poco_neg_lib*`) | 6 |
| `tests/` (unit and headless undo/redo tests, `test_golden_frame`) | 24 |

Baseline: **206 tests** on macOS arm64 at the commit that added this file
(205 before `test_golden_frame` was registered). A later run that reports fewer
means a suite has dropped out of the gate.

## Using the harness

```c
GoldenFrame f;
golden_capture_screen(&f);            /* visible screen as RGB */
mu_check(golden_compare(&f, "name") == 0);
golden_frame_free(&f);
```

- `golden_capture_screen()` reads `vb.screen->viscel` and writes
  `rgb = cmap[index]` for each pixel.
- `golden_compare(f, name)` compares byte for byte with
  `tests/golden/<name>.gfr`. On a mismatch it prints the first differing pixel
  (x, y, expected RGB, actual RGB) to stderr and returns non-zero. A missing
  file is a failure. `golden_compare_ex()` returns the same details in a
  `GoldenDiff`.
- `GOLDEN_UPDATE=1` in the environment makes `golden_compare()` write the file
  instead of comparing, and return 0. Example:
  `GOLDEN_UPDATE=1 ctest --test-dir _build -R <test>`. Review the new frames
  (`golden_dump_png()`) before committing them.
- `golden_dump_png(f, path)` writes a PNG through `stb_image_write.h` for a
  person to look at.
- `golden_set_dir()` points names at another directory (the harness's own
  test uses a scratch directory).

## `.gfr` layout

All integers little-endian.

| Offset | Size  | Field                                        |
|--------|-------|----------------------------------------------|
| 0      | 4     | magic `GFR1`                                 |
| 4      | 4     | width, uint32                                |
| 8      | 4     | height, uint32                               |
| 12     | w*h*3 | RGB bytes, rows top to bottom, no padding    |

Nothing follows the pixel data; a reader rejects a file with trailing bytes.
