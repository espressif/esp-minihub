---
name: minihub-host
description: Develop MiniHub Host firmware products (application folder, Kconfig, JSON seeds, radio stacks, OEM copy). Use when the user changes Host, app_main, partitions, sdkconfig features, adapters.json, outbound HTTP/TLS clients, or copies a new product from minihub; also when serial logs show `Connection failed, sock < 0` or `Failed to open a new connection`, console web assets do not update after app-flash, a serial port is busy during a flash, a Matter-stub build is needed, web console sessions appear to evict each other, or LCD UI styles / ui_styles packs / shell layout / active.json need editing.
---

# MiniHub Host

## Read first

- `AGENTS.md`
- For Web console, LCD layout, style, or runtime UI changes, check affected
  interactive demos against [Interactive HTML UI parity](../minihub-docs/SKILL.md#interactive-html-ui-parity-required).
  If demo changes are outside the requested scope, report any mismatch instead of editing docs.
- `docs/en/quick_start/getting_started.rst` + `docs/en/products_and_field/host_customization.rst`

## Product layout

- Product = `application/<app>/` (`-app` / `MINIHUB_APP`).
- Shared Core = `components/minihub_*` and bundled adapters in `components/minihub_protocol_adapters/`. Product import: `cmake/minihub_bundle/minihub_import.cmake` + `minihub_register_kconfig()`. One-yml: `path: …/cmake/minihub_bundle`.
- Seeds: `application/<app>/configs/{adapters,rules,scenes}.json` else repo `configs/`.
- Manifest: `application/<app>/manifest.yml` extends `configs/minihub_manifest.yml` `_host_base` — **single source of truth** for `board:`, `features:`, component/adapter dependencies, `store_preinstall`, `partition_table` (no `configs/sdkconfig/app.yml`, no `sdkconfig_features:`).
- Board/feature variants: `application/<app>/configs/sdkconfig/variants/*.yml` contain only `board:` + `features:` overlays; `tools/apply_sdkconfig_variant.sh <variant>` updates those two keys in place via `tools/apply_variant_overlay.py` (preserving other keys/comments) and clears stale `sdkconfig`; `tools/build_firmware.py`, `tools/sync_host_manifest.py`, `tools/compose_sdkconfig.py` and `docs/_extensions/minihub_kconfig.py` all read `manifest.yml`.
- Device UI catalog: `components/minihub_device_widget/model/*.csv` (the closed widget set is `model/ui_elements.csv`, plus the legacy aliases `gen_device_widget.py` still maps — look them up there, don't recite them here) → runtime `/data/config/devices.csv`. Core stays type-agnostic (`minihub_point_t`; one device = one point, params in `props.params`).

## Host vs Store (do not confuse)

| In Host | Via Store `.mhub` |
|---------|-------------------|
| Core, Web, device-widget catalog | L1 pack / L2 JS / L3 native modules |
| Bundled adapters (Zigbee / BLE Mesh / Matter / MQTT / Modbus, …) | Vendor / demo plugins |

- Do **not** add vendor cloud adapters or demo plugins to Host `require`.
- Public `application/minihub` uses `store_preinstall: []`. Optional factory ids resolve under `examples/plugins/<id>/` **or** `MINIHUB_PLUGIN_DIRS`.
- Standalone demos live in `examples/plugins/` — not Host builtin.

## RainMaker Entertainment standard params

The RainMaker-facing media schema is the official ESP RainMaker **Entertainment**
standard. Its parameter names/types belong to the RainMaker cloud protocol and
must NOT leak into the generic device catalog (`components/minihub_device_widget/model/*.csv`),
which describes the hub point's real command vocabulary (`play_prev` / `play_pause`
/ `play_resume` / `play_next` / `mute` / `unmute` / `volume` / `playing` / `muted`)
and is shared with the web console + rules editor.

Keep the translation in the **conversion layer** (`components/minihub_rainmaker/rainmaker_bridge.c`):
`create_speaker()` registers the official RM params, `speaker_write()` maps RM writes
→ hub commands, `report_speaker()` maps hub state → RM params.

| Official RM param | Type / UI | Hub command / state |
|---|---|---|
| `esp.param.media-activity-control` | String dropdown (play/pause/next/previous) R/W | → `play_resume`/`play_pause`/`play_next`/`play_prev` |
| `esp.param.media-playback-state` | String dropdown (play/pause/stop) **R (read-only)** | ← hub `playing` |
| `esp.param.media-activity-state` | String dropdown (active/inactive) **R (read-only)** | ← hub `playing` |

> **Deviation from the official doc:** the ESP RainMaker docs mark all three media
> params `Read/Write`, but `media-playback-state` / `media-activity-state` are
> device-reported *status* (← hub `playing`), so we register them as
> `PROP_FLAG_READ` only. `media-activity-control` is the writable command channel.
> Treating the state params as writable only created a no-op write that the cloud
> echoed back as success while the device state never changed.
| `esp.param.volume` | Float slider 0–20 step 1 R/W | ↔ hub `volume` (0–100, ÷5) |
| `esp.param.mute` | Bool toggle R/W | → `mute`/`unmute`; ← hub `muted` |

Reference (official standard types):
https://docs.rainmaker.espressif.com/docs/dev/firmware/fw_usage_guides/custom-types-standard-types

### RainMaker slider bounds rule

**Every `ESP_RMAKER_UI_SLIDER` param must carry min/max/step bounds** via
`esp_rmaker_param_add_bounds()`, or the RainMaker app renders the control wrong
(empty/missing slider). This applies to ALL slider creation paths in
`components/minihub_rainmaker/rainmaker_bridge.c`, not just the speaker `volume`:

- `rm_add_params()` — light params (`brightness`/`cct`/`hue`/`saturation`/`intensity`).
- generic param create — the `slider` widget and the numeric (`cJSON_IsNumber`) fallback.

A `rm_effective_slider_bounds(has, mn, mx, st, cur, &emin, &emax, &estep)` helper
derives guaranteed-valid bounds: prefer catalog min/max/step when present; if step
is omitted use `step = range/100` (always `<` range and `>0`, so RainMaker-legal);
if no bounds at all, use `0..cur` (keep the current value in range) with
`step = range/100`. Always call `esp_rmaker_param_add_bounds()` right after
`esp_rmaker_param_add_ui_type(..., ESP_RMAKER_UI_SLIDER)` — never gate it behind a
`has_bounds && (mx > mn || st > 0.0)` guard that can silently skip it.

## LCD UI styles (runtime packs)

Product with LCD: `application/minihub_lcd` (`CONFIG_MINIHUB_LCD_UI=y`). Ordinary `application/minihub` has no LCD recipe.

### Trees

| Where | Layout |
|-------|--------|
| Source | `components/minihub_lcd/ui_styles/_shared/` (fonts, icons, i18n) + `ui_styles/<style>/` (screens, theme, flows, `manifest.json`, `root.json`, `ui_contract.json`) |
| On device (`/data/ui`) | `shared/` + `styles/<style>/` + `active.json` `{ "style", "version", "shared_version" }` |
| Store deploy | `LCD_UI/_shared/v<ver>/` + `LCD_UI/<style>/v<ver>/` (design-panel baseline) + `LCD_UI/<style>/v<ver>/<W>x<H>/` panel variants (staged by `tools/minify_lcd_ui_assets.py --style … --panels …`); `GET /api/ui?style=<id>&panel=<W>x<H>` picks the matching style/panel tree, baseline fallback |

CMake packs via `minify_lcd_ui_assets.py --src … --shared … --dst … --style <id> --ui-version …`. `root.json` shared asset paths are rewritten to absolute `/data/ui/shared/...` for Brookesia.

### layout ≠ style

`minihub_lcd_app.cpp` branches on **shell layout** from `manifest.json` → `shell.layout` (`sidebar` / `bottom` / `grid`), loaded at boot from `active.json` + that style's manifest — **not** on the style id string.

| `shell.layout` | C chrome (examples) |
|----------------|---------------------|
| `grid` | Top channel bar, 2×2 home device grid |
| `bottom` | Top-bar overlay, 4-col home row |
| `sidebar` | Classic left rail |

- **Same-layout skin** (new id, same contract/view ids, `layout` already supported) → JSON (+ optional OTA pack) only; **do not** edit C.
- **Kconfig (three knobs)**:
  - `MINIHUB_LCD_UI_PACK_*` (multi): styles minified into `/data/ui/styles/<id>/`.
  - `MINIHUB_LCD_UI_DEFAULT_*` (single, ⊆ PACK): first-boot `active.json` + factory shell/theme headers.
  - `MINIHUB_LCD_UI_CONTRACT_*` (multi, `depends on !PACK_*`): not on image, but merged into the **union** `ui_contract.gen.h` for OTA/Store prep.
- **New layout or style-only chrome/behavior** → edit C (+ `ui_contract.json` → union generator).
- A new style needs: `ui_styles/index.json`, PACK/DEFAULT/CONTRACT Kconfig entries, CMake `if(CONFIG_MINIHUB_LCD_UI_PACK_*)` lists in `components/minihub_lcd/CMakeLists.txt` + both `main/CMakeLists.txt`, and `ShellLayoutTest::test_standby_clock_enabled_for_shipped_styles`. `tools/pack_store_resources.py --all-ui-styles` / `deploy.sh` read `index.json`.

Compile-time: **union** of PACK ∪ CONTRACT contracts → `ui_contract.gen.h` (DEFAULT first: its paths win; other styles only add missing keys); DEFAULT style → `lcd_shell_layout.gen.h`. Runtime overlay wins for shell geometry/theme when `/data/ui` packs are present; path remap on style switch is reserved.

### theme.json paints the chrome

What a JSON document cannot carry — home/device tiles, dropdown popups, the rename
keyboard, the web QR frame — is drawn by the firmware, and it reads
`s_shell.theme`: `tools/gen_lcd_shell_layout.py` emits `LCD_THEME_*` from the selected
style's `constants/theme.json`, and `lcd_ui_load_active_and_shell()` re-reads that file
from the flashed pack, so an OTA skin changes colour without a rebuild. The idle
standby clock is `screens/standby.json` (not in `flows/main.json`); C mounts it with
`push_transient_screen` on `GuiLayer::Top` and binds labels / net icons. Geometry is
JSON: `manifest.json` → `standby.panel {x,y,w,h}` (and the matching root
`screens/standby.json` `placement`) → `LCD_STANDBY_X/Y/W/H` / runtime
`s_shell.standby_*`; after push, C pins the native object to that box — do not hardcode
display resolution. Roles:
`bg sidebar card card2 border text muted dim accent accent2 ok warn bad`, plus
`standby_bg / standby_accent / standby_text / standby_muted / standby_ok` for a style
whose screen-off panel is its own surface (a light pack may keep a dark clock).
Optional chrome (omit → fallback): `weather` (←warn), `badge_weather/scene/rule`
(←accent/accent2/accent), `badge_idle` (←dim), `tone_brightness/cct/volume/hue`,
`chip` / `chip_border` (←card2/border), `on_accent` (←#ffffff). Used by bottom
status bar, grid channel bar, badges, slider tones. New C paint uses
`lv_color_hex(s_shell.theme.<role>)` — a literal there silently forces a dark style
onto a light panel.

The firmware also re-sizes the home / device tile grid, and that shape is declared in the
same place: `manifest.json` → `shell.device_grid {cols, rows, tile_h, gap, row_gap}` →
`LCD_SHELL_DEVICE_*` → `shell_device_cols() / shell_device_tile_h() / shell_device_block_h() /
shell_device_gap()`. Do not add a `shell_is_bottom()` branch there — the per-layout defaults
reproduce the old numbers, so a style that draws 4 across says so instead of inheriting 2.

Firmware-painted chrome is pack-declared in `manifest.json` → `gen_lcd_shell_layout.py`
→ `lcd_shell_layout.gen.h` / runtime `s_shell.*`:
- `shell.bottom_status_bar` (layout `bottom`) — outer chips + `clock`/`weather` inner geoms
- `shell.channel_bar` (layout `grid`) — height/chips + `nav[]` (DEFAULT tables in gen.h)
- `shell.status_strip` — sidebar strip pill geometry/fonts when `h > 0`
- `shell.overview_metrics` / `overview_badges` — metric fonts/slots + scene glyphs + `icons.*.parts` pixel blocks
- `shell.web_qr` / `map_canvas` / `floating_keyboard` — overlay sizes
- `shell.pager.stations` — swipe order + next/prev; C builds `nav_<to>_from_<from>`
- `shell.store_sections` — store list section count (`LCD_SHELL_STORE_SECTIONS_MAX` array ceiling)
- `shell.wifi_icon_src` — Wi-Fi `.inc` source size for LVGL scale; art itself stays firmware `.inc`
- `shell.channel_bar.eth_draw` — drawn RJ45 jack geometry (grid channel bar)

Omit a screen from `channel_bar.nav[]` to hide that channel button. Screen id
comparisons use `LCD_SCREEN_*` from `ui_contract` `enums.screens`. Detail/media
button **size/radius** stay in JSON templates — `apply_button_chrome_at` only
paints theme colors for on/off.

### Capability checklist (C vs pack)

Source of truth: `components/minihub_lcd/ui_styles/capabilities.json` — per
`shell.layout` which chrome the firmware paints, which manifest/theme keys are
required, which theme keys are optional (with fallbacks). Companion checker:

```bash
python3 tools/check_lcd_ui_capabilities.py --style aurora
python3 tools/check_lcd_ui_capabilities.py --all
python3 tools/check_lcd_ui_capabilities.py --all --json   # machine-readable
```

Exit `1` lists **required** gaps (pack files, theme required colors, unknown
layout, `ui_contract` macros the firmware reads but the style never declared).
Missing optional theme keys print as warnings only (unless `--strict-optional`).

### Verify

```bash
python3 tools/check_lcd_ui_capabilities.py --styles aurora
python3 tools/gen_lcd_ui_contract.py --styles aurora,cobalt,halo,obsidian --out /tmp/ui_contract.gen.h
MINIHUB_LCD_UI_STYLE=aurora  python3 tools/test_lcd_ui_contract.py
MINIHUB_LCD_UI_STYLE=obsidian python3 tools/test_lcd_ui_contract.py
MINIHUB_LCD_UI_STYLE=halo     python3 tools/test_lcd_ui_contract.py
python3 tools/pack_store_resources.py --out-dir /tmp/ci_deploy --all-ui-styles
./tools/build_firmware.py -app minihub_lcd build
# UI JSON lives in storage littlefs — not app alone:
./tools/build_firmware.py -app minihub_lcd -p /dev/cu.usbserial-210 app-flash storage-flash
```

Boot log should show `LCD UI active style=<id> layout=<0|1|2> root=/data/ui/styles/<id>/root.json` then shell/cards ready. Prefer `app-flash`+`storage-flash` over full `flash` so `/data` account state is kept.

## Plugins vs Host build

| Goal | What to do |
|------|------------|
| Pull extra sources into configure | `export MINIHUB_PLUGIN_DIRS="$PWD/examples/plugins"` **before** `./tools/build_firmware.py modules` (`:`/`;` separated). Read at configure time only. Host `build` does not compile those plugins. |
| Ship `.mhub` to LAN Store | After an L1/L2 pack: `$MINIHUB_PLUGINS_DEPLOY_DIR` (default `~/workspace/minihub_store`) has `Stores/Common/<id>/`. A native module is not published there. Serve the deploy root with `python3 tools/store_server.py`. |
| Rebuild all L3 `.so` | `./tools/build_firmware.py modules` |
| Rebuild one L3 `.so` | `./tools/build_firmware.py module <id>` |
| Re-wrap existing L3 ELF | `./tools/build_firmware.py pack <id>` |
| Factory-flash a module | App `manifest.yml` `store_preinstall: [<id>]` then rebuild/flash. Does not replace Store install. Public product stays `[]`. |

L1/L2: no Host link step — `python3 tools/pack_store_module.py pack <id>` then `sync_store_catalog.py`. L3: `./tools/build_firmware.py module <id>` produces `application/<app>/build/modules/libadapter_<id>.so`; `./tools/build_firmware.py pack <id>` wraps MHMD `build/<id>.so` into `.mhub`. Details: `.agent/skills/minihub-plugin-l{1,2,3}/`.

## Workflow

1. Copy `application/minihub` → `application/<new>` only if creating a new product.
2. Edit **app** `manifest.yml` / `configs/sdkconfig/app.yml` / JSON seeds. Touch `_host_base` only for all products.
3. `MINIHUB_APP=<app> python3 tools/sync_host_manifest.py`
4. Build (IDF ~6.2, `esp32s31`):

```bash
export IDF_PATH=/path/to/esp-idf-v6.2
# source "$IDF_PATH/export.sh"
./tools/build_firmware.py -app minihub zigbee ble_mesh build
```

`thread` and `zigbee` cannot be combined. Matter needs `ESP_MATTER_PATH`.

## Bench traps

| Symptom | What is actually going on |
|---------|---------------------------|
| Edited `components/minihub_web/web/**`, ran `app-flash`, browser still shows the old console | The console's JS/CSS ships in the **`modstore`** littlefs partition (`application/minihub/main/CMakeLists.txt`, `littlefs_create_partition_image(modstore …)`), and `app-flash` writes only the app. Flash `modstore-flash`, or hot-push one file: `curl -X PUT http://<hub>/api/dev/web/js/<file>.js --data-binary @components/minihub_web/web/js/<file>.js`. Prove which build is live from `window.mhWebBuild` in `web/js/boot.js` — bump that marker with every JS change, and hard-refresh after. |
| Two console clients keep logging each other out, or an auth test says the opposite of the code | Web auth holds **one** session slot (`s_sess_hex` in `components/minihub_auth/minihub_auth.c`): the newest login invalidates every other cookie. `Authorization: Bearer <CONFIG_MINIHUB_WEB_LOGIN_AUTH_TOKEN>` bypasses sessions entirely, so a curl+Bearer probe never observes eviction. Idle 300 s slides on document loads and writes only; absolute cap 8 h. |
| Need a build where `minihub_matter` compiles `matter_stub.c` while `CONFIG_MINIHUB_MATTER_ADAPTER=y` | `build_firmware.py` cannot produce it: `ensure_matter_stack()` re-adds the `matter` stack whenever that Kconfig is on, and `MINIHUB_BUILD_MATTER` is derived from the stack list, so a CLI/`env` value is overwritten. Run `idf.py build` directly with `MINIHUB_BUILD_MATTER=0` and no `ESP_MATTER_PATH` (what CI does) — that is also the only configuration that links `matter_stub.c`, so every symbol callers outside the component use must exist there. |
| Reporting a build or test result | `cmd > log 2>&1; tail log` reports `tail`'s status, and a trailing `grep` returns 1 when it matches nothing — both look like the build's verdict. Use `cmd > log 2>&1; rc=$?; … ; exit $rc` and quote the recorded `rc`. |
| Console assets look unrefreshed after a flash | Console JS/CSS lives in `modstore`, device runtime state lives in `storage`: `./tools/build_firmware.py … flash` (no scope) writes `storage.bin` too and **wipes `/data`** — `adapters.json`, commissioned Matter rows, everything. Use `app-flash` / `modstore-flash` to keep `/data`; an empty point list plus a seed-shaped `adapters.json` right after a full flash is that wipe, not a regression. |
| Trying to measure cold vs cached asset load in the browser | A `/web/...js?cb=1` cache-buster **404s** (the handler matches the full URI, query included), and an in-page `fetch(..., {cache:'default'})` "warm" pass is a memory-cache hit, not an `If-None-Match` round-trip. Measure with curl and an explicit `If-None-Match` header; read the browser truth from `performance.getEntriesByType('resource')` — `transferSize` ~300 B with a full `encodedBodySize` is a real 304. |
| Run any subcommand with `matter` in the stacks and it aborts at once: `ESP_MATTER_PATH not found: …` | `tools/build_firmware.py` (`matter_env_exports`) hardcodes a default Matter checkout under `../esp-idf/mesh_lite_*/examples/matter_bridge/root/esp-matter`, and the single call site that extends the command shell with it is not inside the `build` branch — so `build`, `flash` and `dev_sync` all die there when the tree is gone. It is an environment error, not a code error. `export ESP_MATTER_PATH=<your esp-matter checkout>` (the one with `export.sh` + `connectedhomeip/connectedhomeip`) first. |
| `Could not open …/cu.usbserial-…: Resource busy` | The human's serial monitor owns the port. `lsof /dev/cu.usbserial-110` before flashing; ask, never kill it, and never leave your own `serlog`/monitor capture holding a port someone else needs. |
| Called `esp_matter::controller::send_subscribe_attr_command()` / `send_read_attr_command()` and no value ever arrives | Those convenience wrappers build the command with every callback `nullptr` (`esp_matter_controller_subscribe_command.cpp:246-248`), so the report path cannot exist. Use the `subscribe_command` / `read_command` constructors directly and pass your own `attribute_data_cb`. |
| Crash / heap corruption a few seconds after a Matter subscribe or read | `read_command` and `subscribe_command` own themselves: deleted in `OnDone`, in the connect-failure callback, and inside `send_command()` on its failure paths. Never keep the pointer after `send_command()`, and remember its `ESP_OK` means only "handed to CHIP" — surface it as `ESP_ERR_NOT_FINISHED`, not as delivery. |
| Re-arming a Matter subscription from a poll loop, and the card goes wrongly offline / leaks | `minihub_matter_subscribe_node()` only short-circuits while the node is **live**; re-sending an arm that is still in flight leaks the previous command and lets the terminated callback clear liveness on the wrong row. Read liveness back and pace retries with a per-node backoff. |
| A Matter card reads `online` with a stale value and you conclude reporting works | `online` for a Matter row is `minihub_matter_ready()` (commissioner up), not the device answering, and `/api/command` writes the value optimistically. The only report evidence is `subscriptions[].reports` rising in `GET /api/matter/status`; `ESP_OK`/`result: ok` from an invoke submit proves nothing. |
| Edited an LCD UI JSON to hide a node (`"hidden": true`) and it still shows on boot, with no log line at all | esp-brookesia reads `hidden` **only inside `commonProps`** (`brookesia_gui_interface/src/parser_node.cpp:868`) and `CommonProps.hidden` defaults to `false` (`include/brookesia/gui_interface/document.hpp:87`). A top-level `hidden` is not rejected, it is silently dropped, so a full-screen overlay mounts visible and covers its own screen. Same rule for `disabled clickable scrollable pressLock angle zoom pivotX pivotY`. `tools/test_lcd_ui_contract.py::CommonPropsSchemaTest` now fails the build on it. |
| `set_binding_value(doc, path, key, value)` returns void, logs one warning, and the widget never changes | It applies **only through a `bindings` declaration on that node**: the loop matches `update.key` against `record->node().bindings` values (`runtime_binding.cpp:953-984`) and there is no property-path fallback. A node with no `bindings` map gets `"Binding update path exists but no binding declaration matched key"` and nothing is applied. Declare `"bindings": {"dropdownProps.options": "tz.options"}` in the JSON and write the **key** (`tz.options`) from C++, never the property path. |
| A `dropdownProps.options` (or any string-array) binding is rejected even though the JSON declares it | Array-valued bindings are parsed by `parse_string_array_from_store_string()` (`runtime_subtree.cpp:754-772`), which requires a **JSON array string** — `"a\nb"` fails with `"string array must be a JSON array"`. Build it with `cJSON_PrintUnformatted()`. Integer bindings (`…selectedIndex`) go through `std::from_chars`, so a plain decimal string is correct there. |
| An LCD action fired from a *different* screen than the one owning the overlay silently does nothing | Screens are per-document nodes; a screen flow hides the inactive screen, and unhiding a **descendant** does not unhide its ancestor. An overlay must exist on every screen that can raise it (hence `/store/confirm_modal` next to `/system/confirm_modal`, resolved through `current_screen()`). |
| Built `-app minihub_lcd` and the binary is still the 47-line stub, or `esp-lvgl` never appears in the size report | `feature/lcd.defaults` historically set `CONFIG_MINIHUB_LCD_UI=n` — the same file that "configures" the LCD turns it off. Check `CONFIG_MINIHUB_LCD_UI=y` in the composed table with `python3 tools/test_lcd_recipe.py`. `application/minihub` has no LCD recipe. |
| New LCD skin but agent rewrote `minihub_lcd_app.cpp` | Same-layout skins do not need C. Branching is `shell_is_grid()` / `shell_is_bottom()`, not `style_id == "…"`. Only a new layout or new chrome needs C. |
| Style passes `test_lcd_ui_contract.py` but `idf.py build` dies on an undefined `LCD_VIEW_*` | Every suite check runs declared → present; nothing used to check the firmware's macros are declared, and `ui_contract.gen.h` has no `#ifdef` fallback. `test_firmware_macros_all_resolve` now covers it per style. Measured 2026-12-08: obsidian and aurora resolve, `halo` is missing 4 (store uninstall), `cobalt` 124 — those two do not build, and CI's `check:lcd_contract` runs the default style (`halo` via `DEFAULT_STYLE` in `tools/lcd_ui_style.py`). `cobalt`'s contract still declares views/actions its older screens lack, so `MINIHUB_LCD_UI_STYLE=cobalt` fails the coverage tests until the contract or screens are reconciled. |
| Flashed app only; board still shows old LCD screens / wrong style tree | UI JSON is in the **storage** littlefs image (`minify_lcd_ui_assets.py` → `/data/ui/...`). Use `storage-flash` (with `app-flash` if firmware changed). |
| Boot looks for `/data/ui/root.json` or a flat style tree | Current layout is `/data/ui/styles/<id>/root.json` + `/data/ui/shared/` + `active.json`. Rebuild storage after minify/CMake changes. |
| `lv_fs_memfs.c:52: error: #error "Invalid drive letter"` while building the LCD stack | `CONFIG_LV_USE_FS_MEMFS=y` was on but `CONFIG_LV_FS_MEMFS_LETTER` was never set, and its Kconfig default is `0`. The recipe sets `65` for STDIO/POSIX/DEFAULT; MEMFS needs its own letter (`77` = `M`). |
| LCD build dies inside `esp_board_manager` on `SOC_ADC_CHANNEL_NUM` undeclared | The korvo1 board declaration ships an `adc_oneshot` peripheral, so `periph_adc.c` gets compiled by `CONFIG_ESP_BOARD_PERIPH_ADC_SUPPORT`, and the pinned esp32s31 `soc_caps.h` has no such macro. `-a/--amend` cannot fix it (it only merges and appends, never removes); the product override under `application/minihub_lcd/boards/esp32_s31_korvo1/` drops the peripheral. Confirm which board was used from the `# Source:` line in `board_manager.defaults`. |

## HTTP URI handlers must not block

Every `httpd` URI handler runs on the **httpd task**. Any blocking I/O inside a
handler (network via `esp_http_client` / `http_get_*` / `httpd_req_recv`-driven
external fetches, long flash writes, large downloads) freezes that task, so
**every other request — including `POST /api/system/reboot` — is queued until the
call returns**. A bad/unreachable deploy URL turns this into a multi-second stall
that repeats on every poll (this was the root cause of "reboot takes ~70 s").

Rule: **do blocking work off the httpd task.** Established pattern (see
`handle_api_store_refresh` / `minihub_store_refresh_catalog_async`, and
`handle_api_update_check` / `minihub_update_hints_refresh_async`):

1. The `POST` handler spawns a task (or timer) for the work and returns
   `{result:"pending"}` (or `"busy"` if already running) immediately.
2. Results are written to a cache the client reads via a plain `GET`
   (`GET /api/store/catalog`, `GET /api/update/hints`).
3. A `GET` status endpoint (`GET /api/store/refresh`, `GET /api/update/check`)
   reports `pending`/`idle` so the client polls until done.

Frontend mirrors this: `store.js refreshStoreCatalog()` and `system.js
sysUpdateCheck()` POST, then poll the `GET` status every 500 ms up to a deadline,
then re-read the cached `GET`.

Known synchronous-blocking handlers still on the httpd task (audit 2026-10-20;
the reboot-delay root cause was `update/check`):
- `handle_api_ota_start` → `minihub_ota_start_url()` (firmware image download)
- `handle_api_store_install` / `_upgrade` / `_reinstall` → `minihub_store_*()` (.mhub download + extract)
- rules import handler (via `rules_http_get_body`) → URL fetch
- `handle_api_store_catalog` → `minihub_store_catalog_merged()` fetches remote only
  when no bundled `catalog.json` is present (the common case returns local)

Convert these to the async pattern when touched. Never add new blocking I/O to a
URI handler.

## Outbound HTTP/TLS clients are non-blocking

Every Host (and hub-run claw) `esp_http_client` uses **non-blocking** sockets:
`is_async = true`. Do not leave a client on the IDF default (`is_async = false`).

Sync connect is the path that logs
`HTTP_CLIENT: Connection failed, sock < 0` and
`transport_base: Failed to open a new connection` after
`esp-tls: Failed to open new connection in specified timeout`.
The caller then sits in `esp_http_client_perform()` / `open()` until the TLS
timeout. Async failure logs `Connection failed` with no `sock < 0`.

Use the wait helpers in `components/minihub_core/include/minihub_http_nb.h`
(`minihub_http_cfg_async`, `minihub_http_perform` / `open` / `fetch_headers` /
`read` / `write` / `read_response`). They retry `ESP_ERR_HTTP_EAGAIN` and
`-ESP_ERR_HTTP_EAGAIN` until the caller timeout. Arm each poll with the
**remaining** deadline, not a 20 ms select. IDF async TLS copies
`timeout_ms` at connect start and does not re-arm the CONNECTING `fd_set`
after a timed-out `select()`. A 20 ms poll is shorter than typical WAN
SYN-ACK RTT, so TLS never starts and ClientHello never leaves the device.
Do **not** call `esp_http_client_read_response()` on an async client: it
treats any `read <= 0` as end of body, and async `read` returns
`-ESP_ERR_HTTP_EAGAIN` while data is not ready.

`host.http.request` may still return a finished result to JS. The socket mode
is still async; only the API stays synchronous. `host.http.requestAsync` already
runs off the JS worker and must use the same async client.

DNS (`getaddrinfo`) inside the first connect attempt is still synchronous.
Claw HTTP used by this hub follows the same rule with local EAGAIN retries;
claw must not depend on `minihub_core`. Do not patch vendored ESP-IDF for this.
Never add a new blocking `esp_http_client_perform` / `open` / `read` / `write`.

Repeated requests to the same host (JS cloud poll, IM, LLM, Store, update
checks) set `keep_alive_enable = true` so `CONFIG_HTTP_REUSE_ENABLE` can keep
the TLS session. After a successful complete body, `cleanup` without `close`
so the idle pool can reuse the socket. Call `close` only on failure or when
the body was not fully read. One-shot weather / geo / rules import stay
short-lived. `keep_alive_enable` is also TCP keepalive; connection reuse is
the pool, and it only keeps a handle when the server leaves the connection
persistent. A pool hit wipes every request header, then restores `Host` and
the default `User-Agent` the same way a fresh `esp_http_client_init` would.
Callers may still override `User-Agent` after init. Do not leave a reused
request without `Host`: Xiaomi Tengine answers HTML `400`, and WeChat iLink
answers `404 page not found`.

The JS worker is single-threaded too: `js_call_on_worker()` blocks its caller
(`portMAX_DELAY` on `s_js_done`) until the job runs, and `js_async_drain()` runs
queued jobs inline on that same worker. A long synchronous job (a non-yielding
sync) therefore starves **every** other JS caller — device control, rules, adapter
poll — and any C caller blocked in `js_call_on_worker`. So JS RPCs that do
heavy/looping work (notably miot_js `syncRunSync`) MUST yield cooperatively with
`setTimeout(...,0)` between batches; never run an unbounded loop on the worker
without yielding. See `esp-minihub-plugins/miot_js/main.js` `syncRunSync` for the
reference pattern, and keep its `done(err)` single-exit so `syncState.running`
can never leak true — a leaked running flag wedges the web "syncing" badge
permanently, amplified by the host's `pollAuthSyncWhileBusy` loop (which now has a
5-minute deadline as defense-in-depth).

## MCP

`CONFIG_MINIHUB_MCP_SERVER` is default y. Needs `git submodule update --init components/esp-claw`.
