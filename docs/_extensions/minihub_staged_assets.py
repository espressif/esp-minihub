# SPDX-FileCopyrightText: 2026 MiniHub Contributors
# SPDX-License-Identifier: Apache-2.0
"""Stage generated assets outside the checkout's shared ``_static`` tree."""

import base64
import json
import os
import re
from pathlib import Path

from docutils import nodes
from sphinx import addnodes
from sphinx.errors import ConfigError

from minihub_catalog_tables import stage_data_model_figures
from minihub_figure_kit import write_asset
from omit_elf_plugin_docs import _DOCNAMES
from stage_architecture import stage_architecture_diagram
from stage_boot import stage_boot_diagram
from stage_catalog import stage_catalog_assets, stage_module_sdk_zip
from stage_data_flow import stage_data_flow_diagram
from stage_hero import stage_hero_banner
from stage_net_boot import stage_net_boot_diagram
from stage_ota_flow import stage_ota_update_diagram
from stage_rules import stage_rules_diagram
from stage_source_grid import stage_source_grid_diagram


_SOURCE_STATIC = Path(__file__).resolve().parents[1] / "_static"


def stage_tailscale(staged):
    web = _SOURCE_STATIC.parents[1] / "components/minihub_web/web"
    source = (web / "index.html").read_text(encoding="utf8")
    # The guided configuration stays inert. Only the isolated overview runs UI code.
    shell = source[source.index('<div class="app">'):source.index('<div id="view-system"')]
    shell += source[source.index('<div id="view-config"'):source.index('<div id="view-rules"')]
    shell = re.sub(r' on\w+="[^"]*"', '', shell)
    css = "\n".join((web / path).read_text(encoding="utf8")
                    for path in re.findall(r'<link rel="stylesheet" href="/web/([^"]+)">', source))
    scripts = [path for path in re.findall(r'<script defer src="/web/([^"]+)">', source)
               if path in {"js/config.js", "js/app.js", "js/overview.js", "js/device_widgets.js"}]
    if len(scripts) != 4:
        raise ConfigError("Check MiniHub overview script dependencies")
    renderer = "\n;\n".join((web / path).read_text(encoding="utf8") for path in scripts)
    icons = web.parents[1] / "minihub_device_widget/images/devices"
    images = {name: "data:image/svg+xml;base64," + base64.b64encode(
        (icons / f"{name}.svg").read_bytes()).decode("ascii")
        for name in ("light", "air-conditioner", "sensor_temp_humidity")}
    data = {"html": shell, "css": css, "renderer": renderer, "images": images}
    for lang in ("zh_CN", "en"):
        data[lang] = json.loads((web / "i18n" / f"{lang}.json").read_text(encoding="utf8"))
    demo = Path("tailscale/index.html")
    page = (_SOURCE_STATIC / demo).read_text(encoding="utf8")
    page = page.replace("/*FLOW*/", (_SOURCE_STATIC / "tailscale/flow.js").read_text(encoding="utf8"))
    page = page.replace("/*CONSOLE*/null", json.dumps(data).replace("</", r"<\/"))
    write_asset(staged / demo, page.encode("utf8"))


def _stage_assets(app, config):
    hide_l3 = "hide_l3" in app.tags
    out = Path(app.outdir)
    if hide_l3:
        # Sphinx leaves obsolete files in the HTML output; exclude_patterns
        # cannot make an earlier native build safe to publish in place.
        native_output = [out / "_static" / "module_sdk.zip",
                         *(out / f"{doc}.html" for doc in _DOCNAMES)]
        if any(path.exists() for path in native_output) or any((out / "_sources").rglob("*.txt")):
            raise ConfigError(f"public docs need a clean output directory: {out} contains native "
                              "or raw source output; choose a different --build-dir")
        config.html_copy_source = False
        config.html_show_sourcelink = False

    profile = "public" if hide_l3 else "native"
    # Keep staging out of the publishable HTML directory, and isolate it by
    # output location, language and profile. Unchanged assets retain their mtimes.
    staged = out.parent / ".minihub-staging" / out.name / config.language / profile
    for name in ("minihub_api.css", "minihub_versions.js"):
        write_asset(staged / name, (_SOURCE_STATIC / name).read_bytes())
    weather_dir = _SOURCE_STATIC / "weather"
    if weather_dir.is_dir():
        for png in sorted(weather_dir.glob("*.png")):
            write_asset(staged / "weather" / png.name, png.read_bytes())
    flow = (_SOURCE_STATIC / "rainmaker" / "add_device_flow_preview.html").read_text(encoding="utf-8")
    html_lang = "zh-CN" if config.language == "zh_CN" else "en"
    flow = flow.replace('<html lang="zh-CN">', f'<html lang="{html_lang}">', 1)
    write_asset(staged / "rainmaker" / "index.html", flow.encode("utf-8"))
    stage_tailscale(staged)
    stage_catalog_assets(staged)
    stage_architecture_diagram(hide_l3, staged=staged / "architecture", language=config.language)
    stage_data_flow_diagram(hide_l3, staged=staged / "data_flow")
    stage_data_model_figures(staged=staged / "data_model")
    stage_rules_diagram(staged=staged / "rules")
    stage_ota_update_diagram(staged=staged / "ota_update")
    stage_net_boot_diagram(staged=staged / "net_boot")
    stage_boot_diagram(staged=staged / "boot")
    stage_source_grid_diagram(staged=staged / "source_tree")
    stage_hero_banner(staged=staged / "hero")
    if not hide_l3:
        stage_module_sdk_zip(staged)
    config.minihub_staged_static = str(staged)
    config.html_static_path = [str(staged)]


def _use_staged_assets(app, doctree):
    """Keep authored asset references stable, before Sphinx collects files."""
    doc_dir = Path(app.srcdir) / Path(app.env.docname).parent
    staged = Path(app.config.minihub_staged_static)
    for cls, attr in ((nodes.image, "uri"), (addnodes.download_reference, "reftarget")):
        for node in doctree.findall(cls):
            uri = node[attr]
            if "://" in uri or uri.startswith(("data:", "/")):
                continue
            path = Path(os.path.abspath(doc_dir / uri))
            if path.is_relative_to(_SOURCE_STATIC):
                node[attr] = Path(os.path.relpath(staged / path.relative_to(_SOURCE_STATIC),
                                                 doc_dir)).as_posix()


def setup(app):
    app.add_config_value("minihub_staged_static", "", "env", types=[str])
    app.connect("config-inited", _stage_assets, priority=400)
    app.connect("doctree-read", _use_staged_assets, priority=400)
    return {"env_version": 1, "parallel_read_safe": True, "parallel_write_safe": True}
