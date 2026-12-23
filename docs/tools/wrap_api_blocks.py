#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 MiniHub Contributors
# SPDX-License-Identifier: Apache-2.0
"""Wrap .. rubric:: blocks in rest_api / mcp RST with styled containers."""

from __future__ import annotations

import re
import string
import sys
from pathlib import Path

RUBRIC = re.compile(r"^\.\. rubric:: (.+)$")
ADORNMENT = re.compile(r"([" + re.escape(string.punctuation) + r"])\1*$")
COMMAND_BOX = ".. container:: mh-api-block mh-api-command"
ENDPOINT = re.compile(r"^(GET|POST|PUT|DELETE|PATCH) (.+)$")
WS_ENDPOINT = re.compile(r"^(GET) (/ws/.+)$")
MCP_TOOL = re.compile(r"^[a-z][a-z0-9_.]+$")


def rubric_class(title: str) -> str:
    lower = title.lower()
    if "attention" in lower:
        return "mh-api-block mh-api-attention"
    if "return" in lower:
        return "mh-api-block mh-api-returns"
    if "parameter" in lower:
        return "mh-api-block mh-api-parameters"
    return "mh-api-block"


def is_endpoint_title(line: str, nxt: str | None) -> bool:
    if nxt is None or not re.fullmatch(r"\^+", nxt):
        return False
    if ENDPOINT.match(line) or WS_ENDPOINT.match(line):
        return True
    if MCP_TOOL.match(line) and "/" not in line:
        return True
    # Combined titles like "GET /api/rules · POST /api/rules/import"
    if " · " in line and ("/api/" in line or line.startswith("GET ") or line.startswith("POST ")):
        return True
    return False


def command_literal(title_line: str) -> str | None:
    if " · " in title_line and "/api/" in title_line:
        parts = [p.strip() for p in title_line.split("·")]
        return "\n\n   ".join(f"``{p}``" for p in parts)
    if ENDPOINT.match(title_line) or WS_ENDPOINT.match(title_line):
        return f"``{title_line.strip()}``"
    if MCP_TOOL.match(title_line):
        return f"``{title_line.strip()}``"
    return None


def indent_block(lines: list[str], spaces: int = 3) -> list[str]:
    prefix = " " * spaces
    out: list[str] = []
    for line in lines:
        if line.strip() == "":
            out.append("")
        else:
            out.append(prefix + line)
    return out


def next_section_start(lines: list[str], i: int) -> int:
    while i < len(lines):
        if RUBRIC.match(lines[i]):
            return i
        # A top-level heading is a boundary regardless of title language or
        # adornment character. Indented examples and nested directives are not.
        if (ADORNMENT.fullmatch(lines[i]) and i + 2 < len(lines)
                and lines[i + 1] and not lines[i + 1][0].isspace()
                and lines[i + 2] == lines[i]):
            return i
        if (lines[i] and not lines[i][0].isspace() and i + 1 < len(lines)
                and ADORNMENT.fullmatch(lines[i + 1])):
            return i
        if lines[i].startswith(".. ") and (i == 0 or not lines[i - 1].strip()):
            return i
        i += 1
    return len(lines)


def collect_rubric_body(lines: list[str], start: int) -> tuple[list[str], int]:
    i = start
    while i < len(lines) and lines[i].strip() == "":
        i += 1
    # A code/table directive immediately after the rubric is its body; labels,
    # conditional content and existing boxes remain at section level.
    first = i
    if i < len(lines) and re.match(r"\.\. (?:code-block|list-table)::", lines[i]):
        first += 1
    end = next_section_start(lines, first)
    body = lines[i:end]
    while body and body[-1].strip() == "":
        body.pop()
    return body, end


def wrap_text(text: str) -> str:
    lines = text.splitlines()
    out: list[str] = []
    i = 0
    pending_command: str | None = None

    while i < len(lines):
        line = lines[i]
        nxt = lines[i + 1] if i + 1 < len(lines) else None

        if is_endpoint_title(line, nxt):
            out.append(line)
            out.append(nxt)
            i += 2
            pending_command = command_literal(line)
            while i < len(lines) and lines[i].strip() == "":
                out.append(lines[i])
                i += 1
            continue

        if pending_command:
            if line != COMMAND_BOX:
                out.extend([COMMAND_BOX, "", f"   {pending_command}", ""])
            pending_command = None

        m = RUBRIC.match(line)
        if m:
            title = m.group(1)
            body, end = collect_rubric_body(lines, i + 1)
            if not body:
                out.append(line)
                i += 1
                continue
            cls = rubric_class(title)
            out.append(f".. container:: {cls}")
            out.append("")
            out.append(f"   **{title}**")
            out.append("")
            out.extend(indent_block(body))
            out.append("")
            i = end
            continue

        out.append(line)
        i += 1

    return "\n".join(out) + "\n"


def wrap_file(path: Path) -> None:
    text = path.read_text(encoding="utf-8")
    wrapped = wrap_text(text)
    if wrapped != text:
        path.write_text(wrapped, encoding="utf-8")
        print(f"wrapped: {path}")


def main(argv: list[str]) -> int:
    root = Path(__file__).resolve().parents[1]
    targets = argv[1:] or [
        "en/plugins_and_api/api_reference/rest_api.rst",
        "zh_CN/plugins_and_api/api_reference/rest_api.rst",
        "en/plugins_and_api/api_reference/mcp_api.rst",
        "zh_CN/plugins_and_api/api_reference/mcp_api.rst",
    ]
    for rel in targets:
        wrap_file(root / rel)
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv))
