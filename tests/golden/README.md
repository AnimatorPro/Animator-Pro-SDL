# Golden frames

Reference images for tests that check what the application presents.
`tests/golden_frame.h` / `tests/golden_frame.c` hold the harness; the
`test_golden_frame` test covers the harness itself.

## The gate

The gate is `pixi run test`. It configures `_build` with
`-DWITH_ANI=1 -DWITH_POCO=1 -DCMAKE_BUILD_TYPE=RelWithDebInfo` (Ninja; `-O2 -g`
with asserts on), builds and installs into `_install`, then runs
`ctest --test-dir _build --output-on-failure`. `pixi run test-debug` runs the
same suite on the unoptimised build in `_build_debug`; both must pass. At commit a569d9ff, the
commit that added this file, that run covers:

| Directory                                            | Tests |
|------------------------------------------------------|-------|
| `poco/test/` (`POCO_BUILD_TESTS ON`)                 | 165   |
| `poco/` (`poco_generic_hello`)                       | 1     |
| `src/` and `src/test/` (adapter, registration, softmenu) | 14 |
| `src/poekit/` (POE module tests: `poco_colorutl*`, `poco_neg_lib*`) | 6 |
| `tests/` (unit and headless undo/redo tests, `test_golden_frame`) | 25 |

Baseline: **211 tests** on macOS arm64 at a569d9ff. That tree already holds
two Poco commits made just before it: b64cabcc adds `module_get_service_*` (3, in
`poco/test/`) and `test_ani_service_registry` (1, in `tests/`), and 3524c32a
adds `poco_library_scope` (1, in `poco/test/`). Without those five tests the
count is 206 (`poco/test/` 161, `tests/` 24), and 205 without
`test_golden_frame` as well. A later run that reports fewer than the baseline
for its tree means a suite has dropped out of the gate.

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
- `golden_compare_where(f, name, where)` (and `_ex`) compares only the
  pixels where `where[y * width + x]` is non-zero; the legacy-script suite
  passes the picture-class pixels of the screen.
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

## Legacy-script goldens

`tests/test_ui_legacy_scripts.c` runs the scripts in `tests/legacy_scripts/`
with `qrun_pocofile()` in the headless fixture (320x200 screen) and compares
two things per case: the presented frame (`<case>.gfr`) and the text the
script wrote of every value it read back (`<case>.txt`, compared with
`golden_compare_text()`).

**Captured at `c6e5b0e259d9cee41c2a0c050e46dececbfaabca`** on
`feature/obj-painter`, before any of the direct-colour work. At that commit
`src/wndo/`, `src/rastlib/`, `src/pj_sdl/`, `src/menus/`, `src/pocoblit.c`,
`src/pocolibs.c` and `src/pjhigh/cursxlat.c` are the same as on `main`;
`git diff <that commit> -- <those paths>` shows what has changed since.
Regenerate only on a tree where that diff is empty:
`GOLDEN_UPDATE=1 ctest --test-dir _build -R test_ui_legacy_scripts`.

| Golden (`legacy_` + …)                        | Script                                  | Palettes |
|-----------------------------------------------|-----------------------------------------|----------|
| `physical_menus_<pal>`                        | `physical_menus.poc`, 64x48 flic        | 3 |
| `physical_menus_fullscreen_<pal>`             | `physical_menus.poc`, flic the size of the screen (the physical screen is the pencel) | 3 |
| `scroll_step_default`                         | `physical_menus.poc` with `SCROLL_STEP` | default |
| `menu_colors_<pal>`                           | `menu_colors_readback.poc`              | 3 |
| `coltest_<pal>` (text only)                   | `src/poekit/colorutl/COLTEST.POC` unchanged, then `coltest_readback.poc` (colorutl.poe's `GetMenuIndexes`, `GetMenuRGB`) | 3 |

`<pal>` is `default` (Animator's default palette), `grey` (entry i is
(i, i, i)) or `nowhite` (every component below 128, so nothing is near white
and the menu colours fall back to forced-distinct closest indices). Before
each run the test loads the palette and settles the menu colours the way
Animator does when the last menu closes (`find_mucolors` then
`uncheck_mucmap`).

What today's tree reads back, worth knowing when the screen changes:
`GetPixel` over the `printf` line returns the picture under the line (the
colour the script drew there), not the line's own pixels, at both the top
and bottom position.

### The comparison rule for the regression after the change (n-01-09)

- **Frames** are compared only at pixels that are picture class. Pixels of
  Animator's own windows (UI class, such as the `printf` line) are left out,
  because their colours change on purpose. Every picture-class pixel must
  match the golden RGB byte for byte.
- **Read-back text** is compared in full, byte for byte.

### Not captured: cases that depend on the 251-255 override

These need the menu-colour override that the change removes
(obj-painter design, §3A.3a), so no golden exists for them; the suite never
has a menu or requester up while a script runs, so the override is never on:

| Case | Today | After |
|---|---|---|
| `GetMenuColors` from a callback while a requester is up on a palette poor enough for the override (only `UdQnumber`'s update callback) | 251-255 | The forced-distinct closest indices |
| Reading the screen where Animator's own requester is drawn, override on | 251-255 | The legacy closest indices |
| A script's picture pixels in 251-255 while a requester is up on a poor palette | Shown in menu colours | Shown in their own colours |
| A colour above 255 | Truncated to 8 bits | Bit 8 set means a UI colour; other values truncated as before |
