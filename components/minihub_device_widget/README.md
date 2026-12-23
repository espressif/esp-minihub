# minihub_device_widget

[English](README.md) | [中文](README_CN.md) · [Device widgets](https://docs.espressif.com/projects/esp-minihub/en/latest/how_the_hub_works/device_types_and_widgets.html)

Type-catalog for device UI: which parameters a type exposes, and how each
parameter renders (widget, label, bounds, CSS). Source of truth:
`model/*.csv`. The storage image stages the source tables; icons stage to
littlefs `/data/images`.

**Rules**

- Catalog is keyed by **parameter name** (no per-device override column, no
  `visible` column).
- **One device = one point** (`<protocol>.<device>`); live values / access /
  visibility / instance bounds live in `props.params.<name>`.
- Catalog style = defaults; instance `devices.json` keys override when present.
- `ui_element` is a **closed set**: `ui.toggle` / `ui.slider` / `ui.dropdown` /
  `ui.text` / `ui.hidden` / `ui.button`.
- Transport prefix comes from registration, not this catalog (protocol-agnostic).

## `model/*.csv`

### `devices.csv`

| Column | Content |
|--------|---------|
| `device_id` | Type id, e.g. `light`, `switch` |
| `parameters` | Comma-separated parameter names |
| `primary_param` | Parameter that summarises the type, e.g. `power` |
| `image` | Optional device-icon file name under `images/devices/` |

### `parameters.csv`

| Column | Content |
|--------|---------|
| `parameter` | Key without `esp.param.` prefix |
| `label_zh` | Chinese label — the default language and the fallback |
| `label_en` | English label — empty falls back to `label_zh` |
| `data_type` | `Bool` / `Int` / `String` / … |
| `properties` | e.g. `Read/Write` |
| `min` / `max` / `step` / `unit` | Slider defaults |
| `ui_element` | Closed set above; control shape, shared by Web (CSS widgets) and LCD (LVGL widgets) |
| `options` | JSON array for `ui.dropdown`; each item carries `labels: {"zh":…, "en":…}` instead of a flat `label` |
| `description` | Free text |
| `css` | Added class names for the Web parameter row (`device_widgets.css`); not read by the LCD |
| `requires` | Optional precondition. A parameter name (default, e.g. `power`, same as `{"all":["power"]}`), or JSON: `{"all":[...]}` (AND), `{"any":[...]}` (OR), `{"not":[...]}` (disable while any listed name is on). `not` may accompany `all` or `any`, not both. Empty = no precondition. Quote the object in the CSV cell. |

Duplicate parameter names, or a device listing an unknown name → generator error.

### `ui_elements.csv`

Documents the closed `ui.*` ids (mapped to web `toggle` / `slider` / `dropdown` /
`text` / `hidden` / `button`). `hue` / `saturation` / `cct` are `ui.slider`; rainbow / tone
comes from parameter name + CSS, not extra widget types. Metering params
(`voltage_v` / `current_a` / `power_w` / `energy_wh`) are `ui.text` with
catalog `properties: Read` → style `access: R` (read-only value + unit).

Columns are bilingual: `id`, `label_zh` / `label_en`, `description_zh` /
`description_en`, `binds_zh` / `binds_en`.

| | `ui.hidden` | Instance `visible:false` |
|--|-------------|--------------------------|
| Where | `parameters.csv` `ui_element` | Plugin `devices.json` |
| Meaning | Type never draws a control | This device hides that param (still in `props.params`) |

Read-only sensors: instance `access:"R"` (still shown, no drag control).

### `services.csv`

Reference only (RainMaker system services). Not part of the widget registry.

### Seeded types

- **`light`** — `power`, `brightness`, `cct`, `hue` (label 颜色), `saturation`,
  `intensity`
- **`switch`** — `power`, `voltage_v`, `current_a`, `power_w`, `energy_wh`
- **`speaker`** — `power`, `volume` (`volume` requires `power`)
- **`name`** — in catalog; no device lists it → never a control

Full tables: [Device widgets](https://docs.espressif.com/projects/esp-minihub/en/latest/how_the_hub_works/device_types_and_widgets.html)
and [device types](https://docs.espressif.com/projects/esp-minihub/en/latest/appendix/built_in_device_types.html).

<a id="icons"></a>
## Icons

Only device avatars; not compiled into firmware. Build stages `images/devices/`
→ `/data/images/devices`.

- `images/devices/`: device avatar, convention `<device>.svg`; Web falls back to
  the `TYPE_ICON` glyph when no file matches.

Parameter controls are not per-parameter icon files: Web draws CSS widgets
(`device_widgets.js` / `.css`), the LCD draws LVGL widgets, both from
`ui_element`; a parameter row's small icon comes from the instance's `icon`.

Device avatar resolver: `minihub_device_widget_image_name(device, …)` → path
relative to `/data/images`. Served as `GET /img/<name>`; the URL also appears
in `/api/device_widgets`.

## Generator

```bash
python3 tools/gen_device_widget.py --check
python3 tools/gen_device_widget.py --out-dir /tmp/dw_out
python3 tools/gen_svgs.py          # optional: regenerate device SVGs; --png needs cairosvg
```

CMake writes build-dir outputs only (do not commit): the generator's flat
`devices.csv` and `ui_controls.json`. `minihub_device_widget_gen.c` is
compiled into the firmware only when `CONFIG_MINIHUB_DW_EMBEDDED_CSV=y`.
Stdlib-only scripts.

<a id="remote-catalog"></a>
## Remote catalog (no reflash)

| Mode | How |
|------|-----|
| Factory image | Edit `model/*.csv` → rebuild → flash `storage` (the two source tables are staged at `/data/config/{devices,parameters}.csv`) |
| Optional firmware fallback | `CONFIG_MINIHUB_DW_EMBEDDED_CSV=y` also compiles the joined catalog into the app |
| Remote update | `GET` either source table, edit it, `PUT` it back (`CONFIG_MINIHUB_WEB_UI`, same auth as REST) |

| File | Device path |
|------|-------------|
| Device-type source table | `/data/config/devices.csv` |
| Parameter source table | `/data/config/parameters.csv` |
| Upload staging | `/data/config/{devices,parameters}_temp.csv` |

The runtime joins the two source tables into the flat registry on load/reload;
the joined result is never written to disk. `PUT` saves the upload to the matching
temp file, validates it, then merges by primary key — `device_id` for devices.csv,
`parameter` for parameters.csv. A row with an empty key is skipped; an existing key
is replaced, a new key appended; rows not in the upload are kept. The merged table
is written via `.tmp` + rename and reloaded without a reboot. `DELETE` removes one
source table. Catalog updates types only; devices still need a registered point.

```bash
curl -H "Authorization: Bearer $TOKEN" \
  http://$HUB/api/dev/catalog/devices.csv -o devices.csv
curl -H "Authorization: Bearer $TOKEN" \
  http://$HUB/api/dev/catalog/parameters.csv -o parameters.csv
# edit either source table (keep the source-format columns)
curl -X PUT -H "Authorization: Bearer $TOKEN" \
  --data-binary @devices.csv \
  http://$HUB/api/dev/catalog/devices.csv
```

Local panel (no curl):

```bash
python3 tools/dev_sync.py --open
```

See [`tools/README.md`](../../tools/README.md).

## C API

```c
#include "minihub_device_widget.h"

const minihub_device_widget_device_t *d = minihub_device_widget_get("light");
// d->primary_param is "power" — the parameter that summarises the type
const minihub_device_widget_entry_t *e =
    minihub_device_widget_find("light", "brightness");

char icon[MINIHUB_DW_IMAGE_PATH_MAX];
minihub_device_widget_image_name("light", icon, sizeof(icon));  // device avatar

char path[MINIHUB_POINT_ID_MAX];
minihub_point_resolve_by_type_param("light", "power", path, sizeof(path));
// -> device point id (e.g. "sim.js_kitchen"); param is in props.params
```

## Edit / add type

1. Edit `model/devices.csv` (parameter list) and `parameters.csv` (new names only).
2. Optional: `images/devices/<device>.svg`.
3. `python3 tools/gen_device_widget.py --check` then rebuild Host.
4. Commit `model/*` and `images/*` only.

## Add UI control

Closed set is small. If you must add one:

1. `model/ui_elements.csv` + generator `CLOSED_UI` / `UI_WIDGET`
2. Render in [`../minihub_web/web/js/device_widgets.js`](../minihub_web/web/js/device_widgets.js)
