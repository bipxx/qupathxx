"""Automated enforcement of VS Code / Cursor UI rules (V1-V9)."""

import json
from pathlib import Path
import re

from gui_command_inventory import code_mask
from gui_raw_imgui_inventory import ADAPTERS

ROOT = Path(__file__).resolve().parents[1]
RMLUI_ROOT = ROOT.parent / "rmlui_visual"


def _luminance(hex_color: str) -> float:
    rgb = int(hex_color.lstrip("#"), 16)
    channels = []
    for shift in (16, 8, 0):
        c = ((rgb >> shift) & 0xFF) / 255.0
        channels.append(c / 12.92 if c <= 0.04045 else ((c + 0.055) / 1.055) ** 2.4)
    return 0.2126 * channels[0] + 0.7152 * channels[1] + 0.0722 * channels[2]


def _contrast(a: str, b: str) -> float:
    la, lb = _luminance(a), _luminance(b)
    return (max(la, lb) + 0.05) / (min(la, lb) + 0.05)


def test_v1_single_token_authority():
    rcss = (ROOT / "assets/ui/workspace.rcss").read_text(encoding="utf8")
    assert not re.search(r"#[a-fA-F0-9]{6}\b", rcss), "workspace.rcss must not contain raw #RRGGBB literals"

    components_src = code_mask((ROOT / "cpp/gui_components.hpp").read_text(encoding="utf8"))
    assert "IM_COL32(" not in components_src, "gui_components.hpp must derive colors from design::colors()"
    assert not re.search(r"\b0x[0-9a-fA-F]{6,8}\b", components_src), (
        "gui_components.hpp must not hardcode hex color literals"
    )


def test_v2_surface_elevation_ladder_and_no_canvas_bleed():
    fixture = json.loads((ROOT / "tests/fixtures/colmap-design-system.json").read_text(encoding="utf8"))
    dark = fixture["palettes"]["dark"]
    light = fixture["palettes"]["light"]

    assert (
        _luminance(dark["bg-void"])
        < _luminance(dark["bg-primary"])
        < _luminance(dark["bg-secondary"])
        < _luminance(dark["bg-tertiary"])
        <= _luminance(dark["bg-hover"])
        <= _luminance(dark["bg-elevated"])
    ), "Dark Modern surface elevation ladder must remain strictly monotonic"

    assert (
        _luminance(light["border-subtle"])
        > _luminance(light["border-color"])
        > _luminance(light["border-light"])
    ), "Light Modern borders must progress from subtle to color to light"

    rcss = (ROOT / "assets/ui/workspace.rcss").read_text(encoding="utf8")
    for selector in (r"#quick-pick\b", r"\.workbench-overlay\b"):
        for match in re.finditer(selector + r"[^\{]*\{([^\}]*)\}", rcss):
            assert "box-shadow" not in match.group(1), f"{selector} must not add box-shadow over canvas"

    if RMLUI_ROOT.is_dir():
        for rel in ("src/default_stylesheet.hpp", "src/quick_pick_view.cpp"):
            text = (RMLUI_ROOT / rel).read_text(encoding="utf8")
            assert "box-shadow" not in text, f"{rel} must not use outer box-shadow"


def test_v7_building_blocks_catalogue_and_adapter_registration():
    header = (ROOT / "cpp/gui_components.hpp").read_text(encoding="utf8")
    checks = (ROOT / "cpp/tests/gui_components_checks.hpp").read_text(encoding="utf8")
    blocks = [
        "Badge",
        "StatusPill",
        "Keycap",
        "CalloutBanner",
        "EmptyState",
        "BeginSectionCard",
        "SegmentedControl",
        "PropertyRow",
        "InlineProgress",
        "DisclosureSection",
        "FindBar",
    ]
    for name in blocks:
        assert re.search(rf"\b{name}\s*\(", header), f"Missing building block declaration: {name}"
        assert f"ui::{name}(" in checks, f"Building block not exercised in gui_components_checks.hpp: {name}"
    assert "gui_components.hpp" in ADAPTERS, "gui_components.hpp must be registered as a shared UI adapter"


def test_v7_interactive_components_wire_accessibility():
    header = code_mask((ROOT / "cpp/gui_components.hpp").read_text(encoding="utf8"))
    assert "accessible_button(" in header, "Interactive building blocks must wire accessible_button()"
    assert "accessible_button(id," not in header, "literal_button must pass visible label to accessible_button()"
    assert 'trace_layout(LayoutKind::TextButton, "segment")' not in header, (
        "SegmentedControl must trace actual segment labels"
    )
    assert "accessible_text_edit(" in header, "FindBar input must wire accessible_text_edit()"


