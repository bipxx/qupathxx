# UI Architecture & Visual Design Rules (VS Code / Cursor Modern)

This document defines the mandatory design and implementation rules for all desktop workbench chrome (`rmlui_visual`), native panels (`cpp/gui*.hpp`, `cpp/gui*.cpp`), stylesheets (`assets/ui/workspace.rcss`), and predesigned building blocks (`cpp/gui_components.hpp`). Automated contract enforcement lives in [`tests/test_gui_ui_rules.py`](../tests/test_gui_ui_rules.py) and [`tests/test_gui_design_contract.py`](../tests/test_gui_design_contract.py).

## Rules Summary

- **V1 — Single Token Authority**: Every color, corner radius, spacing step, border width, and control height comes from [`cpp/gui_design_tokens.hpp`](../cpp/gui_design_tokens.hpp) (backed by [`tests/fixtures/colmap-design-system.json`](../tests/fixtures/colmap-design-system.json)) and [`cpp/gui_stylesheet.hpp`](../cpp/gui_stylesheet.hpp). Neither `assets/ui/workspace.rcss` (`#RRGGBB`) nor `cpp/gui_components.hpp` (`IM_COL32` / `0xRRGGBB` literals) may hardcode color values.
- **V2 — 4-Tier Surface Elevation Ladder**: Chrome follows a quiet, monotonic tonal hierarchy without noisy nested boxes or outer `box-shadow` drop shadows that bleed onto the scientific canvas (`#quick-pick` and `.workbench-overlay` must remain shadow-free outside their borders):
  - **Dark Modern**: `bg-void` (`#111214`) < `bg-primary` (`#181818` activity rail, status bar, menu bar) < `bg-secondary` (`#1f1f1f` sidebars, active editor tab) < `bg-tertiary` (`#252526` cards, toolbars, inactive tab headers) <= `bg-hover` (`#2a2d2e`) <= `bg-elevated` (`#2b2d30` tooltips, floating popups, pressed states).
  - **Light Modern**: Clean neutral elevation (`#ffffff` / `#f8f8f8` / `#f3f3f3`) with progressive borders (`border-subtle` `#ebedf0` lighter than `border-color` `#e2e5e9` lighter than `border-light` `#c5cbd3`).
- **V3 — Accent Restraint Budget**: Semantic `accent` (`#72a4dc` Dark / `#005a9e` Light) is reserved strictly for five roles:
  1. Active indicator stripe (`2dp` Activity Bar left/bottom stripe and active Editor/View tab top indicator).
  2. Primary confirmation CTA (`ui::PrimaryButton` / dialog confirm).
  3. Keyboard focus outline (`focus-border`) and search match highlight (`.quick-pick-match`).
  4. Active toggle/selection state (`.active-indicator`, checkbox checkmark, determinate progress fill, `Tone::Accent` badges).
  5. Unsaved dirty indicator (`.view-close.dirty`) and active Activity Bar badge pill.
- **V4 — Quiet Chrome & Progressive Disclosure**: Sidebars and rows avoid heavy per-row frames. Secondary/expert options use flat disclosure rows (`ui::DisclosureSection` or `ui::CollapsingHeader`); row-level actions (copy property, row context menu, close) stay subtle at rest and brighten on hover/focus. Editor tab label + close control share one continuous tab surface and divider.
- **V5 — Status Bar & Command Center Discipline**:
  - Top bar holds single-row menus on the left and a centered segmented Command Center pill (`[ Quick Open | > ]`) using subtle `border-light` framing and compact fallback on narrow viewports.
  - Bottom Status Bar separates left workspace status/actions (`StatusAlignment::Left`) from right slide telemetry (`StatusAlignment::Right`) via `.status-spacer`, flat transparent rest buttons at `12dp`, and semantic alert highlighting.
- **V6 — ActionRegistry, Context Keys (`when` / `enablement`) & Keycaps**: Commands register once in `rmlui_visual::ActionRegistry`, share visibility (`when`) and availability (`enablement`) via `ContextKeyService` + `WhenClause`, remain discoverable with explicit `disabledReason` explanations when unavailable, and render shortcuts in consistent keycaps (`ui::Keycap`, `.quick-pick-shortcut`).
- **V7 — Predesigned Native Building Blocks**: New native panel widgets must reuse [`cpp/gui_components.hpp`](../cpp/gui_components.hpp) and [`cpp/gui_layout.hpp`](../cpp/gui_layout.hpp) adapters instead of raw `ImGui::` calls. All components support Dark Modern, Light Modern, Windows High Contrast, and 100%–200% DPI without horizontal overflow:

| Component | Purpose | Source |
| --- | --- | --- |
| `ui::Badge` / `ui::StatusPill` | Compact status/count tags with semantic `Tone` | [`cpp/gui_components.hpp`](../cpp/gui_components.hpp) |
| `ui::Keycap` | `+`-split keyboard shortcut caps | [`cpp/gui_components.hpp`](../cpp/gui_components.hpp) |
| `ui::CalloutBanner` | Inline accent-striped info/warning/error notice with optional CTA | [`cpp/gui_components.hpp`](../cpp/gui_components.hpp) |
| `ui::EmptyState` | Centered icon, title, guidance, and primary CTA for empty panes | [`cpp/gui_components.hpp`](../cpp/gui_components.hpp) |
| `ui::BeginSectionCard` / `EndSectionCard` | Tonal `bg_tertiary` grouped card container | [`cpp/gui_components.hpp`](../cpp/gui_components.hpp) |
| `ui::SegmentedControl` | Exclusive capsule switcher | [`cpp/gui_components.hpp`](../cpp/gui_components.hpp) |
| `ui::PropertyRow` | Aligned key-value readout with ellipsis tooltip and optional copy button | [`cpp/gui_components.hpp`](../cpp/gui_components.hpp) |
| `ui::InlineProgress` | Determinate/indeterminate progress track with optional cancel button | [`cpp/gui_components.hpp`](../cpp/gui_components.hpp) |
| `ui::DisclosureSection` | Flat collapsible section header with optional trailing count badge | [`cpp/gui_components.hpp`](../cpp/gui_components.hpp) |
| `ui::FindBar` | Floating inline search bar with match counter, `Aa` toggle, and nav buttons | [`cpp/gui_components.hpp`](../cpp/gui_components.hpp) |

- **V8 — Accessibility, Contrast & DPI Scaling**: Maintain WCAG AAA (`>= 7.0:1`) for primary text (`text_primary` on `bg_secondary`) and primary CTA text (`bg_void` on `accent`), WCAG AA (`>= 4.5:1`) for secondary text (`text_secondary` on `bg_tertiary`), full `.light` and `body.contrast` Windows High Contrast parity across all retained selectors (`.activity-badge`, `.workbench-overlay`, `.workbench-breadcrumbs`, `.workbench-action-bar`, `.workbench-status`, `#quick-pick`, `.workbench-collection`, `.workbench-view-header`), explicit `.keyboard-navigation` focus rings, and overflow-free 100%–200% DPI layout.
- **V9 — Scientific Canvas Inviolability**: Workbench chrome, overlays, themes, tabs, badges, and building blocks must never alter scientific slide RGB pixels, calibration, ROI geometry, object identity, or persisted `.qpxproj` project bytes.
