#!/usr/bin/env python3
"""Static QML Accessibility (A11y) auditor for LibreConnect.

Enforces repository accessibility invariants across qml/*.qml in CI and locally:
  - A11Y001: Symbol/icon-only or textless AppButton must declare Accessible.name
  - A11Y002: TextInput / TextField must declare Accessible.name
  - A11Y003: Editable TextInput must declare activeFocusOnTab: true
  - A11Y004: ComboBox (or inline component subclassing ComboBox) must declare Accessible.name
  - A11Y005: Dialogs with Accessible.role: Accessible.Dialog must move focus on open
  - A11Y006: Popup / Menu root must not set LayoutMirroring directly (Qt 6.4 qmllint safety)

Suppress a specific false positive on the opening line (or preceding line) with:
  // a11y-ignore: A11Y00X (short reason)
"""

from __future__ import annotations

import argparse
import glob
import os
import re
import sys
from dataclasses import dataclass
from typing import Iterable, List, Optional, Sequence, Tuple


@dataclass(frozen=True)
class Finding:
    path: str
    line: int
    rule: str
    message: str

    def format(self) -> str:
        return f"{self.path}:{self.line}: [{self.rule}] {self.message}"


@dataclass(frozen=True)
class QmlBlock:
    type_name: str
    start_line: int
    header_prefix: str
    body: str
    direct_body: str


_LETTER_RE = re.compile(r"[A-Za-z\u0600-\u06FF]")
_IGNORE_RE = re.compile(r"//\s*a11y-ignore:\s*([A-Z0-9,\s]+)")


def strip_qml_comments_preserve_lines(source: str) -> str:
    """Replace // and /* */ comments with spaces while keeping newlines and string literals."""
    out: List[str] = []
    i = 0
    n = len(source)
    in_quote: Optional[str] = None
    while i < n:
        ch = source[i]
        if in_quote is not None:
            out.append(ch)
            if ch == "\\" and i + 1 < n:
                out.append(source[i + 1])
                i += 2
                continue
            if ch == in_quote:
                in_quote = None
            i += 1
            continue

        if ch in ('"', "'"):
            in_quote = ch
            out.append(ch)
            i += 1
            continue

        if ch == "/" and i + 1 < n and source[i + 1] == "/":
            while i < n and source[i] != "\n":
                out.append(" ")
                i += 1
            continue

        if ch == "/" and i + 1 < n and source[i + 1] == "*":
            out.append("  ")
            i += 2
            while i < n and not (source[i] == "*" and i + 1 < n and source[i + 1] == "/"):
                out.append("\n" if source[i] == "\n" else " ")
                i += 1
            if i < n:
                out.append("  ")
                i += 2
            continue

        out.append(ch)
        i += 1
    return "".join(out)


def _find_matching_brace(text: str, open_idx: int) -> int:
    """Return index of '}' matching '{' at open_idx, ignoring braces inside string literals."""
    depth = 0
    in_quote: Optional[str] = None
    i = open_idx
    n = len(text)
    while i < n:
        ch = text[i]
        if in_quote is not None:
            if ch == "\\" and i + 1 < n:
                i += 2
                continue
            if ch == in_quote:
                in_quote = None
            i += 1
            continue
        if ch in ('"', "'"):
            in_quote = ch
        elif ch == "{":
            depth += 1
        elif ch == "}":
            depth -= 1
            if depth == 0:
                return i
        i += 1
    return -1


def _extract_direct_body(block_body: str) -> str:
    """Return only top-level content inside a {...} block (replacing nested {...} with spaces)."""
    out: List[str] = []
    depth = 0
    in_quote: Optional[str] = None
    i = 0
    n = len(block_body)
    while i < n:
        ch = block_body[i]
        if in_quote is not None:
            if depth == 0:
                out.append(ch)
            if ch == "\\" and i + 1 < n:
                if depth == 0:
                    out.append(block_body[i + 1])
                i += 2
                continue
            if ch == in_quote:
                in_quote = None
            i += 1
            continue
        if ch in ('"', "'"):
            in_quote = ch
            if depth == 0:
                out.append(ch)
        elif ch == "{":
            depth += 1
        elif ch == "}":
            depth = max(0, depth - 1)
        elif depth == 0:
            out.append(ch)
        elif ch == "\n":
            out.append("\n")
        i += 1
    return "".join(out)


