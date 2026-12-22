# Module SDK (Store plugins)

| Path | Purpose |
|------|---------|
| `include/`, `host_export_allowlist.json` | Standalone ELF headers and Host export list |
| `minihub_plugin_standalone.cmake`, `build_plugin_standalone.py` | No-IDF build fragment and build helper for already-configured standalone projects |
| `pack_store_module.py`, `store_paths.py` | Wrap raw ELF as MHMD; publish L1/L2 `.mhub` and catalog files |
| `sync_store_catalog.py` | Scan a deploy tree and rebuild catalogs; see the deletion scope below |
| `templates/l1/` | JSON pack with `inject.adapter` and adapter defaults |
| `templates/l2/` | JS module with `main.js`, lowercase `runtime: "js"` and top-level `adapter` |
| `templates/l3/` | ESP-IDF component with `minihub_module_entry`; `devices.json` is optional |
| `templates/product_params/` | Device-specific product parameter overlays, not Store plugins |

## MiniHub checkout

From the repository root, scaffold from `templates/l1/`, `l2/` or `l3/`:

```bash
python3 tools/new_store_module.py --tier l2 --id my_js --name "My JS"
python3 tools/pack_store_module.py pack my_js
```

The scaffold replaces `PLACEHOLDER_ID` and `PLACEHOLDER_NAME`. The default
destination is `examples/plugins/my_js`; `--out` takes the exact plugin
directory, not its parent. For a plugin in a separate workspace, adjust the
paths and use:

```bash
python3 tools/new_store_module.py --tier l2 --id my_js --name "My JS" \
  --out "$HOME/workspace/my_plugins/my_js"
MINIHUB_PLUGIN_DIRS="$HOME/workspace/my_plugins" python3 tools/pack_store_module.py pack my_js
```

L1/L2 packing writes `Stores/Common/ID/ID.mhub` and `catalog.json` under
`MINIHUB_PLUGINS_DEPLOY_DIR` (default `~/workspace/minihub_store`). No separate
sync is needed. The checkout also supplies the Store HTTP server, firmware
build tools and optional `devices.json` header generator. For the L3 scaffold,
build the module with `./tools/build_firmware.py -app minihub module ID` using
the matching ESP-IDF and Host configuration. That produces a local MHMD
image, not a Store catalog entry.

### Catalog sync scope

Use an isolated L1/L2 staging root if you need to rebuild directories from
copied packages. Default sync and `--from-store` inspect all of `Stores/`,
as does the final scan after successful `all` or named-ID sync. The scan
can relocate packages and remove entire plugin directories from stale
buckets. Native and hybrid packages have no supported bucket; if discovered,
their package and catalog directories can be deleted across all buckets.
Keep manually published packages outside any root that you sync.

## Downloaded `module_sdk.zip`

Unzip it and keep the `module_sdk/` directory intact. The SDK has no `tools/`
tree, scaffold CLI, IDE MCP server or Store server.

* **L1/L2:** Copy the template into a directory named for the plugin ID. Replace
  `PLACEHOLDER_ID` and `PLACEHOLDER_NAME`, edit `module.json`, and put the plugin
  directory or its parent in `MINIHUB_PLUGIN_DIRS`. Run the SDK's
  `python3 /path/to/module_sdk/pack_store_module.py pack ID` to write the package
  and catalog. The SDK's `sync_store_catalog.py --from-store --deploy PATH` can
  rebuild catalogs in an isolated staging root; named/all source repacking
  with **sync** uses the checkout's `tools/` path.
* **L3:** Use a matching cross compiler (`riscv32-esp-elf-gcc` on ESP32-S31),
  CMake and Python 3. Include `minihub_plugin_sdk.h` in your sources; do not
  mix it with ESP-IDF headers in the same source file. In your own
  `CMakeLists.txt`, set `MINIHUB_MODULE_SRCS` explicitly and include
  `minihub_plugin_standalone.cmake` directly from the SDK. See the programming
  guide's **Develop ELF (Native) Plugins** chapter for a minimal complete
  example. The L3 template in the download uses IDF-specific CMake and headers;
  it does not build unmodified as a standalone project.

The standalone default build produces `build/lib/ID.so` (raw ELF) and
`build/ID.so` (MHMD with the bundled packer). To wrap a raw ELF built elsewhere,
run `python3 /path/to/module_sdk/pack_store_module.py mhmd in.so out.so`.
The native CMake `pack` target and `build_plugin_standalone.py --pack` do not
create a native `.mhub`. Use the IDE MCP path below for a local native archive.

Host resolves undefined symbols at load time; do not link the Host ELF.
The checkout's `tools/check_plugin_sdk.py` checks declaration coverage and
selected ABI types and layouts. This does not certify every ABI interaction;
test the plugin against the actual target firmware, especially a custom Host.

## IDE MCP (plugin authors)

Run the Python stdio server from a MiniHub checkout (or point the editor at the
absolute path to that checkout's script from a plugin-only workspace):

```bash
python3 tools/minihub_plugin_mcp.py
```

This is not `CONFIG_MINIHUB_MCP_SERVER` on the running Hub. The checkout's
editor configuration references the server. Copying the entry script alone is
insufficient: it imports `tools/plugin_mcp/` and its packer dependencies,
and reads the SDK templates.

| Tool | Purpose |
|------|---------|
| `plugin_guide` | Tier, API and packaging guidance |
| `scaffold_plugin` | Return template files or write them to `out_dir` |
| `validate_plugin` | Check supported manifest and JS rules |
| `pack_plugin` | Write a local `.mhub`; no build, catalog sync or publication |

For L3 or hybrid, put the prebuilt `.so` at the manifest's `binary` path
inside the plugin directory before invoking `pack_plugin`. The tool wraps a raw
ELF or uses an MHMD image as-is.

## Product parameter overlay template

`templates/product_params/example_ble_mesh_onoff.json` describes device-specific
BLE Mesh telemetry mappings. It is not a `module.json` or an L1 injection pack.

1. Copy the file to a product-specific `.json` filename that does not start
   with `example_`. Set a unique `id` and replace
   `match.uuid_prefix` with the actual hexadecimal prefix of the device UUID.
   The loader skips unedited `REPLACE_` placeholders. Adjust `params` and the
   source model, company and field values to match the reports you expect.
2. For factory use, put it under the product's `configs/product_params/` before
   building. The firmware reads preinstalled overlays from
   `/store/preinstall/product_params/`. For a test on an existing Hub, place the
   file in `/data/config/product_params/` and reboot.
3. Check serial logs for `loaded quirk` with the chosen ID. Trigger a report
   from the matching device, check for `bm apply`, and confirm the mapped
   parameter in the device point's `props.params`.
