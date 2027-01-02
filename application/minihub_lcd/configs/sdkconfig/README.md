# minihub_lcd product sdkconfig

**Product** = `minihub_lcd`. Selected via `-app minihub_lcd` / `MINIHUB_APP`.

| Path | Role |
|------|------|
| `variants/*.yml` | Board + features overlays for `../../manifest.yml`: `esp32_s31_korvo1.yml` (Korvo-1), `zx7d00ce30s_102460.yml` (ZX7) |
| `feature/*.defaults` | Capability fragments; `lcd.defaults` is shared LCD config, `lcd_<board>.defaults` (`lcd_esp32_s31_korvo1.defaults` / `lcd_zx7d00ce30s_102460.defaults`) carry panel size, colour depth, backlight and UI pack and are auto-selected from manifest `board:` |
| `local.overrides` | Lab SSID (gitignored) |

Switching boards updates `board:` and `features:` in `../../manifest.yml` and removes the stale
`sdkconfig` so Kconfig picks up the new board's defaults. Because the board-specific LCD
defaults are auto-selected from `board:`, editing that one key is enough when features stay
the same (`- lcd` expands to `lcd_<board>`). `--list` lists the variants of every
product under `application/` with their board, panel, touch, backlight and default style:

```bash
./tools/apply_sdkconfig_variant.sh --list
MINIHUB_APP=minihub_lcd ./tools/apply_sdkconfig_variant.sh zx7d00ce30s_102460
./tools/build_firmware.py -app minihub_lcd build
MINIHUB_APP=minihub_lcd ./tools/apply_sdkconfig_variant.sh --restore
```

For one build without editing `manifest.yml`, set `MINIHUB_BOARD=<board>`
(`MINIHUB_BOARD=zx7d00ce30s_102460 ./tools/build_firmware.py -app minihub_lcd build`);
`build_firmware.py` removes a saved `sdkconfig` from another board automatically.

Board definitions for both panels live in `application/minihub_lcd/boards/`
(`esp32_s31_korvo1`, `zx7d00ce30s_102460`); `build_firmware.py` regenerates
`components/gen_bmgr_codes/` from `manifest.yml`'s `board:`.

Shared fragments: repo-root `configs/sdkconfig/`.

```bash
./tools/build_firmware.py -app minihub_lcd build                # reconcile stacks with sdkconfig
./tools/build_firmware.py -app minihub_lcd zigbee build         # force-enable Zigbee if not disabled
./tools/build_firmware.py -app minihub_lcd ble_mesh build       # force-enable BLE Mesh if not disabled
```

`sdkconfig` under `application/minihub_lcd/` is generated from `manifest.yml` + these fragments and is
not shared with other products. Boot order: BLE Mesh / Zigbee adapters start before
`esp_wifi_init()` (see `minihub_net_start_wifi`). Radio memory trim:
`configs/sdkconfig/feature/radio_coexist_memory.defaults`.

Thread is forbidden here (`feature/lcd.defaults`): no `MINIHUB_THREAD_ADAPTER`,
no `OPENTHREAD_ENABLED`. Use the ETH product when you need OpenThread BR.
