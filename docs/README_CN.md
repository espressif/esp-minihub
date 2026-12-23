# 文档源码目录

MiniHub **编程指南** 的 RST 源码，使用
[esp-docs](https://github.com/espressif/esp-docs) 构建（与
[esp-idf/docs](https://github.com/espressif/esp-idf/tree/master/docs)、
[esp-matter/docs](https://github.com/espressif/esp-matter/tree/main/docs)
相同工具链）。

构建和预览命令见[仓库工具说明](../tools/README.md)。`docs/tools/` 存放一次性的 RST
维护脚本。

本指南涵盖 Host 架构、OEM Host 定制、Store 插件、量产与 OTA，以及 REST、MCP、C 和
JS 接口。集成与扩展可按本指南的接口契约进行，无需阅读 Core 的 C 源码。

* 英文：[docs/en/](en/index.rst)
* 中文：[docs/zh_CN/](zh_CN/index.rst)

## 按任务查阅

| 目标 | 首读章节 |
|------|----------|
| 查阅固件功能与 Host 架构 | [quick_start/introduction.rst](zh_CN/quick_start/introduction.rst) → [how_the_hub_works/host_architecture_and_runtime.rst](zh_CN/how_the_hub_works/host_architecture_and_runtime.rst) |
| 编译烧录 | [quick_start/getting_started.rst](zh_CN/quick_start/getting_started.rst) |
| OEM Host 产品 | [产品目录](zh_CN/products_and_field/host_products/index.rst) → [Host 定制](zh_CN/products_and_field/host_customization.rst) → [量产](zh_CN/products_and_field/deployment_and_production.rst) |
| Store 插件 (JSON/JS) | [plugins_and_api/store_plugins/plugin_overview.rst](zh_CN/plugins_and_api/store_plugins/plugin_overview.rst) |
| 仅 REST / 自动化 | [how_the_hub_works/device_types_and_widgets.rst](zh_CN/how_the_hub_works/device_types_and_widgets.rst) → [how_the_hub_works/points_and_adapter_configuration.rst](zh_CN/how_the_hub_works/points_and_adapter_configuration.rst) → [plugins_and_api/api_reference/](zh_CN/plugins_and_api/api_reference/index.rst) |
| 参与贡献 | [appendix/contributing.rst](zh_CN/appendix/contributing.rst) |

## 构建

输出目录固定为 **`docs/_build/`**（须在 ``docs/`` 目录下运行 ``build-docs``）。
**不要**在仓库根目录使用 ``--source-dir docs``，否则会在根目录生成多余的 ``/_build/``。

先安装 Doxygen，并确认 `PATH` 中有 `doxygen`。C API 参考需要它从头文件注释生成。
然后在仓库根目录运行：

```bash
python3 -m venv .venv-docs
source .venv-docs/bin/activate
pip install -r docs/requirements.txt
./tools/build_docs.sh          # 英文 + 中文
./tools/build_docs.sh zh_CN    # 仅中文
```

脚本会自动启用已有的 `.venv-docs`，使用 `generic` 目标构建。打开
`docs/_build/zh_CN/html/index.html` 或 `docs/_build/en/html/index.html` 查看结果。

若要显式指定目标，在 `docs/` 中手动运行 `build-docs`，例如：

```bash
cd docs
pip install -r requirements.txt
build-docs -bs html -t esp32s31 -l en
build-docs -bs html -t esp32s31 -l zh_CN
```

以上手动命令的入口为 `docs/_build/zh_CN/esp32s31/html/index.html` 和
`docs/_build/en/esp32s31/html/index.html`。

构建 HTML 时，类型目录快照会随站点发布到 `_static/catalog/`（CSV、设备图标）及 `_static/catalog.zip`，源文件来自
`components/minihub_device_widget/`（Sphinx 配置阶段复制）。
`docs/_extensions/omit_elf_plugin_docs.py` 里 ``HIDE_L3`` 为 true 时，HTML
不收录 ELF 章节，以及包在 ``.. only:: not hide_l3`` 里的段落；同时不再发布
``_sources/`` 中的原始 ``.rst`` 副本，配图也不显示原生模块层。如需发布这些内容，将
``HIDE_L3`` 设为 ``False`` 后重新构建并发布。仓库中的 ``.rst`` 源文件保留。

HTTP 预览（先成功构建）：

```bash
python3 tools/preview_docs.py          # http://127.0.0.1:8765/zh_CN/latest/
python3 tools/preview_docs.py --open # 同时打开浏览器
```

`/` 会跳到 ``/zh_CN/latest/``（``--lang en`` 则跳英文）。这个版本段与线上
``/<lang>/<version>/`` 目录一致，页面里的中英文切换链接在预览和线上解析结果相同；
扁平的 ``/zh_CN/<page>.html`` 也仍然可用。版本名可用 ``--docs-version`` 覆盖。
改 RST 或 Doxygen 头文件后需重新 ``./tools/build_docs.sh``。

`build-docs` 将 Sphinx 警告视为构建失败，与 CI 一致。RST 的行内代码用双反引号；
其中的占位符使用 `APP` 或 `ID`，不加尖括号。中文标题下划线至少与标题的显示宽度相同。

macOS 上的 Homebrew Doxygen 1.18 有时会在写出 XML 或警告日志之前以 SIGBUS 退出。这是 Doxygen 程序本身，不是 RST 错误。``./tools/build_docs.sh`` 对这次崩溃自动重试一次。同一语言连失败两次时，再单独执行 ``./tools/build_docs.sh en`` 或 ``./tools/build_docs.sh zh_CN``。

## C API 参考（Doxygen → esp-docs）

修改 C API 参考时，先更新头文件里的 Doxygen 注释。新增头文件时，将它加入
[`Doxyfile`](Doxyfile) 的 `INPUT`，并在对应的中英文 RST 中用
`.. include-build-file:: inc/HEADER.inc` 引入生成结果，再运行 `./tools/build_docs.sh`。
REST、JS 和 MCP 参考直接维护在中英文 RST 中。

## 中文术语（Matter）

| 英文 | 推荐中文 | 避免 |
|------|----------|------|
| Matter controller / commissioner | Matter 控制器（含配网） | 委员端 |
| commissioning | 配网 | 配对（易与蓝牙配对混淆） |
| commissioner build | 启用 Matter 控制器的固件构建 | 委员端构建 |

## 目录

```
docs/
  README.md / README_CN.md
  requirements.txt
  conf_common.py
  _static/
  _build/             # esp-docs HTML 输出（git 忽略）
  en/                 # 英文 RST，按 toctree 章节分目录
    index.rst
    quick_start/
    how_the_hub_works/
    device_connectivity/
    networking_and_remote_access/
    local_automation/
    plugins_and_api/          # store_plugins/、api_reference/
    products_and_field/       # host_products/、release_notes/
    appendix/
  zh_CN/              # 中文 RST（相对路径与 en/ 对齐）
  module_sdk/         # Host 导出符号白名单
  superpowers/        # 内部设计笔记（不进入 Sphinx toctree）
```