def extract_qml_blocks(clean_source: str, type_name: str) -> List[QmlBlock]:
    """Extract all QML object blocks of `type_name { ... }` from comment-stripped source."""
    pattern = re.compile(rf"(?m)^(?P<prefix>[^\n]*?)\b{re.escape(type_name)}\s*\{{")
    blocks: List[QmlBlock] = []
    for match in pattern.finditer(clean_source):
        prefix = match.group("prefix")
        # Ignore property declarations or JS function calls like `function Foo() {`
        stripped_prefix = prefix.strip()
        if stripped_prefix.startswith("function "):
            continue
        open_idx = match.end() - 1
        close_idx = _find_matching_brace(clean_source, open_idx)
        if close_idx < 0:
            continue
        start_line = clean_source.count("\n", 0, match.start()) + 1
        body = clean_source[open_idx + 1 : close_idx]
        blocks.append(
            QmlBlock(
                type_name=type_name,
                start_line=start_line,
                header_prefix=stripped_prefix,
                body=body,
                direct_body=_extract_direct_body(body),
            )
        )
    return blocks


def _is_ignored(raw_lines: Sequence[str], line_no: int, rule: str) -> bool:
    """Check whether `rule` is suppressed via `// a11y-ignore:` on line_no or line_no - 1."""
    for idx in (line_no - 1, line_no - 2):
        if 0 <= idx < len(raw_lines):
            m = _IGNORE_RE.search(raw_lines[idx])
            if m:
                tokens = [t.strip() for t in re.split(r"[,\s]+", m.group(1)) if t.strip()]
                if rule in tokens or "ALL" in tokens:
                    return True
    return False


def _has_accessible_ignored(direct_body: str) -> bool:
    return bool(re.search(r"\bAccessible\.ignored\s*:\s*true\b", direct_body))


def _has_accessible_name(direct_body: str) -> bool:
    return bool(re.search(r"\bAccessible\.name\s*:", direct_body))


