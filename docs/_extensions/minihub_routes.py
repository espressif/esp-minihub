# SPDX-FileCopyrightText: 2026 MiniHub Contributors
# SPDX-License-Identifier: Apache-2.0
"""Partial route index extracted from the registration function in minihub_web.c.

The scanner does not evaluate the preprocessor, follow delegated auth checks, or
model runtime branches. This is not a list of reachable routes or a login policy.
"""

from __future__ import annotations

import re
from pathlib import Path

from docutils import nodes
from docutils.parsers.rst import Directive
from docutils.statemachine import StringList
from sphinx.errors import ExtensionError

from minihub_catalog_tables import _table
from minihub_doc_inputs import note_inputs, reset_cache_on_read

ROOT = Path(__file__).resolve().parents[2]
WEB_SRC = ROOT / "components" / "minihub_web" / "minihub_web.c"

# uri prefix (after /api/) -> group key. First match wins, longest prefix first.
GROUPS = [
    ("auth", ("auth",)),
    ("devices", ("points", "devices", "command", "adapters", "device_widgets",
                 "events", "location")),
    ("config", ("config",)),
    ("store", ("store",)),
    ("update", ("update", "ota")),
    ("automation", ("rules", "scenes")),
    ("modules", ("modules", "packs", "hub")),
    ("radios", ("zigbee", "ble_mesh", "matter", "thread", "radio")),
    ("net", ("net", "system")),
    ("dev", ("dev/",)),
    ("pages", ("",)),
]

TITLES = {
    "pages": ("Pages and static assets", "页面与静态资源"),
    "auth": ("Login and session", "登录与会话"),
    "devices": ("Points and devices", "点位与设备"),
    "config": ("Configuration", "配置"),
    "store": ("Store", "商店"),
    "update": ("Update and OTA", "更新与 OTA"),
    "automation": ("Rules and scenes", "规则与场景"),
    "modules": ("Modules, packs and Hub", "模块、包与 Hub"),
    "radios": ("Radio-specific", "按射频划分"),
    "net": ("Network and system", "网络与系统"),
    "dev": ("Developer endpoints", "开发用接口"),
}


_C_LEXEME = re.compile(r"""//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\])*"|'(?:\\.|[^'\\])*'""", re.S)


def _mask(text: str, *, strings: bool) -> str:
    return _C_LEXEME.sub(
        lambda m: re.sub(r"[^\n]", " ", m[0]) if strings or m[0].startswith("/") else m[0],
        text,
    )


def _function_body(text: str, signature: str, masked: str | None = None) -> str | None:
    if masked is None:
        masked = _mask(text, strings=True)
    m = re.search(signature + r"\s*\{", masked, re.M)
    if not m:
        return None
    depth = 1
    for delim in re.finditer(r"[{}]", masked[m.end():]):
        depth += 1 if delim[0] == "{" else -1
        if depth == 0:
            return text[m.end():m.end() + delim.start()]
    return None


def _registrations(body: str) -> list[dict]:
    """One record per registered route, in source order, with its #if gate."""
    out: list[dict] = []
    gated: list[list[str]] = []
    body = _mask(re.sub(r"\\\n", "", body), strings=False)
    tokens = re.compile(r"^[ \t]*#[ \t]*(if|ifdef|ifndef|elif|elifdef|elifndef|else|endif)"
                        r"\b([^\n]*)|(?<!\w)minihub_web_add_uri\s*\(\s*server\s*,\s*&(\w+)\s*\)",
                        re.M)
    for m in tokens.finditer(_mask(body, strings=True)):
        directive, expression, var = m.groups()
        if directive in ("if", "ifdef", "ifndef"):
            expr = expression.strip()
            if directive != "if":
                expr = ("!" if directive == "ifndef" else "") + f"defined({expr})"
            gated.append([expr])
        elif directive == "endif" and gated:
            gated.pop()
        elif directive in ("elif", "elifdef", "elifndef", "else") and gated:
            expr = expression.strip()
            if directive in ("elifdef", "elifndef"):
                expr = ("!" if directive == "elifndef" else "") + f"defined({expr})"
            gated[-1].append(expr)
        elif directive:
            raise ExtensionError(f"minihub-routes: unmatched #{directive} in attach")
        else:
            rec = _find_struct(body, var)
            if rec is None:
                raise ExtensionError(f"minihub-routes: unsupported route declaration for {var}")
            checks = [f"!({expr})" for branches in gated for expr in branches[:-1]]
            checks += [f"({branches[-1]})" for branches in gated if branches[-1]]
            rec["gate"] = checks[0][1:-1] if len(checks) == 1 and checks[0][0] == "(" \
                else " && ".join(checks)
            out.append(rec)
    if gated:
        raise ExtensionError("minihub-routes: unterminated preprocessor branch in attach")
    return out


