#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 MiniHub Contributors
# SPDX-License-Identifier: Apache-2.0
"""Local regression fixtures for the docs extensions (requires Sphinx)."""

import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import patch
from zipfile import ZipFile


EXTENSIONS = Path(__file__).resolve().parents[1] / "_extensions"
sys.path.insert(0, str(EXTENSIONS))

from minihub_figure_kit import interactive_page, tour_script, write_asset
from minihub_kconfig import _parse
from minihub_routes import _handler_calls_auth, _registrations
from wrap_api_blocks import wrap_text


class ToolingTest(unittest.TestCase):
    def test_host_c_translation_is_local_and_preserves_markup(self):
        from docutils import nodes
        from sphinx import addnodes
        from minihub_host_c_zh import translate

        app = SimpleNamespace(config=SimpleNamespace(language="en"),
                              env=SimpleNamespace(docname="plugins_and_api/api_reference/host_c_api", note_dependency=lambda _: None))
        tree = nodes.section()
        heading = nodes.title("", "Functions")
        signature = addnodes.desc_signature("", "Functions")
        arg = addnodes.literal_strong("", "symbol")
        ref = addnodes.pending_xref("", nodes.Text("minihub_adapter_t"), reftarget="minihub_adapter_t")
        body = nodes.inline("", "", nodes.Text("Static "), ref, nodes.Text(" instance name. "),
                            translatable=True)
        param = nodes.paragraph("", "", arg, nodes.Text(" – "), body)
        result = nodes.paragraph("", "", nodes.inline("", "Index, or UINT16_MAX if not found.",
                                                      translatable=True))
        tree.extend([heading, signature, addnodes.desc_content("", param, result)])
        original = tree.pformat()
        translate(app, tree)
        self.assertEqual(tree.pformat(), original)
        app.config.language = "zh_CN"
        app.env.docname = "plugins_and_api/api_reference/module_abi_elf_native_plugins"
        translate(app, tree)
        self.assertEqual(tree.pformat(), original)
        app.env.docname = "plugins_and_api/api_reference/host_c_api"
        translate(app, tree)
        self.assertEqual(heading.astext(), "函数")
        self.assertEqual(signature.astext(), "Functions")
        self.assertIn("实例名", param.astext())
        self.assertIn(arg, param.children)
        self.assertIn(ref, param.children)
        self.assertEqual(result.astext(), "点位索引，未找到时返回 UINT16_MAX。")

    def test_registration_conditions_and_auth_evidence(self):
        body = r"""
httpd_uri_t route = {.uri = "/api/" "fixture", .method = HTTP_GET, .handler = handle};
#if CONFIG_OUTER && \
    CONFIG_EXTRA
#ifdef INNER
  minihub_web_add_uri(
      server, &route);
#elif defined(BACKUP)
  minihub_web_add_uri(server, &route);
#else
  minihub_web_add_uri(server, &route);
#endif
#endif
"""
        first, second, third = _registrations(body)
        self.assertEqual(first["uri"], "/api/fixture")
        for route in (first, second, third):
            self.assertRegex(route["gate"], r"CONFIG_OUTER &&\s+CONFIG_EXTRA")
        self.assertIn("defined(INNER)", first["gate"])
        self.assertIn("!(defined(INNER))", second["gate"])
        self.assertIn("(defined(BACKUP))", second["gate"])
        self.assertIn("!(defined(BACKUP))", third["gate"])
        handler = """static esp_err_t handle(httpd_req_t *request) {
            /* } api_auth(request); */
            log("api_auth(request) }");
            return delegate(request);
        }"""
        self.assertIs(_handler_calls_auth(handler, "handle"), False)
        self.assertIs(_handler_calls_auth(handler, "other"), None)
        self.assertIs(_handler_calls_auth(handler.replace("delegate", "api_auth_any"), "handle"), True)

    def test_kconfig_if_stack_and_help(self):
        rows = _parse("""if A
config ONE
    bool "One"
endif
if B || C
if !D
menuconfig TWO
    bool "Two"
    help
        if this appears in help, leave the guard alone.

        config NOT_A_SYMBOL
endif
config THREE
    bool "Three"
endif
config FOUR
    bool "Four"
""", "Fixture", "test")
        self.assertEqual([(r["name"], r["guards"]) for r in rows], [
            ("ONE", ("A",)), ("TWO", ("B || C", "!D")),
            ("THREE", ("B || C",)), ("FOUR", ()),
        ])
        self.assertIn("config NOT_A_SYMBOL", rows[1]["help"])

    def test_placeholder_url_in_help_is_not_a_link(self):
        from minihub_kconfig import help_rst

        text = "Serves rtsp://<hub-ip>:<port>/cam0 to one viewer."
        self.assertEqual(help_rst(text), "Serves rtsp\\://<hub-ip>:<port>/cam0 to one viewer.")
        # A URL with a real authority stays a link.
        real = "Defaults to https://minihub.espressif.com for the catalog."
        self.assertEqual(help_rst(real), real)

    def test_partial_wrapper_and_bilingual_boundaries(self):
        original = """GET /api/one
^^^^^^^^^^^^

.. container:: mh-api-block mh-api-command

   ``GET /api/one``

.. rubric:: Parameters

`Reference <example.html>`_.

普通中文标题
------------

Regular section
~~~~~~~~~~~~~~~

Stay outside.
"""
        output = wrap_text(original)
        self.assertEqual(output.count("mh-api-command"), 1)
        self.assertIn("   `Reference <example.html>`_.", output)
        self.assertIn("\n普通中文标题\n------------\n", output)
        self.assertIn("\nRegular section\n~~~~~~~~~~~~~~~\n", output)
        self.assertEqual(wrap_text(output), output)

    def test_staged_file_mtime(self):
        with tempfile.TemporaryDirectory() as temporary:
            path = Path(temporary) / "stage" / "asset"
            write_asset(path, b"initial")
            os.utime(path, ns=(1_000_000_000, 1_000_000_000))
            write_asset(path, b"initial")
            self.assertEqual(path.stat().st_mtime_ns, 1_000_000_000)
            write_asset(path, b"edited")
            self.assertEqual(path.read_bytes(), b"edited")
            self.assertNotEqual(path.stat().st_mtime_ns, 1_000_000_000)

    def test_catalog_zip_and_staged_files_agree(self):
        import stage_catalog

        with tempfile.TemporaryDirectory() as temporary:
            docs = Path(temporary)
            widget = docs / "widget"
            csv = widget / "model" / "devices.csv"
            csv.parent.mkdir(parents=True)
            csv.write_text("device_id\nfixture\n")
            staged = docs / "_static" / "catalog"
            zip_path = staged.with_suffix(".zip")
            with patch.object(stage_catalog, "_WIDGET", widget):
                stage_catalog.stage_catalog_assets(staged.parent)
                before = zip_path.read_bytes()
                os.utime(zip_path, ns=(1_000_000_000, 1_000_000_000))
                stage_catalog.stage_catalog_assets(staged.parent)
                self.assertEqual(zip_path.read_bytes(), before)
                self.assertEqual(zip_path.stat().st_mtime_ns, 1_000_000_000)
                with ZipFile(zip_path) as archive:
                    self.assertEqual(archive.read("model/devices.csv"),
                                     (staged / "model" / "devices.csv").read_bytes())

    def test_tour_native_asset_variants(self):
        from stage_architecture import _html as architecture
        from stage_data_flow import _html as data_flow

        for render in (architecture, data_flow):
            self.assertNotIn("L3", render(True))
            self.assertIn("L3", render(False))

    def test_chinese_guide_generated_labels(self):
        from minihub_limits import rows_rst
        from stage_architecture import _html, _svg

        self.assertIn("UTC-12 至 UTC+14", "\n".join(rows_rst("core", "zh_CN")))
        for render in (_html, _svg):
            original = render(True)
            zh = render(True, language="zh_CN")
            self.assertIn("本机环回", zh)
            self.assertNotIn("off by default", zh)
            self.assertNotIn("L3", zh)
            self.assertIn("L3", render(False, language="zh_CN"))
            self.assertEqual(render(True), original)

    def test_public_filter_preserves_inline_markup_and_cjk_sentences(self):
        from docutils import nodes
        from docutils.core import publish_doctree
        from omit_elf_plugin_docs import _strip_generated

        tree = publish_doctree(
            "`Keep <keep.html>`_ and ``host.config``. Exclude L3. Keep **this**.\n\n"
            "保留这句。L3 要隐藏。也保留这句。\n\n"
            "* L3 说明。\n\n  MHMD 说明。\n"
        )
        _strip_generated(SimpleNamespace(tags={"hide_l3"}), tree, "fixture")
        self.assertIn("保留这句。也保留这句。", tree.astext())
        self.assertNotIn("L3", tree.astext())
        self.assertNotIn("MHMD", tree.astext())
        self.assertEqual(next(tree.findall(nodes.reference))["refuri"], "keep.html")
        self.assertEqual(next(tree.findall(nodes.literal)).astext(), "host.config")
        self.assertEqual(next(tree.findall(nodes.strong)).astext(), "this")

    def test_public_profile_rejects_reuse_of_native_output(self):
        from minihub_staged_assets import _stage_assets
        from sphinx.errors import ConfigError

        with tempfile.TemporaryDirectory() as temporary:
            out = Path(temporary)
            (out / "_static").mkdir()
            (out / "_static" / "module_sdk.zip").touch()
            with self.assertRaisesRegex(ConfigError, "public docs need a clean output directory"):
                _stage_assets(SimpleNamespace(tags={"hide_l3"}, outdir=out), SimpleNamespace())
            self.assertTrue((out / "_static" / "module_sdk.zip").is_file())

    @unittest.skipUnless(shutil.which("node"), "Node.js is required for tour behavior")
    def test_tour_controls_and_progress(self):
        js = tour_script().split("<script>", 1)[1].split("</script>", 1)[0]
        mock_dom = """
const assert = require('node:assert/strict');
function element() {
  return {
    events: {}, attrs: {}, children: [], dataset: {pause: 'Pause', play: 'Play'},
    classList: {toggle() {}}, contains(target) { return this.children.includes(target); },
    setAttribute(k,v) { this.attrs[k]=v; }, removeAttribute(k) { delete this.attrs[k]; },
    querySelector() { return {textContent:'title'}; },
    addEventListener(event, callback) { this.events[event]=callback; },
  };
}
const cards=element(), controls=element(), motion=element();
cards.children=[element(),element()];
const ids=Object.fromEntries(
  ['prev','toggle','next','progress','say','tour-announcement'].map(id=>[id,element()]));
const document={getElementById:id=>ids[id],querySelector:q=>q==='.tour-controls'?controls:cards};
const window={matchMedia:()=>motion};
let timer=null;
function setInterval(fn){ assert.equal(timer,null); timer=fn; return 1; }
function clearInterval(id){ assert.equal(id,1); timer=null; }
"""
        behavior = """
assert.equal(controls.hidden,false);
assert.equal(ids.progress.value,1);
timer();
assert.equal(ids.progress.value,2);
assert.equal(ids['tour-announcement'].textContent,undefined);
cards.events.focusin();
assert.equal(timer,null);
cards.events.mouseleave();
assert.equal(timer,null); // hover doesn't resume while a control retains focus
cards.events.focusout({relatedTarget:null});
assert.ok(timer);
ids.toggle.events.click();
assert.equal(timer,null);
ids.next.events.click();
assert.equal(ids.progress.value,1);
assert.equal(cards.children[0].attrs['aria-current'],'step');
assert.equal(ids['tour-announcement'].textContent,'1/2 — title');
motion.events.change({matches:true});
assert.equal(timer,null);
"""
        for reduced in (True, False):
            checks = "assert.equal(timer,null);" if reduced else behavior
            result = subprocess.run(
                ["node", "-e", mock_dom + f"motion.matches={str(reduced).lower()};\n" + js + checks],
                capture_output=True, text=True,
            )
            self.assertEqual(result.returncode, 0, result.stderr)
        html = interactive_page("Fixture", "Lead", [("Step", "步骤", ("角色", "Actor"), "说明")],
                                "Offline", lang="en")
        for expected in ('lang="en"', 'Previous step', 'aria-atomic="true"', "Offline"):
            self.assertIn(expected, html)

    def test_bilingual_generator_tables(self):
        from minihub_kconfig import groups
        from minihub_limits import GROUPS as limits_groups
        from minihub_routes import TITLES
        from minihub_tools import GROUPS as tools_groups

        pages = {
            "routes": "Routes\n======\n\n"
                      + "\n\n".join(f".. minihub-routes:: {group}" for group in TITLES),
            "kconfig": "Kconfig\n=======\n\n"
                       + "\n\n".join(f".. minihub-kconfig:: {group}" for group in groups())
                       + "\n\n.. minihub-features:: minihub",
            "other_tables": "Other\n=====\n\n"
                            + "\n\n".join(f".. minihub-limits:: {g}" for g in limits_groups)
                            + "\n\n.. minihub-js-api::\n\n.. minihub-errors:: messages"
                            + "\n\n.. minihub-errors:: http\n\n.. minihub-errors:: mcp",
            "tools": "Tools\n=====\n\n"
                     + "\n\n".join(f".. minihub-tools:: {group}" for group in tools_groups),
        }
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            for lang in ("en", "zh_CN"):
                with self.subTest(lang=lang):
                    src, out = root / lang, root / f"{lang}-html"
                    src.mkdir()
                    (src / "conf.py").write_text(f"""
import sys
sys.path.insert(0, {str(EXTENSIONS)!r})
extensions = ['minihub_catalog_tables', 'minihub_routes', 'minihub_kconfig',
              'minihub_limits', 'minihub_js_api', 'minihub_errors', 'minihub_tools']
project = 'Fixture'
language = {lang!r}
""", encoding="utf-8")
                    (src / "index.rst").write_text(
                        "Fixture\n=======\n\n.. toctree::\n\n"
                        + "".join(f"   {name}\n" for name in pages), encoding="utf-8")
                    for name, rst in pages.items():
                        (src / f"{name}.rst").write_text(rst + "\n", encoding="utf-8")
                    result = subprocess.run(
                        [sys.executable, "-m", "sphinx", "-nW", "-j", "2", str(src), str(out)],
                        capture_output=True, text=True,
                    )
                    self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                    tools_html = (out / "tools.html").read_text(encoding="utf-8")
                    self.assertNotIn("gen_host_export_symbols.py", tools_html)
                    self.assertIn("pack_store_module.py", tools_html)

    def test_sphinx_incremental_source_and_inventory(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            src = root / "en"
            inputs = root / "inputs"
            icons = root / "_static" / "catalog" / "images" / "devices"
            for directory in (src, inputs, icons):
                directory.mkdir(parents=True)
            (src / "conf.py").write_text(f"""
import sys
from pathlib import Path
sys.path.insert(0, {str(EXTENSIONS)!r})
import minihub_catalog_tables as catalog
catalog._MODEL = Path({str(inputs)!r})
catalog._ICONS = Path({str(icons)!r})
extensions = ['minihub_catalog_tables']
project = 'Fixture'
language = 'en'
""", encoding="utf-8")
            (src / "index.rst").write_text(
                "Fixture\n=======\n\n.. minihub-catalog:: devices\n", encoding="utf-8")
            csv = inputs / "devices.csv"
            csv.write_text("device_id,parameters,primary_param\nfixture,power,power\n")
            out = root / "out"

            def build():
                result = subprocess.run(
                    [sys.executable, "-m", "sphinx", "-nW", "-b", "html", str(src), str(out)],
                    capture_output=True, text=True,
                )
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                return (out / "index.html").read_text(encoding="utf-8")

            self.assertNotIn("fixture.svg", build())
            csv.write_text("device_id,parameters,primary_param\nfixture,brightness,brightness\n")
            self.assertIn("brightness", build())
            icon = icons / "fixture.svg"
            icon.write_text('<svg xmlns="http://www.w3.org/2000/svg" width="1" height="1"/>')
            self.assertIn("fixture.svg", build())
            icon.unlink()
            self.assertNotIn("fixture.svg", build())


if __name__ == "__main__":
    unittest.main()