def audit_qml_text(path: str, raw_source: str) -> List[Finding]:
    findings: List[Finding] = []
    raw_lines = raw_source.splitlines()
    clean = strip_qml_comments_preserve_lines(raw_source)

    def add(line: int, rule: str, msg: str) -> None:
        if not _is_ignored(raw_lines, line, rule):
            findings.append(Finding(path=path, line=line, rule=rule, message=msg))

    # Rule A11Y001: AppButton with missing or symbol-only literal text must declare Accessible.name
    for blk in extract_qml_blocks(clean, "AppButton"):
        if _has_accessible_ignored(blk.direct_body) or _has_accessible_name(blk.direct_body):
            continue
        m_text = re.search(r"(?:^|[;\n])\s*text\s*:\s*([^;\n]+)", blk.direct_body)
        if not m_text:
            add(
                blk.start_line,
                "A11Y001",
                "AppButton has no `text:` binding and no `Accessible.name:`.",
            )
            continue
        val = m_text.group(1).strip()
        is_symbol_literal = (
            len(val) >= 2
            and val[0] in ('"', "'")
            and val[-1] == val[0]
            and not _LETTER_RE.search(val[1:-1])
        )
        m_ternary = re.search(
            r"""\?\s*(?:"([^"]*)"|'([^']*)')\s*:\s*(?:"([^"]*)"|'([^']*)')\s*$""",
            val,
        )
        is_symbol_ternary = False
        if m_ternary:
            left_s = m_ternary.group(1) if m_ternary.group(1) is not None else m_ternary.group(2)
            right_s = m_ternary.group(3) if m_ternary.group(3) is not None else m_ternary.group(4)
            is_symbol_ternary = (not _LETTER_RE.search(left_s)) and (not _LETTER_RE.search(right_s))
        if is_symbol_literal or is_symbol_ternary:
            add(
                blk.start_line,
                "A11Y001",
                f"AppButton uses symbol/icon-only literal text ({val}) without `Accessible.name:`.",
            )

    # Rules A11Y002 & A11Y003: TextInput / TextField Accessible.name and activeFocusOnTab
    for tname in ("TextInput", "TextField"):
        for blk in extract_qml_blocks(clean, tname):
            if _has_accessible_ignored(blk.direct_body):
                continue
            if not _has_accessible_name(blk.direct_body):
                add(
                    blk.start_line,
                    "A11Y002",
                    f"{tname} is missing `Accessible.name:`.",
                )
            if tname == "TextInput":
                is_read_only = bool(re.search(r"\breadOnly\s*:\s*true\b", blk.direct_body))
                if not is_read_only and not re.search(r"\bactiveFocusOnTab\s*:", blk.direct_body):
                    add(
                        blk.start_line,
                        "A11Y003",
                        "Editable TextInput is missing `activeFocusOnTab: true`.",
                    )

    # Rule A11Y004: ComboBox (and inline component subclasses) must declare Accessible.name
    inline_combo_subclasses: List[Tuple[str, bool]] = []
    for blk in extract_qml_blocks(clean, "ComboBox"):
        if _has_accessible_ignored(blk.direct_body):
            continue
        m_comp = re.search(r"(?:^|[;{}])\s*component\s+([A-Z][A-Za-z0-9_]*)\s*:\s*$", blk.header_prefix)
        if m_comp:
            inline_combo_subclasses.append((m_comp.group(1), _has_accessible_name(blk.direct_body)))
            continue
        if not _has_accessible_name(blk.direct_body):
            add(
                blk.start_line,
                "A11Y004",
                "ComboBox is missing `Accessible.name:`.",
            )

    for sub_name, sub_has_default_name in inline_combo_subclasses:
        if sub_has_default_name:
            continue
        for inst in extract_qml_blocks(clean, sub_name):
            if _has_accessible_ignored(inst.direct_body):
                continue
            if not _has_accessible_name(inst.direct_body):
                add(
                    inst.start_line,
                    "A11Y004",
                    f"Inline ComboBox component `{sub_name}` instantiation is missing `Accessible.name:`.",
                )

    # Rule A11Y005: Dialogs with Accessible.role: Accessible.Dialog must move focus on open
    m_dlg = re.search(r"\bAccessible\.role\s*:\s*Accessible\.Dialog\b", clean)
    if m_dlg:
        if "focusPrimaryControl" not in clean and "forceActiveFocus(" not in clean:
            line_no = clean.count("\n", 0, m_dlg.start()) + 1
            add(
                line_no,
                "A11Y005",
                "Dialog sets `Accessible.role: Accessible.Dialog` but does not call `forceActiveFocus()` / `focusPrimaryControl()` on open.",
            )

    # Rule A11Y006: Popup / Menu must not declare LayoutMirroring directly on the popup root
    for pname in ("Popup", "Menu"):
        for blk in extract_qml_blocks(clean, pname):
            if re.search(r"\bLayoutMirroring\.", blk.direct_body):
                add(
                    blk.start_line,
                    "A11Y006",
                    f"{pname} sets `LayoutMirroring` directly on popup root (move it inside `contentItem` for Qt 6.4 qmllint compatibility).",
                )

    return findings


def collect_qml_files(targets: Sequence[str]) -> List[str]:
    files: List[str] = []
    for target in targets:
        if os.path.isdir(target):
            files.extend(sorted(glob.glob(os.path.join(target, "*.qml"))))
        elif os.path.isfile(target):
            files.append(target)
        else:
            files.extend(sorted(glob.glob(target)))
    return sorted(dict.fromkeys(files))


