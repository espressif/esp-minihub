# SPDX-FileCopyrightText: 2026 MiniHub Contributors
# SPDX-License-Identifier: Apache-2.0
"""Translate Host C reference prose without replacing Breathe's declarations.

Catalog keys are whole paragraphs with whitespace folded. Backticks stand for
existing inline nodes (parameter names, literals and cross-references). Keys
ending in () also supply descriptions for functions without Doxygen comments.
"""

import json
from pathlib import Path
import re

from docutils import nodes
from sphinx import addnodes
from sphinx.errors import ConfigError
from sphinx.util import logging


CATALOG = Path(__file__).resolve().parents[1] / "zh_CN/plugins_and_api/api_reference/host_c_api.json"
LOGGER = logging.getLogger(__name__)


def _translate_text(node, messages):
    # Sphinx normally removes temporary docfield wrappers after doctree-read.
    # Unwrap just those containers, not the literals or references inside.
    for child in list(node):
        if isinstance(child, nodes.inline) and child.get("translatable"):
            node.replace(child, child.children)
    if not any(isinstance(c, nodes.Text) and c.astext().strip() for c in node):
        return
    inline = [child for child in node if not isinstance(child, nodes.Text)]
    source = "".join(child.astext() if isinstance(child, nodes.Text)
                     else f"`{child.astext()}`" for child in node)
    key = " ".join(source.split())
    if key not in messages:
        if isinstance(node, nodes.paragraph) and re.search(r"[A-Za-z]", key):
            LOGGER.warning("Missing translation in %s: %s", CATALOG.name, key, location=node)
        return
    parts = messages[key].split("`")
    if len(parts) % 2 == 0 or parts[1::2] != [child.astext() for child in inline]:
        raise ConfigError(f"Inline markup mismatch in {CATALOG.name}: {key}")
    node.clear()
    for i, part in enumerate(parts):
        if part:
            node += inline[i // 2] if i % 2 else nodes.Text(part)


def translate(app, doctree):
    if app.config.language != "zh_CN" or app.env.docname != "plugins_and_api/api_reference/host_c_api":
        return
    app.env.note_dependency(str(CATALOG))
    messages = json.loads(CATALOG.read_text(encoding="utf-8"))
    for title in doctree.findall(nodes.title):
        _translate_text(title, messages)

    # Member descriptions nest inside struct descriptions. Visit each
    # paragraph once, leaving signatures and hand-written RST alone.
    for node in doctree.findall(lambda n: isinstance(n, (nodes.paragraph, nodes.rubric))):
        parent = node.parent
        while parent is not None and not isinstance(parent, addnodes.desc_content):
            parent = parent.parent
        if parent is None:
            continue
        if len(node) == 1 and isinstance(node[0], nodes.emphasis):
            _translate_text(node[0], messages)
        else:
            _translate_text(node, messages)

    for content in doctree.findall(addnodes.desc_content):
        if not content.astext().strip():
            name = content.parent.next_node(addnodes.desc_name)
            if name and (text := messages.get(name.astext() + "()")):
                content += nodes.paragraph("", text)


def setup(app):
    app.connect("doctree-read", translate)
    return {"version": "1.0", "parallel_read_safe": True, "parallel_write_safe": True}