def test_v7_zero_raw_imgui_bypasses():
    allowlist = json.loads((ROOT / "tests/fixtures/gui-raw-imgui-allowlist.json").read_text(encoding="utf8"))
    non_empty = {name: entries for name, entries in allowlist.items() if entries}
    assert not non_empty, f"All panel raw-ImGui bypasses must be eliminated: {non_empty}"


def test_v7_live_panel_component_adoption():
    expectations = {
        "cpp/gui_help.hpp": ("Keycap(", "PropertyRow(", "BeginSectionCard(", "EndSectionCard("),
        "cpp/gui_project_inspector.hpp": ("PropertyRow(", "Badge("),
        "cpp/gui_jobs.hpp": ("StatusPill(", "Badge(", "InlineProgress(", "PropertyRow(", "CalloutBanner("),
        "cpp/gui_notifications.hpp": ("StatusPill(", "Badge(", "CalloutBanner(", "PropertyRow("),
        "cpp/gui_batch.hpp": ("InlineProgress(",),
        "cpp/gui_project_density.hpp": ("InlineProgress(", "DisclosureSection("),
        "cpp/gui.cpp": ("EmptyState(", "SegmentedControl(", "FindBar(", "FindBarAction::Next", "FindBarAction::Previous", "object_info_find"),
    }
    for rel, symbols in expectations.items():
        source = (ROOT / rel).read_text(encoding="utf8")
        assert '#include "gui_components.hpp"' in source, f"{rel} must include gui_components.hpp"
        masked = code_mask(source)
        for sym in symbols:
            assert sym in masked, f"{rel} must use {sym}"


def test_v3_v5_v6_workbench_rule_contracts():
    rcss = (ROOT / "assets/ui/workspace.rcss").read_text(encoding="utf8")
    for sel in (r"\.workbench-collection", r"\.workbench-view-header", r"\.workbench-status"):
        m = re.search(rf"(?m)^{sel}\s*\{{([^}}]*)\}}", rcss)
        assert m and "accent" not in m.group(1), f"V3 base chrome {sel} must not spend accent budget"

    spacer = re.search(r"\.workbench-status\s+\.status-spacer\s*\{([^\}]*)\}", rcss)
    assert spacer and "flex: 1" in spacer.group(1), "V5 status bar must separate left/right groups via .status-spacer"
    assert ".workbench-view-header.command-center" in rcss, "V5 command center selector missing"

    actions_src = code_mask((ROOT / "cpp/gui_workbench_actions.hpp").read_text(encoding="utf8"))
    assert "rmlui_visual::ActionRegistry" in actions_src and "actions.add(" in actions_src
    workspace_src = code_mask((ROOT / "cpp/gui_workspace.hpp").read_text(encoding="utf8"))
    assert "ContextKeyService" in workspace_src and "use_context_keys(" in workspace_src
    panel_src = (ROOT / "cpp/gui_bottom_panel.hpp").read_text(encoding="utf8")
    assert "panelPosition == 'bottom'" in panel_src, "V6 contextual alignment predicates must remain wired"


def test_v8_theme_and_high_contrast_parity():
    rcss = (ROOT / "assets/ui/workspace.rcss").read_text(encoding="utf8")
    selectors = [
        ".activity-badge",
        ".workbench-overlay",
        ".workbench-breadcrumbs",
        ".workbench-action-bar",
        ".workbench-status",
        "#quick-pick",
        ".workbench-collection",
        ".workbench-view-header",
    ]
    for selector in selectors:
        assert f".light {selector}" in rcss or f".light .activity {selector}" in rcss, (
            f"Missing Light Modern rule for {selector}"
        )
        assert f"body.contrast {selector}" in rcss or f"body.contrast .activity {selector}" in rcss, (
            f"Missing Windows High Contrast rule for {selector}"
        )

    fixture = json.loads((ROOT / "tests/fixtures/colmap-design-system.json").read_text(encoding="utf8"))
    for mode in ("dark", "light"):
        p = fixture["palettes"][mode]
        assert _contrast(p["text-primary"], p["bg-secondary"]) >= 7.0
        assert _contrast(p["text-secondary"], p["bg-tertiary"]) >= 4.5
        assert _contrast(p["bg-void"], p["accent"]) >= 7.0


def test_ui_rules_doc_covers_v1_through_v9():
    rules = (ROOT / "docs/ui-rules.md").read_text(encoding="utf8")
    for idx in range(1, 10):
        assert re.search(rf"\bV{idx}\b", rules), f"docs/ui-rules.md must define rule V{idx}"
    design_doc = (ROOT / "docs/design-system.md").read_text(encoding="utf8")
    assert "ui-rules.md" in design_doc