def run_self_test() -> int:
    """Built-in unit tests verifying every rule catches violations and accepts compliant QML."""
    cases: List[Tuple[str, str, List[str]]] = [
        (
            "symbol_button_missing_name",
            'Item { AppButton { text: "✕"; onClicked: {} } }',
            ["A11Y001"],
        ),
        (
            "symbol_ternary_button_missing_name",
            'Item { AppButton { text: playing ? "⏸" : "▶" } }',
            ["A11Y001"],
        ),
        (
            "symbol_button_with_name",
            'Item { AppButton { text: "✕"; Accessible.name: qsTr("Close") } }',
            [],
        ),
        (
            "symbol_button_with_ignore",
            'Item {\n  // a11y-ignore: A11Y001 (decorative test)\n  AppButton { text: "✕" }\n}',
            [],
        ),
        (
            "labeled_button_ok",
            'Item { AppButton { text: qsTr("Play"); onClicked: {} } }',
            [],
        ),
        (
            "text_input_missing_both",
            "Item { TextInput { text: '' } }",
            ["A11Y002", "A11Y003"],
        ),
        (
            "text_input_compliant",
            'Item { TextInput { activeFocusOnTab: true; Accessible.name: qsTr("Search") } }',
            [],
        ),
        (
            "readonly_text_input_only_needs_name",
            'Item { TextInput { readOnly: true; Accessible.name: qsTr("URL") } }',
            [],
        ),
        (
            "combobox_missing_name",
            "Item { ComboBox { model: ['a', 'b'] } }",
            ["A11Y004"],
        ),
        (
            "inline_combobox_instantiation_missing_name",
            "Item { component MyCombo: ComboBox { model: [] } MyCombo { width: 100 } }",
            ["A11Y004"],
        ),
        (
            "inline_combobox_instantiation_compliant",
            'Item { component MyCombo: ComboBox { model: [] } MyCombo { Accessible.name: qsTr("Mic") } }',
            [],
        ),
        (
            "dialog_without_focus_management",
            'Rectangle { Accessible.role: Accessible.Dialog; Accessible.name: qsTr("Prefs") }',
            ["A11Y005"],
        ),
        (
            "dialog_with_focus_management",
            'Rectangle { Accessible.role: Accessible.Dialog; Component.onCompleted: btn.forceActiveFocus() }',
            [],
        ),
        (
            "popup_direct_layout_mirroring",
            "Popup { LayoutMirroring.enabled: true; contentItem: Item {} }",
            ["A11Y006"],
        ),
        (
            "popup_content_item_layout_mirroring_ok",
            "Popup { contentItem: Item { LayoutMirroring.enabled: true } }",
            [],
        ),
        (
            "commented_out_violation_ignored",
            'Item { /* AppButton { text: "✕" } */ // TextInput {}\n }',
            [],
        ),
    ]

    failures = 0
    for name, src, expected_rules in cases:
        got = [f.rule for f in audit_qml_text(f"<test:{name}>", src)]
        if got != expected_rules:
            print(
                f"SELF-TEST FAIL [{name}]: expected {expected_rules}, got {got}",
                file=sys.stderr,
            )
            failures += 1
    if failures:
        return 1
    print(f"check_qml_a11y.py self-test passed ({len(cases)}/{len(cases)} cases).")
    return 0


def main(argv: Optional[Sequence[str]] = None) -> int:
    parser = argparse.ArgumentParser(description="Static QML Accessibility (A11y) auditor for LibreConnect.")
    parser.add_argument(
        "paths",
        nargs="*",
        default=["qml"],
        help="QML files or directories to audit (default: qml).",
    )
    parser.add_argument(
        "--self-test",
        action="store_true",
        help="Run built-in linter self-tests and exit.",
    )
    args = parser.parse_args(argv)

    if args.self_test:
        return run_self_test()

    qml_files = collect_qml_files(args.paths)
    if not qml_files:
        print("ERROR: No QML files matched the given path(s).", file=sys.stderr)
        return 2

    all_findings: List[Finding] = []
    for path in qml_files:
        with open(path, "r", encoding="utf-8") as fh:
            all_findings.extend(audit_qml_text(path, fh.read()))

    if all_findings:
        for finding in all_findings:
            print(finding.format(), file=sys.stderr)
        print(
            f"\nAccessibility audit failed: {len(all_findings)} issue(s) across {len(qml_files)} QML file(s).",
            file=sys.stderr,
        )
        return 1

    print(f"Accessibility audit passed: 0 issues across {len(qml_files)} QML file(s).")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
