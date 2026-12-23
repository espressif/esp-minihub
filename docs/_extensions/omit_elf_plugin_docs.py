# SPDX-FileCopyrightText: 2026 MiniHub Contributors
# SPDX-License-Identifier: Apache-2.0
"""Hide L3 native ELF plugin material from the HTML build.

Public builds add the Sphinx tag ``hide_l3`` and omit L3 chapter files.
Set ``MINIHUB_DOCS_INCLUDE_L3=1`` and use a separate build directory to
build the native SDK and ``.. only:: not hide_l3`` content.
"""

from __future__ import annotations

import os
from posixpath import normpath
import re

from docutils import nodes
from sphinx.errors import ConfigError

# Docnames relative to docs/en or docs/zh_CN (no .rst).
_DOCNAMES = {
    "plugins_and_api/store_plugins/elf_native_plugins",
    "plugins_and_api/api_reference/module_abi_elf_native_plugins",
    "plugins_and_api/api_reference/elf_host_export_sdk",
    "plugins_and_api/api_reference/plugin_sdk_minihub",
    "plugins_and_api/api_reference/plugin_sdk_esp_idf",
    "plugins_and_api/api_reference/plugin_sdk_cjson",
    "plugins_and_api/api_reference/plugin_sdk_mbed_tls",
    "plugins_and_api/api_reference/plugin_sdk_psa_crypto",
    "plugins_and_api/api_reference/plugin_sdk_lwip",
    "plugins_and_api/api_reference/plugin_sdk_freertos",
}

_TITLES = {
    "plugins_and_api/store_plugins/elf_native_plugins": {
        "en": "ELF (native) plugins",
        "zh_CN": "开发 ELF（原生）插件",
    },
    "plugins_and_api/api_reference/module_abi_elf_native_plugins": {
        "en": "Module ABI (ELF native plugins)",
        "zh_CN": "模块 ABI（ELF 原生插件）",
    },
    "plugins_and_api/api_reference/elf_host_export_sdk": {
        "en": "ELF Host export SDK",
        "zh_CN": "ELF Host 导出 SDK",
    },
    "plugins_and_api/api_reference/plugin_sdk_minihub": "Plugin SDK — MiniHub",
    "plugins_and_api/api_reference/plugin_sdk_esp_idf": "Plugin SDK — ESP-IDF",
    "plugins_and_api/api_reference/plugin_sdk_cjson": "Plugin SDK — cJSON",
    "plugins_and_api/api_reference/plugin_sdk_mbed_tls": "Plugin SDK — Mbed TLS",
    "plugins_and_api/api_reference/plugin_sdk_psa_crypto": "Plugin SDK — PSA Crypto",
    "plugins_and_api/api_reference/plugin_sdk_lwip": "Plugin SDK — lwIP",
    "plugins_and_api/api_reference/plugin_sdk_freertos": "Plugin SDK — FreeRTOS",
}

# Deployed HTML omits L3 unless the native profile is explicitly selected.
HIDE_L3 = os.environ.get("MINIHUB_DOCS_INCLUDE_L3") != "1"


def _on_config(app, config) -> None:
    if "hide_l3" not in app.tags:
        return
    patterns = list(config.exclude_patterns)
    for name in sorted(_DOCNAMES):
        pattern = f"{name}.rst"
        if pattern not in patterns:
            patterns.append(pattern)
    config.exclude_patterns = patterns


def _resolve(refdoc: str, target: str) -> str:
    target = target.split("#", 1)[0].strip()
    if target.endswith(".rst"):
        target = target[:-4]
    if not target:
        return ""
    if target.startswith("/"):
        return normpath(target[1:])
    parent = refdoc.rsplit("/", 1)[0] if "/" in refdoc else ""
    return normpath(f"{parent}/{target}" if parent else target)


def _title(docname: str, language: str, fallback: str) -> str:
    title = _TITLES.get(docname, fallback)
    if isinstance(title, dict):
        return title.get(language) or title.get("en") or fallback
    return title


def _on_missing(app, env, node, contnode):
    if "hide_l3" not in app.tags or node.get("reftype") != "doc":
        return None
    docname = _resolve(node.get("refdoc") or "", node.get("reftarget") or "")
    if docname not in _DOCNAMES:
        return None
    raw = contnode.astext()
    target = (node.get("reftarget") or "").split("#", 1)[0]
    if raw == target or raw == docname or "/" in raw:
        text = _title(docname, app.config.language, raw)
        return nodes.inline("", text)
    return contnode


_L3_MARKERS = (
    "L3",
    "minihub-plugin-l3",
    "elf_native_plugins",
    "module_abi",
    "plugin_host",
    "plugin_sdk",
    "MHMD",
    "dlopen",
    "dlclose",
    "MINIHUB_MODULE_ABI",
)
_SENTENCE_BREAK = re.compile(r"(?<=[.!?])\s+|(?<=[。！？])\s*")


def _drop(node: nodes.Node) -> None:
    """Remove ``node``, and its list too if that list became empty."""
    parent = node.parent
    if parent is None or node not in parent:
        return
    parent.remove(node)
    if isinstance(parent, (nodes.bullet_list, nodes.enumerated_list)) and not parent.children:
        _drop(parent)


def _slice_inline(node: nodes.Node, start: int, end: int) -> nodes.Node | None:
    """Copy the marked-up inline text within a plain-text character range."""
    length = len(node.astext())
    if end <= 0 or start >= length:
        return None
    if start <= 0 and end >= length:
        return node.deepcopy()
    if isinstance(node, nodes.Text):
        return nodes.Text(node.astext()[max(0, start):end])
    if isinstance(node, nodes.Element):
        copy = node.copy()
        offset = 0
        for child in node.children:
            kept = _slice_inline(child, start - offset, end - offset)
            if kept is not None:
                copy.append(kept)
            offset += len(child.astext())
        if copy.children:
            return copy
    return None


def _strip_generated(app, doctree, docname) -> None:
    """Legacy fallback for matches outside explicit ``only`` blocks.

    Mixed paragraphs keep the inline structure of the surrounding sentences.
    A bullet goes whole because its first sentence may label the entire item.
    """
    if "hide_l3" not in app.tags:
        return
    for node in list(doctree.findall(nodes.paragraph)):
        text = node.astext()
        if not any(marker in text for marker in _L3_MARKERS):
            continue
        if isinstance(node.parent, nodes.list_item):
            _drop(node.parent)
            continue
        kept: list[tuple[int, int]] = []
        start = 0
        for boundary in (*_SENTENCE_BREAK.finditer(text), None):
            end = boundary.start() if boundary is not None else len(text)
            sentence = text[start:end]
            if sentence.strip() and not any(marker in sentence for marker in _L3_MARKERS):
                kept.append((start, end))
            if boundary is not None:
                start = boundary.end()
        if not kept:
            _drop(node)
            continue
        children = []
        for start, end in kept:
            part = _slice_inline(node, start, end)
            if part is None:
                continue
            if children and children[-1].astext()[-1:] not in ("。", "！", "？"):
                children.append(nodes.Text(" "))
            children.extend(part.children)
        node.clear()
        node.extend(children)


def setup(app):
    if HIDE_L3:
        app.tags.add("hide_l3")
    elif "hide_l3" in app.tags:
        raise ConfigError("MINIHUB_DOCS_INCLUDE_L3=1 conflicts with the hide_l3 tag")
    app.connect("config-inited", _on_config)
    app.connect("missing-reference", _on_missing)
    app.connect("doctree-resolved", _strip_generated)
    return {
        "parallel_read_safe": True,
        "parallel_write_safe": True,
        "version": "1.0",
    }
