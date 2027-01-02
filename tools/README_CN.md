# 工具

[English](README.md) | [中文](README_CN.md)

产品目录仅为 `application/<name>/`（默认 `minihub`）。更多说明：[docs/build.md](../docs/build.md)、[docs/plugins_and_store.md](../docs/plugins_and_store.md)、[docs/module_sdk/README.md](../docs/module_sdk/README.md)。

多个脚本共用的环境变量：

| 变量 | 默认 | 含义 |
|------|------|------|
| `MINIHUB_APP` | `minihub` | `application/` 下的产品目录 |
| `MINIHUB_PLUGINS_DEPLOY_DIR` | `~/workspace/minihub_store` | 部署根：`Stores/Common/<id>/`、`Firmwares/`、`Assets/`、`Webs/` |

---

## Dev sync 面板（本地可视化推送）

### `dev_sync.py` + `dev_sync.html`

浏览器面板，向设备上传/下载：**Web**（html/css/js）、**adapters.json**、**类型目录 CSV**（`devices.csv` / `parameters.csv`）。设备 REST 无 CORS，因此用本机小服务提供 UI，并把 `/hub/*` 代理到设备。不要直接用 `file://` 打开 HTML。

```bash
python3 tools/dev_sync.py --open          # http://127.0.0.1:8765/
python3 tools/dev_sync.py --port 9000
# 可选默认：MINIHUB_DEV_BASE=http://192.168.1.50 MINIHUB_DEV_TOKEN=...
```

页面填写设备地址（如 `http://minihub.local`）与可选 Bearer。需固件 `CONFIG_MINIHUB_WEB_UI`；鉴权与控制台 REST 相同。

| 资源 | 设备 API | 设备路径 |
|------|----------|----------|
| Web | `PUT /api/dev/web/<rel>`；读 `GET /web/<rel>` | `/data/web/` |
| adapters | `GET/PUT /api/config/adapters` | `/data/config/adapters.json` |
| 类型目录 | `GET/PUT /api/dev/catalog/{devices,parameters}.csv` | `/data/config/model/` → 扁平 `/data/config/devices.csv` + reload |
| 图标 | （面板标注即将支持） | `/data/images/…` |