def _find_struct(body: str, var: str) -> dict | None:
    declarations = re.findall(rf"\bhttpd_uri_t\s+{re.escape(var)}\s*=\s*\{{(.*?)\}}\s*;", body, re.S)
    if len(declarations) != 1:
        return None
    inner = " ".join(declarations[0].split())
    uri = re.search(r"\.uri\s*=\s*([^,]+)", inner)
    method = re.search(r"\.method\s*=\s*HTTP_(\w+)", inner)
    handler = re.search(r"\.handler\s*=\s*(\w+)", inner)
    if not (uri and method and handler):
        return None
    raw_uri = _expand_macro(uri.group(1).strip())
    return {"uri": raw_uri, "method": method.group(1), "handler": handler.group(1),
            "var": var}


_MACRO_FILES = [
    WEB_SRC,
    ROOT / "components" / "minihub_config" / "include" / "minihub_paths.h",
    ROOT / "components" / "minihub_device_widget" / "include" / "minihub_device_widget.h",
]
_TEXT_CACHE: dict[Path, str] = {}


def _file_text(path: Path) -> str:
    if path not in _TEXT_CACHE:
        if not path.is_file():
            raise ExtensionError(f"minihub-routes: {path} not found")
        _TEXT_CACHE[path] = path.read_text(encoding="utf-8", errors="replace")
    return _TEXT_CACHE[path]


def _string_of(token: str) -> str | None:
    """A macro or a local ``const char *`` that holds a URI fragment."""
    patterns = (
        rf"^\s*#define\s+{re.escape(token)}\s+\"([^\"]*)\"",
        rf"{re.escape(token)}\s*=\s*\"([^\"]*)\"",
    )
    for path in _MACRO_FILES:
        text = _file_text(path)
        for pat in patterns:
            m = re.search(pat, text, re.M)
            if m:
                return m.group(1)
    return None


def _expand_macro(raw: str) -> str:
    """Resolve a URI written as ``MINIHUB_IMAGES_URI_PREFIX "*"``."""
    out = ""
    for token in re.findall(r'"[^"]*"|[A-Za-z_]\w*', raw):
        if token.startswith('"'):
            out += token.strip('"')
            continue
        val = _string_of(token)
        if val is None:
            raise ExtensionError(f"minihub-routes: cannot resolve {token} in URI {raw!r}")
        out += val
    return out


def _handler_calls_auth(text: str, handler: str, masked: str | None = None) -> bool | None:
    """Whether a recognized helper is called directly, not whether auth is required."""
    body = _function_body(text, rf"^[ \t]*static\s+esp_err_t\s+{re.escape(handler)}"
                          r"\s*\([^)]*\)", masked)
    if body is None:
        return None
    return bool(re.search(r"\bapi_auth(?:_any)?\s*\(", _mask(body, strings=True)))


def routes() -> list[dict]:
    text = WEB_SRC.read_text(encoding="utf-8", errors="replace")
    masked = _mask(text, strings=True)
    body = _function_body(text, r"^[ \t]*esp_err_t\s+minihub_web_attach\s*\([^)]*\)", masked)
    if body is None:
        raise ExtensionError("minihub-routes: minihub_web_attach definition not found")
    recs = _registrations(body)
    for r in recs:
        r["auth"] = _handler_calls_auth(text, r["handler"], masked)
        r["group"] = _group_of(r["uri"])
    return recs


def _group_of(uri: str) -> str:
    if not uri.startswith("/api/"):
        return "pages"
    tail = uri[len("/api/"):]
    if not tail:
        return "pages"          # GET /api/ — the endpoint index itself
    for key, prefixes in GROUPS:
        if key == "pages":
            continue
        for p in prefixes:
            if p and tail.startswith(p):
                return key
    return "devices"


def routes_rst(group: str, lang: str) -> list[str]:
    zh = lang.startswith("zh")
    en_title, zh_title = TITLES[group]
    header = (["接口", "方法", "认证线索", "注册时的预处理条件"] if zh
              else ["Endpoint", "Method", "Auth evidence", "Registration preprocessor condition"])
    rows = []
    for r in routes():
        if r["group"] != group:
            continue
        rows.append([
            f"``{r['uri']}``",
            r["method"],
            ("直接调用" if zh else "direct helper call") if r["auth"]
            else ("未知" if zh else "unknown"),
            f"``{r['gate']}``" if r["gate"] else "—",
        ])
    if not rows:
        raise ExtensionError(f"minihub-routes: no routes in group {group!r}")
    out = _table(header, [34, 10, 17, 39], rows)
    out[0] = (f".. list-table:: {zh_title}（部分源码索引）" if zh
              else f".. list-table:: {en_title} (partial source index)")
    return out


class RoutesTable(Directive):
    required_arguments = 1
    optional_arguments = 0
    has_content = False

    def run(self):
        env = self.state.document.settings.env
        group = self.arguments[0].strip().lower()
        if group not in TITLES:
            raise self.error(f"unknown route group {group!r} (use one of "
                             f"{', '.join(TITLES)})")
        note_inputs(env, _MACRO_FILES)
        node = nodes.Element()
        self.state.nested_parse(StringList(routes_rst(group, env.config.language)), 0, node)
        return node.children


def setup(app):
    app.add_directive("minihub-routes", RoutesTable)
    reset_cache_on_read(app, _TEXT_CACHE)
    return {"parallel_read_safe": True, "version": "1.0"}
