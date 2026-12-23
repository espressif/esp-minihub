# Documentation source folder

RST sources for the MiniHub Programming Guide, built with
[esp-docs](https://github.com/espressif/esp-docs) (same toolchain as
[esp-idf/docs](https://github.com/espressif/esp-idf/tree/master/docs) and
[esp-matter/docs](https://github.com/espressif/esp-matter/tree/main/docs)).

For build and preview commands, see the [repository tools](../tools/README.md).
`docs/tools/` contains one-off maintenance scripts for the RST sources.

Agent policy: root [AGENTS.md](../AGENTS.md).

This guide is the **primary artifact for open-source secondary development**:
architecture, OEM Host, Store plugins, factory/OTA, and REST/MCP/C/JS contracts —
without reading Core C sources.

* English: [docs/en/](en/index.rst)
* Chinese: [docs/zh_CN/](zh_CN/index.rst)

## Guide by task

| Goal | First chapters |
|------|------------------|
| Understand design and advantages | [quick_start/introduction.rst](en/quick_start/introduction.rst) → [how_the_hub_works/host_architecture_and_runtime.rst](en/how_the_hub_works/host_architecture_and_runtime.rst) |
| Build and flash | [quick_start/getting_started.rst](en/quick_start/getting_started.rst) |
| OEM Host product | [products_and_field/host_products/](en/products_and_field/host_products/index.rst) → [products_and_field/host_customization.rst](en/products_and_field/host_customization.rst) → [products_and_field/deployment_and_production.rst](en/products_and_field/deployment_and_production.rst) |
| Store plugin (JSON/JS) | [plugins_and_api/store_plugins/plugin_overview.rst](en/plugins_and_api/store_plugins/plugin_overview.rst) |
| REST / automation only | [how_the_hub_works/device_types_and_widgets.rst](en/how_the_hub_works/device_types_and_widgets.rst) → [how_the_hub_works/points_and_adapter_configuration.rst](en/how_the_hub_works/points_and_adapter_configuration.rst) → [plugins_and_api/api_reference/](en/plugins_and_api/api_reference/index.rst) |
| Contribute | [appendix/contributing.rst](en/appendix/contributing.rst) |

## Building

Output is always **`docs/_build/`** (run `build-docs` with `docs/` as the working
directory). Do **not** use ``--source-dir docs`` from the repository root — that
creates a stray ``/_build/`` at the repo root.

Install Doxygen and ensure `doxygen` is available on `PATH`. Doxygen generates
the C API reference from header comments. Run the wrapper from the repository root:

```bash
python3 -m venv .venv-docs
source .venv-docs/bin/activate
pip install -r docs/requirements.txt
./tools/build_docs.sh          # en + zh_CN
./tools/build_docs.sh zh_CN    # Chinese only
```

The wrapper uses `.venv-docs` if present and builds the `generic` target.
Open `docs/_build/en/html/index.html` or `docs/_build/zh_CN/html/index.html`.

To select a target explicitly, run `build-docs` from `docs/`, for example:

```bash
cd docs
pip install -r requirements.txt
build-docs -bs html -t esp32s31 -l en
build-docs -bs html -t esp32s31 -l zh_CN
```

For these manual commands, open `docs/_build/en/esp32s31/html/index.html` or
`docs/_build/zh_CN/esp32s31/html/index.html`.

HTML builds include a downloadable type-catalog snapshot under
`_static/catalog/` (CSV, device icons) and `_static/catalog.zip`, copied from
`components/minihub_device_widget/` at Sphinx configure time. While
`HIDE_L3` is true in `docs/_extensions/omit_elf_plugin_docs.py`, the HTML
build omits ELF chapters and any passage wrapped in `.. only:: not hide_l3`,
drops the raw `_sources/` copies (they would repeat the hidden passages), and
stages figures that leave out the native band. Set `HIDE_L3 = False` to publish
them again; the `.rst` sources stay in the tree either way.

HTTP preview (after a successful build):

```bash
python3 tools/preview_docs.py          # http://127.0.0.1:8765/zh_CN/latest/
python3 tools/preview_docs.py --open # also open the browser
python3 tools/preview_docs.py --build-dir ~/website/MiniHub_docs --host 0.0.0.0
```

`/` redirects to ``/zh_CN/latest/`` (``--lang en`` to prefer English). The
version segment mirrors the deployed ``/<lang>/<version>/`` tree, so the in-page
language switch resolves exactly as it does on the docs host; flat
``/zh_CN/<page>.html`` URLs still work. Override with ``--docs-version``.
Rebuild after RST or Doxygen header changes.

`build-docs` treats Sphinx warnings as failures, as does CI. Use double
backticks for RST inline code. Inside inline code, use placeholders such as
`APP` or `ID` without angle brackets. CJK title underlines must be at least as
wide as the title's display width.

Homebrew Doxygen 1.18 on macOS sometimes exits with SIGBUS before it writes
XML or a warning log. That is the Doxygen binary, not an RST error.
``./tools/build_docs.sh`` retries the crash once. If the same language fails
twice, run ``./tools/build_docs.sh en`` or ``./tools/build_docs.sh zh_CN``
again.

## C API documentation (Doxygen → esp-docs)

The Host C API page (`plugins_and_api/api_reference/host_c_api`) is **generated from
header comments**, same pipeline as ESP-IDF:

1. Write Doxygen in `components/**/include/*.h` (`@brief`, `@param`, `@return`)
2. List new headers in `docs/Doxyfile` `INPUT`
3. RST pages use ``.. include-build-file:: inc/<header>.inc``
4. Run `./tools/build_docs.sh`

Headers currently in `INPUT`: `minihub_core.h`, `minihub_http_worker.h`,
`minihub_adapter.h`, `minihub_module_abi.h`, `minihub_net.h`, `minihub_net_cfg.h`,
`minihub_ble_gatt.h`, and Plugin SDK category headers under
`docs/module_sdk/include/minihub_plugin_sdk/` (`esp_idf.h`, `lwip.h`, `cjson.h`,
`mbedtls.h`, `psa.h`, `freertos.h`). MiniHub types for out-of-tree plugins are
documented from the component headers (not the SDK copy) to avoid duplicates.

`minihub_plugin_sdk.h` lives under `docs/module_sdk/` (`en/plugins_and_api/api_reference/elf_host_export_sdk.rst`).
That page is not in the HTML build while `HIDE_L3` is true.
Host builds with `CONFIG_MINIHUB_DYNAMIC_MODULES` run `tools/check_plugin_sdk.py`.

REST / JS / MCP pages remain hand-written RST (no C headers).

## Layout

```
docs/
  README.md / README_CN.md
  requirements.txt
  conf_common.py
  Doxyfile            # Doxygen input list (components headers)
  doxygen-known-warnings.txt
  _static/
  _build/             # esp-docs HTML 输出（git 忽略）
  en/                 # English RST, one folder per toctree chapter
    index.rst
    quick_start/
    how_the_hub_works/
    device_connectivity/
    networking_and_remote_access/
    local_automation/
    plugins_and_api/          # store_plugins/, api_reference/
    products_and_field/       # host_products/, release_notes/
    appendix/
  zh_CN/              # Chinese RST (same relative paths as en/)
  module_sdk/         # Host export allowlist
  superpowers/        # Internal design notes (not in the Sphinx toctree)
```