类型目录说明见 [`components/minihub_device_widget/README_CN.md`](../components/minihub_device_widget/README_CN.md#remote-catalog)。

---

## 固件

### `build_firmware.py`

统一的产品 IDF 构建入口。其余参数转给 `idf.py`。

```bash
./tools/build_firmware.py [-app NAME] [stacks...] [--] [idf.py args...]
./tools/build_firmware.py module [all|<id> ...]    # 编译原生模块 .so
./tools/build_firmware.py modules                  # 编译全部原生 .so
./tools/build_firmware.py pack [all|<id> ...]      # 只打包 .mhub，不编译
./tools/build_firmware.py merge                    # 合并烧录镜像
```

协议栈（小写）：`ble_mesh`、`zigbee`、`matter`、`thread`。`thread` 与 `zigbee` 互斥。省略时默认：`zigbee ble_mesh`。

```bash
./tools/build_firmware.py -app minihub zigbee ble_mesh build
./tools/build_firmware.py thread matter build
./tools/build_firmware.py build merge
./tools/build_firmware.py module my_native
./tools/build_firmware.py modules
./tools/build_firmware.py pack my_native
```

`build` 只编 Host。它不编译原生插件。`modules` 或 `module <id>` 把原生 `.so` 编进构建目录，不创建商店插件目录。对原生模块执行 `pack <id>` 只在本地封装 MHMD `.so`，不写入 `Stores/Common`，也不写入 `Stores/<chip>`。

### `apply_sdkconfig_variant.sh`

按 `application/<app>/configs/sdkconfig/variants/<name>.yml` 就地更新 `application/<app>/manifest.yml` 中的 `board:` 和 `features:`，并删除旧的 `sdkconfig`，避免 Kconfig 沿用上一块板的配置。`--list`（或不带参数）遍历 `application/` 下所有产品，列出各产品 variant 对应的板名、分辨率、触摸、背光和默认风格。

如果只想为单次构建切换板型而不改动 `manifest.yml`，可在构建命令前设置环境变量 `MINIHUB_BOARD=<board>`（例如 `MINIHUB_BOARD=zx7d00ce30s_102460 ./tools/build_firmware.py -app minihub_lcd build`）。板级 feature 片段、`esp_board_manager` 生成代码和 `CONFIG_MINIHUB_BOARD` 都会跟随该覆盖值，构建脚本也会自动删除属于其它板的旧 `sdkconfig`。

```bash
./tools/apply_sdkconfig_variant.sh --list
MINIHUB_APP=minihub_lcd ./tools/apply_sdkconfig_variant.sh zx7d00ce30s_102460
./tools/apply_sdkconfig_variant.sh --restore    # 出厂默认板
# 带屏产品用 -app minihub_lcd，不是 minihub 的 variant。
```

### `apply_variant_overlay.py`

`apply_sdkconfig_variant.sh` 调用的底层辅助脚本：按 `variants/*.yml` 只替换 `application/<app>/manifest.yml` 中的 `board:` 和 `features:`，保留其余键与注释。

### `compose_sdkconfig.py`

固件构建用的库：把 `manifest.yml` 的 `features` + feature 片段展开为 `SDKCONFIG_DEFAULTS`。不是日常 CLI。

### `sync_host_manifest.py`

合并 `configs/minihub_manifest.yml`（`_host_base`）与 `application/<app>/manifest.yml` → 组件 require / adapters 配置。

```bash
python3 tools/sync_host_manifest.py --app minihub
```

### `product_assets.py`

解析产品配置 JSON（先 `application/<app>/configs/`，再仓库 `configs/`），以及 `manifest.yml` → `store_preinstall` 的工厂 Store id。

```bash
python3 tools/product_assets.py --app minihub resolve adapters.json
python3 tools/product_assets.py --app minihub store-preinstall
python3 tools/product_assets.py --app minihub seed-config /tmp/hub_config
```

### `apply_component_patches.sh`

managed-component 重新下载后重打 `patches/`。补丁头可选 `Apply-Root:`。

```bash
./tools/apply_component_patches.sh
./tools/apply_component_patches.sh --check    # dry-run；需要打补丁时 exit 1
```

---

## Store 插件

Id：小写 + 下划线，禁止连字符（`^[a-z][a-z0-9_]{0,30}$`）。

### `new_store_module.py`

复制 `docs/module_sdk/templates/l{1,2,3}/` → `examples/plugins/<id>/`。

```bash
python3 tools/new_store_module.py --tier l1 --id my_pack --name "My pack"
python3 tools/new_store_module.py --tier l2 --id my_js
python3 tools/new_store_module.py --tier l3 --id my_native --force
```

### `build_plugin_standalone.py`

不依赖 IDF，编译 `examples/plugins/<id>` 下的 L3 模块（CMake + Plugin SDK）。
仓库内没有 L3 示例，先生成一个脚手架。

```bash
python3 tools/build_plugin_standalone.py my_native
python3 tools/build_plugin_standalone.py my_native --clean --pack
```

需要 PATH 上有 `riscv32-esp-elf-gcc`（或 `--cc` / `MINIHUB_PLUGIN_CC`）和 `cmake`。
CMake 树与 MHMD：`examples/plugins/<id>/build/<id>.so`（任意深度的 `build/` 已忽略）。
Host 树内 MHMD 仍在 `application/$MINIHUB_APP/build/<id>.so`。共用逻辑：
`cmake/minihub_plugin_standalone.cmake`（文档中也可整段复制到第三方工程）。

### `pack_store_module.py`

外层 `.mhub` 是 zip。`mhmd` 给已链接的 `.so` 加 MHMD 头（不是 zip）。

```bash
python3 tools/pack_store_module.py pack my_js
python3 tools/pack_store_module.py pack all --deploy ~/workspace/minihub_store
python3 tools/pack_store_module.py mhmd build/foo.so build/foo_mhmd.so
```

Host 只解 zip（`hub_zip.c`）。`--format` / `MHUB_PACK_FORMAT` 预留；目前仅实现 `zip`。
`pack all` 默认跳过原生和 hybrid。指定原生 id 时只在本地封装 MHMD `.so`，不写入商店。

### `build_store_modules.py`

Host 构建后：把 `application/<app>/build/modules/libadapter_<id>.so` 打成 MHMD + `.mhub`。

```bash
python3 tools/build_store_modules.py all
python3 tools/build_store_modules.py my_native --deploy ~/workspace/minihub_store
```

也可：`./tools/build_firmware.py pack`。

### `sync_store_catalog.py`

重写 L1/L2 的 `Stores/Common/<id>/catalog.json` 。商店里已有的原生包会被删掉，不会挪到 `Common` 或芯片目录。部署树不再写派生数组（`/api/catalog` 在请求时聚合各插件 catalog）；需要单份数组时用 `--aggregate PATH` 输出到指定路径。`targets` 只用于按芯片过滤。无参数时默认只遍历这些 `.mhub`（不需要源码，也不看 `MINIHUB_PLUGIN_DIRS`）。`--from-store` 与默认相同。传入 `all` 或模块 id 会先按源码打包，再同样重写 catalog。该脚本也会打进 `module_sdk.zip`。

```bash
python3 tools/sync_store_catalog.py
python3 tools/sync_store_catalog.py --deploy ~/workspace/minihub_store
python3 tools/sync_store_catalog.py all
python3 tools/sync_store_catalog.py my_js --deploy ~/workspace/minihub_store
```

### `store_server.py`

局域网部署 HTTP（默认 `:8080`）：`GET /api/catalog`、`GET /api/firmware` 和 `GET /files/<path>`。

```bash
python3 tools/store_server.py --port 8080
python3 tools/store_server.py --deploy ~/workspace/minihub_store
```

Hub Store 指向该主机（`custom_url`），然后 refresh + install。

### `minihub_plugin_mcp.py`

stdio **IDE MCP**，供插件作者（Cursor / VS Code）。不是 `CONFIG_MINIHUB_MCP_SERVER`。

```bash
python3 tools/minihub_plugin_mcp.py
python3 tools/plugin_mcp/test_plugin_mcp.py
```

仓库接线：`.agent/mcp/cursor.mcp.json` 与 `.agent/mcp/vscode.mcp.json`，软链到 `.cursor/mcp.json` 和 `.vscode/mcp.json`。工具：`plugin_guide`、`scaffold_plugin`、`validate_plugin`、`pack_plugin`。实现：`tools/plugin_mcp/`。

### `store_paths.py`

共享路径助手（`DEMO_PLUGINS`、部署目录）。仅供 import。

### `check_module_so_layout.py`

检查 `libadapter_*.so` 的 PT_LOAD 布局是否适合 elf_loader。链接加
`-Wl,-z,max-page-size=4`。

```bash
python3 tools/check_module_so_layout.py application/minihub/build/modules/libadapter_my_native.so
python3 tools/check_module_so_layout.py path/to.so --warn-only
```

### `gen_host_export_symbols.py`

扫描 adapter `.so` 未定义符号 → Host export `.c` 与 `docs/module_sdk/host_export_allowlist.json`。新增 libc/IDF 符号且模块链接成功后运行。

```bash
python3 tools/gen_host_export_symbols.py \
  --modules-dir application/minihub/build/modules \
  --out components/minihub_module/host_elf_symbols_generated.c
```

---

## CI 与 git

| 路径 | 作用 |
|------|------|
| `ci/install_git_hooks.sh` | 安装 pre-commit + pre-push（+ 去掉 Cursor commit trailer） |
| `git-hooks/commit-msg-strip-cursor` | 本地 commit-msg 助手 |

固件 / 打包 / 文档的 CI 任务在 `.gitlab-ci.yml` 里直接调用 `./tools/build_firmware.py` 和 `./tools/build_docs.sh`。

```bash
bash tools/ci/install_git_hooks.sh
./tools/build_firmware.py --app minihub build merge
```

---

## LCD 界面 OTA 内容（`minify_lcd_ui_assets.py`、`pack_store_resources.py`）

LCD 界面的 OTA 内容是 `GET /api/ui` 列出的部署树，不需要先编译固件。生成单个风格的基准树、面板变体和共享资源：

```bash
python3 tools/minify_lcd_ui_assets.py \
  --src components/minihub_lcd/ui_styles/halo \
  --shared components/minihub_lcd/ui_styles/_shared \
  --deploy-root "$HOME/workspace/minihub_store" \
  --style halo --ui-version v1.0.0 \
  --panels 800x480,1024x600 \
  --notes components/minihub_lcd/ui_styles/halo/release_notes.txt
```

输出 `LCD_UI/halo/v1.0.0/`（基准树）、`LCD_UI/halo/v1.0.0/<W>x<H>/`（其它面板）
与 `LCD_UI/_shared/v1.0.0/`。省略 `--panels` 只发布基准树。
`tools/deploy.sh` 会按 `MINIHUB_LCD_UI_PANELS` 为选中的风格执行这一步。

可上传的 ZIP 产物（`minihub-ui-<style>-<ver>.zip` 以及 Web/Assets ZIP）：

```bash
python3 tools/pack_store_resources.py --out-dir ci_deploy --ui-style halo
python3 tools/pack_store_resources.py --out-dir ci_deploy --all-ui-styles
```

---

## LCD 屏 UI（`lcd_ui_editor/`）

设备小屏 UI 的树形编辑器：改 `components/minihub_lcd/ui_styles/<style>/` 下的 Brookesia JSON 资产（screens / templates / flows）。纯标准库，只监听本机回环。

```bash
python3 tools/lcd_ui_editor/server.py            # 起服务并打开浏览器
python3 tools/lcd_ui_editor/server.py --port 8791 --no-open
```

保存是**事务性**的：备份 → 写入 → 跑既有的 LCD UI contract 测试（`tools/test_lcd_ui_contract.py`）→ **测试不过就回滚并拒绝保存**。contract 规则仍然只有一份，坏掉的 UI 不会留在磁盘上。写回器保留每个文件原有的排版（资产里混着展开式 / `{"a": 1}` / `{ "a": 1 }` 三种），内容没变的文件完全不会被重写。

`ui_contract.json` **不在**本工具的编辑范围：它是 C++ 侧的名字注册表，不是画面树。详见 [`lcd_ui_editor/README.md`](lcd_ui_editor/README.md)。

---

## LCD 字体（`ui_font/`）

为 `components/minihub_lcd/ui_styles/_shared/fonts/minihub_sc.otf` 子集化思源黑体（UI 文案 ∪
GB2312 一级汉字全集 3755 字）。需要 `pyftsubset` 与 LVGL 自带 OTF（或 `SRC_FONT`）。

```bash
./tools/ui_font/build_subset.sh
MINIHUB_FONT_UI_ONLY=1 ./tools/ui_font/build_subset.sh   # 更小，仅 UI ASCII
```

`collect_chars.py` / `gen_gb2312_l1.py` 生成子集字符表；日常一般跑 shell 包装脚本。

## LCD 设备图标

`components/minihub_lcd/ui_styles/_shared/images/devices/*.png`（Brookesia `device_icons`）。
不要用 Web 的 SVG 直接缩小到 32×32（会糊成斜条）；用专用几何图标脚本重画：

```bash
python3 tools/regen_lcd_device_icons.py   # 需要 Pillow
```

改完后重编并烧录 **storage**。

仅 vendor 的助手（不在本目录）：`MINIHUB_PLUGIN_DIRS` 下插件自己的 `tools/`。
