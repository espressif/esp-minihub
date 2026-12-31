# minihub_lcd (LCD-only Host)

**Product:** `minihub_lcd`. Select with `-app minihub_lcd` / `MINIHUB_APP=minihub_lcd`.

This product exists because the LCD UI and Ethernet are **mutually exclusive**.
`CONFIG_MINIHUB_LCD_UI` depends on `!CONFIG_MINIHUB_NET_ETH`: EMAC and the RGB LCD
share pin groups, and the Function CoreBoard has RJ45 and no LCD.
`application/minihub` keeps the Ethernet-oriented recipe. This product is
fixed to LCD; the board recipe lives in `configs/sdkconfig/variants/*.yml`.

Boards (`boards/<board>/`, hand-written YAML + `setup_device.c`; generated
`components/gen_bmgr_codes/` follows `board:` in `manifest.yml`):

| Variant | Board | Panel | Touch | Backlight | Default style |
|---------|-------|-------|-------|-----------|---------------|
| `esp32_s31_korvo1` (`variants/esp32_s31_korvo1.yml`, default) | `esp32_s31_korvo1` | 800x480 RGB565 | GT1151 | — | halo |
| `zx7` (`variants/zx7d00ce30s_102460.yml`) | `zx7d00ce30s_102460` | 1024x600 RGB888 | GT911 | LEDC GPIO6 | obsidian (1024x600) |

Partition table: `partitions.csv` — the same 16 MB layout as
`application/minihub/partitions.csv` (single `ota_0` plus a `vibe_mode`
factory image for external-storage OTA).

## Build

```bash
# Korvo-1 (default recipe)
./tools/build_firmware.py -app minihub_lcd build flash monitor

# 1024x600 board: switch the HW recipe (also clears the old sdkconfig), then build
MINIHUB_APP=minihub_lcd ./tools/apply_sdkconfig_variant.sh --list
MINIHUB_APP=minihub_lcd ./tools/apply_sdkconfig_variant.sh zx7d00ce30s_102460
./tools/build_firmware.py -app minihub_lcd build flash monitor
MINIHUB_APP=minihub_lcd ./tools/apply_sdkconfig_variant.sh --restore

cp application/minihub_lcd/configs/sdkconfig/local.overrides.example \
   application/minihub_lcd/configs/sdkconfig/local.overrides   # optional lab Wi-Fi
```

`sdkconfig` is per-product (`application/minihub_lcd/sdkconfig`) and is generated
from `manifest.yml` (`board:` and `features:` in the product root;
`configs/sdkconfig/variants/*.yml` are board/features overlays).
`apply_sdkconfig_variant.sh` updates only those two keys in place and clears the old
`sdkconfig` on board switch; do not copy an `sdkconfig` from another product. Panel resolution/clamping comes from the
Kconfig panel size (`CONFIG_BROOKESIA_HAL_ADAPTOR_DISPLAY_LCD_PANEL_H_RES/V_RES`)
and the runtime display, not from C++ constants; each style pack remains tied to
its own resolution.

## Notes

- `tools/sync_host_manifest.py` writes generated files into shared
  `cmake/generated/` and `application/<app>/main/{idf_component.yml,adapters_setup.generated.c}`.
  Build products serially; each build re-runs the sync.
- Touch driver dependencies come from each board's `board_devices.yaml` and are
  generated into `components/gen_bmgr_codes/idf_component.yml`.
- Radio stacks: `zigbee` · `ble_mesh` · `matter`. Thread is **off** for this
  product (`lcd.defaults` clears `MINIHUB_THREAD_ADAPTER` / `OPENTHREAD_ENABLED`)
  — Wi-Fi STA uplink cannot link OT BR beside Matter CHIP route hooks.
- Store / plugins: see [docs/en/plugins_and_api/store_plugins/index.rst](../../docs/en/plugins_and_api/store_plugins/index.rst).
