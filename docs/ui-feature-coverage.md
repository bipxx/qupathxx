# UI feature coverage and simplification

Scope: the existing qupathxx desktop and compact API UI. This is a navigation
and preservation review, not a QuPath parity promise or new scientific phase.
Source inventory covers primary panes, native tool controllers, nested windows,
registered modals, menus, shortcuts and conditional capabilities. A source trace
does not claim that every scientific recipe was rerun during this UI change.

## Findings and fixes

| Finding | Evidence from the reviewed UI | Impact and correction | Validation |
| --- | --- | --- | --- |
| Hidden, duplicated navigation and requirements (design/usability smell; medium; high confidence) | Review baseline `gui.cpp:2964`: `BeginCombo("##Tool launcher"`; `gui.cpp:1595`: `BeginMenu("Analyze")`; their `"Gene expression..."` image guards differed | Discovery needed another popup; Project density and Spatial were absent from Analyze. Both now use the same 12-tool inventory and complete controller bindings. Grouped rows are visible, requirements are explained, and model/file browsers remain accessible without an image. | Retained-route/context matrix, missing/duplicate-handler refusal, filtered/empty/translated catalogue and real tool opening |
| Legacy tool frames bypass the shared style (design smell; medium; high confidence) | Review baseline `gui_tma.hpp:261`: `ImGui::GetFontSize()/13.f`; independent placement/constraints also occur in object/pixel/raw classifiers and quantitative channels | Five tool frames now use the shared viewport sizing and localization helper. Content fit applies at first open; later manual/saved/docked dimensions remain user-owned. | First-fit, explicit resize and fresh-session restore checks; affected tool and raw views |
| Fixed empty result/list space (localized design smell; low; high confidence) | Review baseline `gui_tma.hpp:389`: `"core catalog",{0,140.f*scale}`; `gui_project_density.hpp:73`: `"Density images",{0,110}`; `gui_raw.hpp:173`: `{0,150.f*scale}` | TMA preview/catalogue, density image/preview and raw channel tables use the existing content-sized, bounded collection rule. Data, controls, clipping limits and native operations are retained. | Short/long collection bounds, affected TMA/raw views and exact native-data invariants |

The independent code lane found duplicated launch callbacks; the design lane
traced their drifting entry points; the UX lane checked visible discovery,
disabled reasons and exit paths. These findings are usability/maintenance issues.
No deceptive-choice mechanism was found in scope. A broad rewrite of `gui.cpp`
was investigated but deferred: it is unnecessary for these concrete fixes.

## Closed review findings and docking problems

The owner selected implementation after the read-only second review. These are
usability and lifecycle defects; no scientific result defect was demonstrated.
The code quotes below describe the reviewed baseline, not the corrected source.

| Problem | Baseline evidence | Implemented contract and decisive check |
| --- | --- | --- |
| Primary panes could not close | `Begin(localized.c_str(),nullptr,...)` in `GuiWorkspace::begin` | Docked headers have Close; floating frames have native X; Hide is in the placement menu. All four close/reopen through actual native input; hidden visibility survives restart. |
| Active activity buttons only focused | `select(panes[i])` in the rail handler | Clicking the active left pane hides the left group and reclaims viewer space. A second click reveals it. View/task commands always reveal; right/floating panes are unaffected. Native Rml input and layout checks cover these routes. |
| Image could dock on the right | `DockBuilderDockWindow(image_pane,top)` in `default_right` | Image is left/floating; Workflow has the default right dock. Menu commands, native right drops and old layout restoration share enforcement. Valid custom stacks remain. |
| Floating inspectors repeated the title and wasted height | `title("Image")` plus native title; `WorkSize.y*.7f` floating size | One native floating title, border, close/resize controls and initial content fit. Docked panes retain a draggable custom header; later manual/saved size remains owned by the user. |
| Named child editors were undiscoverable | `Dark` returned `No matching tools.` although `Dark/flat correction...` existed | Full English/localized names for Marker rules, Dark/flat, Linear unmixing and Saved stream files appear with the parent caption and open the existing child controller. The 12 parent routes and prerequisites remain. |
| QPTMA export interrupted core editing | `I acknowledge the omitted metadata` and `Export QuPath grid` preceded `TMA views` | QPTMA and CSV live under Export. Replay intent reveals the same tab without changing target IDs. Core edits/undo, exact native CSV/QPTMA and refusal without acknowledgment pass. |
| Completed exports showed inactive import actions | `Apply grid preview` and `Discard grid preview` rendered after export | Preview actions appear with a preview; Cancel appears during an operation. Status/errors and native import/export jobs remain. |

Evidence: `build/ui-docking-lifecycle`. Existing numerical/scientific receipts
remain scoped to their original source; this review does not claim a new science
qualification. Desktop automation was unavailable after documented recovery;
native GL input replays and their captured frames establish rendered behavior.

## Comparison with VS Code

### Current workbench gaps

The November 22 review uses current QuPathXX and `rmlui_visual` source,
Microsoft's workbench and extension guides, the saved VS Code 1.116.0 Windows
walkthrough, and staged QuPathXX captures and replays. The Windows walkthrough
used a clean VS Code profile and an earlier QuPathXX package in French at 200%.
The staged replays cover later layout, navigation, analysis, export, progress,
settings and accessibility changes. The independent Notes lifecycle replay
used the newer sibling checkout. Each desktop result applies to its tested
build and resources.

VS Code's Activity Bar switches view containers. The sidebars can show
several views in the active container. Editors own document tabs and their
local tools. The Panel holds supporting views, and the Status Bar links back
to activity when the Panel is closed. Commands are reusable across menus,
the palette, shortcuts and contextual controls. These roles also give an
extension a predictable place for each contribution.
[VS Code workbench](https://code.visualstudio.com/docs/editing/getting-started/userinterface) ·
[Layout customization](https://code.visualstudio.com/docs/configure/custom-layout) ·
[Command enablement](https://code.visualstudio.com/api/extension-guides/command#enablement-of-commands)

QuPathXX and Notes share the Activity Bar, view headers, portable layout,
region bounds, focus order, action registry, collection and Quick Pick.
QuPathXX maps the shared bounds to its native docks and owns slide and
annotation identities and the scientific operations. The reference
walkthrough exercised Quick Open, editor groups, Panel geometry and the palette
accessibility tree in VS Code. The staged QuPathXX walkthrough checked portable
sidebar restore, narrow headers, the Jobs shortcut from the status bar and
the exposed Windows control tree. The copied project hash matched on exit.
Later replays cover sidebar overflow, Windows UI Automation, Panel alignment,
scoped extension actions, slide sessions and settings. The focused settings
replay and the replay with installed resources passed. The broader Windows
shell and header replays also passed after the French fixture began writing
the typed language setting and the gear-menu replay began using live bounds.
The header replay confirmed that Reset Layout reopened a collapsed sidebar
and the workspace still saved Light.
[Windows reference comparison](../build/native-format-closeout/workbench-header-overflow/installed-replay.log) ·
[Microsoft's layout illustration](https://code.visualstudio.com/assets/docs/editing/userinterface/hero.png) ·
[Earlier Windows walkthrough](../build/native-format-closeout/workbench-annotation-tree/desktop-audit/walkthrough.log) ·
[Sidebar and rail](../build/native-format-closeout/workbench-vscode-audit/sidebar-mounts/mounted-sidebars.png) ·
[Quick Pick](../build/native-format-closeout/workbench-vscode-audit/quick-pick/shared-picker.png) ·
[Installed export](../build/native-format-closeout/workbench-job-origins/installed-replay.log) ·
[Packaged Notes](../build/native-format-closeout/workbench-extensions/notes-packaged.log) ·
[Latest shell replay](../build/native-format-closeout/workbench-shared-preferences/windows-shell.log) ·
[Latest header replay](../build/native-format-closeout/workbench-contrast/header.log) ·
[Archive verifier](../tools/ci/bundle_rmlui_visual.py)

#### Verified foundations

- **1. Shared regions and headers.** Independent sidebar selection, focus and
  portable restore passed in both hosts. The Windows Panel has verified
  resize, maximize, close and reopen routes. The French 200% sidebar replay
  also checked pointer and keyboard selection, Tab into native content and
  exact camera, slide RGB and project bytes.
  [Sidebar replay](../build/native-format-closeout/workbench-sidebar/windows-final.log) ·
  [Panel replay](../build/native-format-closeout/workbench-panels-first-docked.log) ·
  [Notes replay](../build/native-format-closeout/workbench-extensions/notes-packaged.log)

- **2. Shared view placement.** View declarations supply the picker, drop
  targets and reusable sidebar docks. Native Results and Selection and version
  3 extension views use the same placement and focus routes. The Windows
  replay at 200% moved Archived Results by keyboard to the primary sidebar and
  by drag to the secondary sidebar. End and Shift+F10 opened the exact older
  run, and its CSV matched. Portable reopen restored the archive, and the
  same sidebar displayed native Selection. The installed app restored its
  primary sidebar and the export action for kept result 2. Notes checked
  row identity and focus after a move, disabled and missing packages, and
  returning the view to its home Panel. The bottom Panel supports editor
  alignment and full width, with verified sidebar height, camera, RGB and
  saved project at 200%.
  [Native sidebar mounts](../cpp/gui_workspace.hpp) ·
  [Placement replay](../build/native-format-closeout/workbench-shared-placement/extensions-final.log) ·
  [Installed replay](../build/native-format-closeout/workbench-shared-placement/installed-replay.log) ·
  [Notes replay](../build/native-format-closeout/workbench-shared-placement/notes.log) ·
  [Panel alignment replay](../build/native-format-closeout/workbench-panel-alignment/native-hit-testing.log) ·
  [VS Code view movement](https://code.visualstudio.com/docs/configure/custom-layout#drag-and-drop-views-and-panels)

- **3. Shared shell composition across hosts.** `WorkbenchLayout` provides
  the region bounds and both bottom Panel alignments. The focus cycle skips
  closed regions. Notes mounts its current draft in the editor region.
  QuPathXX uses the same geometry for its native docks. The staged Windows
  replay covered resize, maximize and portable restore at 200% while
  preserving the camera, sampled slide RGB and project bytes. The independent
  Notes replay checked the exact draft, both alignments, collapse, focus in
  both directions and portable reopen on Windows and Ubuntu.
  [Shared layout and focus API](../../rmlui_visual/include/rmlui_visual/workbench_layout.hpp) ·
  [Staged Windows shell replay](../build/native-format-closeout/workbench-shared-layout/windows-shell.log) ·
  [Relocated SDK on Windows](../build/native-format-closeout/workbench-shared-layout/notes-final.log) ·
  [Relocated SDK on Ubuntu](../build/native-format-closeout/workbench-shared-layout/linux-sdk.log) ·
  [VS Code workbench regions](https://code.visualstudio.com/api/ux-guidelines/overview)

- **4. Per-tab actions and editor groups.** The two hosts share stable tab IDs,
  close and pin actions, drag and keyboard reorder, and two groups with their
  own selection and order. At 200%, QuPathXX moved a same-named slide, restored
  both groups and verified focus, exact RGB, both calibrated scale bars,
  registered annotations, native analysis scope and unchanged project bytes.
  Notes verified exact same-named draft bodies, pinning, drag, and tab actions
  from the relocated SDK on Windows and Ubuntu.
  [Shared editor model](../../rmlui_visual/include/rmlui_visual/editor_groups.hpp) ·
  [QuPathXX replay](../build/native-format-closeout/workbench-editor-groups/windows-verified.log) ·
  [Notes replay](../build/native-format-closeout/workbench-editor-groups/linux-sdk.log) ·
  [VS Code tabs and editor groups](https://code.visualstudio.com/docs/configure/custom-layout#editor-groups)

- **Shared stacked views.** One `ViewStack` lays out Project and Annotations
  under Project in QuPathXX and Draft and Outline under Writing in Notes.
  Both hosts verified simultaneous bodies, disclosure, pointer and keyboard
  resize and reorder. QuPathXX reopened the portable layout with the saved
  section order, height and focused heading at 200% and returned to tabs with
  the preferred view visible. The replay preserved the exact selected
  annotation, camera, sampled RGB and project bytes.
  Hosts opt in to this presentation for their chosen containers.
  [Shared component](../../rmlui_visual/include/rmlui_visual/view_stack.hpp) ·
  [Staged QuPathXX replay](../build/native-format-closeout/workbench-stacked-views/installed-stack-final.log) ·
  [QuPathXX capture](../build/native-format-closeout/workbench-stacked-views/installed-stack/stack.png) ·
  [Notes replay](../build/native-format-closeout/workbench-stacked-views/notes-final.log) ·
  [VS Code sidebar guidance](https://code.visualstudio.com/api/ux-guidelines/sidebars)

- **Declarative extension contributions.** Version 5 lets a manifest place
  its container in either sidebar or the Panel and choose tabs or stacked
  views. It can declare a primary activity button, contextual actions,
  settings choices and default shortcuts. The same Document Tools manifest
  inspected the exact slide in QuPathXX and the exact draft in Notes, with
  duplicate titles in each host. The staged Windows replay exercised all
  three regions, portable restore and settings-driven availability. Both
  hosts checked stale targets. QuPathXX also checked host and package
  shortcut conflicts and exact camera, sampled RGB and project bytes.
  [Shared manifest](../../rmlui_visual/examples/notes/extensions/org.rmlui-visual.document-tools.rvis.json) ·
  [Staged replay](../build/native-format-closeout/workbench-declarative-extensions/installed-declarative-final.log) ·
  [QuPathXX capture](../build/native-format-closeout/workbench-declarative-extensions/installed-declarative-final/document-tools.png) ·
  [Notes replay](../build/native-format-closeout/workbench-declarative-extensions/notes-final.log) ·
  [VS Code contribution points](https://code.visualstudio.com/api/references/contribution-points)

- **Local extension lifecycle.** QuPathXX and Notes share the package store.
  The staged QuPathXX replay installed Document Tools from the file chooser,
  moved its view, refused an incompatible upgrade and installed a valid one.
  Roll Back restored the earlier view. Removal withdrew the contributions,
  and reinstall restored the view to the saved secondary sidebar. The
  focused checks covered failed writes, stale writers, settings and disabled
  IDs. The packaged app reopened with exact project and package bytes. Notes
  passed the same management operations on Windows and from the relocated
  SDK on Ubuntu.
  [Windows lifecycle replay](../build/native-format-closeout/workbench-extension-lifecycle/windows-focused.log) ·
  [Reinstalled view](../build/native-format-closeout/workbench-extension-lifecycle/focused/desktop/reinstalled.png) ·
  [Packaged startup](../build/native-format-closeout/workbench-extension-lifecycle/packaged-identity.log) ·
  [Notes on Windows](../build/native-format-closeout/workbench-extension-lifecycle/notes-replay.log) ·
  [Installed Notes on Ubuntu](../build/native-format-closeout/workbench-extension-lifecycle/linux-ci.log)

- **Independent framework delivery.** The versioned CMake package exports
  the model, extensions and workbench targets, public headers, matching
  dependencies, notices and example resources. Clean Notes projects linked
  through `find_package` and replayed from a moved prefix on Windows and on
  Ubuntu under Xvfb. The replay loaded the installed font and manifest files.
  The standalone model and extension imports also work without OpenGL
  discovery. The QuPathXX pinned source route built its workbench target.
  [Windows replay](../build/native-format-closeout/workbench-sdk/installed-notes-replay.log) ·
  [Ubuntu replay](../build/native-format-closeout/workbench-sdk/linux-ci.log) ·
  [Desktop CI](../.github/workflows/rmlui-visual-sdk.yml) ·
  [Framework guide](../../rmlui_visual/README.md#embed-in-an-application)

- **3. Shared analysis actions.** Region, stain estimation, tissue and cell
  actions use registered commands across the Analyze menu, palette, task
  controls and existing shortcuts. Jobs uses those bindings to cancel.
  The Windows origin replay also verified that Open task restores the original
  image and annotation and that Open kept result exports the exact kept run,
  including when a newer run exists.
  [Action bindings](../cpp/gui_workbench_actions.hpp) ·
  [Analysis replay](../build/native-format-closeout/workbench-region-actions/segmentation-actions-final.log) ·
  [Cancel replay](../build/native-format-closeout/workbench-region-actions/cancel-compute-final.log) ·
  [Exact run replay](../build/native-format-closeout/workbench-job-origins/job-origins-final.log)

- **4. Shared browser filters and row actions.** Project and Annotations use
  the same clear and Enter-to-results control and captured row menu. Project
  keeps thumbnails and missing-source actions. Floating and docked
  Annotations use the same filtered tree and selection. The staged Windows
  replay opened the exact same-named image by mouse and keyboard, centered
  and renamed the chosen object, dismissed a removed object's menu, and kept
  the filter and selection while redocking. Saved project bytes matched.
  Notes passed its standalone tree and row action checks with the new framework.
  [Shared controls](../cpp/gui_collection_controls.hpp) ·
  [Annotation tree](../cpp/gui_annotation_tree.hpp) ·
  [Installed shell replay](../build/native-format-closeout/workbench-browser-controls/installed-shell.log) ·
  [Notes replay](../build/native-format-closeout/workbench-browser-controls/notes.log) ·
  [VS Code Tree View](https://code.visualstudio.com/api/extension-guides/tree-view)

- **8. Shared Jobs progress and Results.** The status bar gives Jobs, alerts
  and unsaved state priority. Jobs shows ROI, tissue, cells, both table
  exports, Batch and Density with the native state and captured source and
  destination where applicable. Windows replays at 200% opened Jobs from
  the closed Panel, switched slides, cancelled Batch, reopened its task
  and followed a native failure to Notifications. Hidden Density polling
  verified terminal state, completed-image counts and exact CSV and report
  bytes. Results kept its exact archived exports for all three families.
  Notifications kept its keyboard path actions and history.

  The staged app stopped Batch at 608 of 1,000 images and the native report
  recorded the same completed count. Open task returned to that report.
  Maximizing the Panel exposed the complete paths at 200%. The project
  hash matched on exit.
  [Jobs adapters](../cpp/gui.cpp#L3877) ·
  [Status bar](../cpp/gui_notifications.hpp#L127) ·
  [Jobs replay](../build/native-format-closeout/workbench-job-progress/jobs-replay.log) ·
  [Density replay](../build/native-format-closeout/workbench-job-progress/density-replay.log) ·
  [Exact-run replay](../build/native-format-closeout/workbench-job-progress/results-browser.log) ·
  [Notifications replay](../build/native-format-closeout/workbench-job-progress/activity-replay.log) ·
  [Installed Jobs](../build/native-format-closeout/workbench-job-progress/installed-replay.log) ·
  [VS Code status bar guidance](https://code.visualstudio.com/api/ux-guidelines/status-bar)

- **9. Slide tabs and editor state.** The standalone desktop opens, switches,
  closes and reopens slide tabs by stable image ID. The layout restores tab
  order, active slide, camera and selection against the saved project
  identity and generation. The Windows replay used two identical names and
  distinct annotation selections, verified scoped analysis and exact RGB,
  and restored an empty editor after closing the last tab. Installed
  browsing left the project bytes unchanged and closed without a save
  prompt. Saving a real project edit retained the deliberate view. The shared
  editor model extends this session with pinning and side-by-side groups.
  [Slide session](../cpp/gui_slide_session.hpp) ·
  [Native replay](../build/native-format-closeout/workbench-slide-session/slide-session-capture.log) ·
  [Installed replay](../build/native-format-closeout/workbench-slide-session/installed-replay.log) ·
  [VS Code editor groups](https://code.visualstudio.com/docs/configure/custom-layout#editor-groups)

- **12. Compact headers and local menus.** Help sits with the app menus.
  Language, theme and scale are under the Settings gear. The editor shows
  the active slide name and one row of tools, with excess tools in a picker.
  The Panel keeps two header rows and opens View actions beside its button.
  The sidebar shows More views when a tab is hidden. At 200% in French, the
  native replay reached hidden Workflow by keyboard, returned focus to More
  views on Escape, and switched views without changing the dock, camera,
  sampled RGB or project bytes. The installed app exposed menu roles to
  Windows UI Automation and reopened on Workflow. Notes verified the shared
  overflow on shrink and expansion and the menu bounds at the window edge.
  [Installed menu replay](../build/native-format-closeout/workbench-view-menus/installed-replay.log) ·
  [Full shell replay](../build/native-format-closeout/workbench-view-menus/shell.log) ·
  [Notes replay](../build/native-format-closeout/workbench-view-menus/notes.log) ·
  [VS Code view actions](https://code.visualstudio.com/api/ux-guidelines/views#view-actions)

- **Shared command center and tab tooltips.** QuPathXX puts image search
  and the Command Palette directly in its menu row. Notes uses the same
  component for drafts and commands. At French 200%, the staged app reached
  both routes by keyboard and pointer at 1440 and 640 pixels with the
  sidebars collapsed. Escape restored the launcher. A contextual command
  opened metadata for the correct same-named slide and a modal kept input
  ownership. The project bytes, camera and sampled RGB matched. Notes
  verified clipped tab tooltips below the app bar and above a bottom-edge
  tab. Full tab labels kept their accessible names and focus.
  [Windows replay](../build/native-format-closeout/workbench-command-center/windows-final-focused.log) ·
  [Wide capture](../build/native-format-closeout/workbench-command-center/focused-final/wide.png) ·
  [Compact capture](../build/native-format-closeout/workbench-command-center/focused-final/compact.png) ·
  [Notes on Windows](../build/native-format-closeout/workbench-command-center/notes-replay.log) ·
  [Installed Notes on Ubuntu](../build/native-format-closeout/workbench-command-center/linux-ci.log) ·
  [VS Code Command Center](https://code.visualstudio.com/updates/v1_82#_command-center-now-on-by-default)

- **5. Shared settings and shortcut editor.** QuPathXX and Notes use one
  searchable editor for settings, user and workspace layers, and reset.
  Both assign an unbound action and override a contributed shortcut. The
  Windows replay names the conflicting command and context and checks current
  menu and palette labels, physical invocation, text and modal focus, and
  two separately persisted layouts. Notes verifies the same workflow from
  the relocated SDK on Windows and Ubuntu.
  [Shared preferences editor](../../rmlui_visual/include/rmlui_visual/preferences_editor.hpp) ·
  [Staged Windows replay](../build/native-format-closeout/workbench-shared-preferences/windows-settings-final.log) ·
  [Notes on Windows](../build/native-format-closeout/workbench-shared-preferences/notes-candidate.log) ·
  [Notes on Ubuntu](../build/native-format-closeout/workbench-shared-preferences/linux-sdk.log) ·
  [VS Code settings](https://code.visualstudio.com/docs/configure/settings) ·
  [VS Code keyboard shortcuts](https://code.visualstudio.com/docs/configure/keybindings)

- **6. Localized search and multi-select Quick Pick.** Quick Open, the
  Command Palette, collections and settings share canonical Unicode case
  folding while commands retain their exact IDs and paths. **Open Several
  Slides** keeps checked slides across filters, refuses unavailable rows,
  and focuses the first checked slide after acceptance. The staged Windows
  replay exercised the French catalogue at 200%, preserved the active camera
  and saved project bytes, and passed the existing single-slide workflow.
  The relocated Notes SDK exercised cancellation and canonically equivalent
  draft labels with distinct IDs on Windows and Ubuntu.
  [Shared matcher](../../rmlui_visual/include/rmlui_visual/search_text.hpp) ·
  [Picker contract](../../rmlui_visual/include/rmlui_visual/quick_pick.hpp) ·
  [Staged Windows replay](../build/native-format-closeout/workbench-localized-search/windows-shell.log) ·
  [Notes on Windows](../build/native-format-closeout/workbench-localized-search/notes-windows-utf8.log) ·
  [Notes on Ubuntu](../build/native-format-closeout/workbench-localized-search/linux-sdk.log) ·
  [Unicode default case algorithms](https://www.unicode.org/versions/Unicode17.0.0/core-spec/chapter-3/) ·
  [VS Code Quick Picks](https://code.visualstudio.com/api/ux-guidelines/quick-picks#multiple-selections)

- **7. Shared status, progress and actionable view states.** The status bar
  opens Jobs on the exact live or failed job and Activity on its notice.
  The selected job shows measured progress, full source and output, and
  actions for its native controller. Notes uses the same bar and collection
  widgets for background outline checks. Its installed replay verifies a
  failed check while the editor retains focus, a stale target refusal, a
  retry action and compact keyboard navigation. The desktop replay preserves
  the submitted job and exact project bytes after switching slides.
  [Status actions](../../rmlui_visual/include/rmlui_visual/status_bar.hpp) ·
  [Progress and empty actions](../../rmlui_visual/include/rmlui_visual/collection.hpp) ·
  [Windows Batch replay](../build/native-format-closeout/workbench-shared-status/windows-jobs-native.log) ·
  [Notes on Windows](../build/native-format-closeout/workbench-shared-status/notes-windows-navigation.log) ·
  [Notes on Ubuntu](../build/native-format-closeout/workbench-shared-status/linux-sdk-navigation.log) ·
  [VS Code status bar](https://code.visualstudio.com/api/ux-guidelines/status-bar) ·
  [VS Code notifications](https://code.visualstudio.com/api/ux-guidelines/notifications)

- **8. Searchable UI package management.** Both hosts use one package browser
  and detail view with installed and rollback versions, exact package IDs,
  enablement and compatibility diagnostics. Back restores the search. The
  retained actions carry the package revision into the existing native store
  transaction. The desktop replay exercised both entry points and keyboard
  rollback and removal, with exact project bytes, RGB and moved-view restore.
  The installed Notes replays checked same-titled packages and a stale
  rollback request. [Shared manager](../../rmlui_visual/include/rmlui_visual/extension_manager.hpp) ·
  [Windows package lifecycle](../build/native-format-closeout/workbench-extension-manager/windows-lifecycle-final.log) ·
  [Notes on Windows](../build/native-format-closeout/workbench-extension-manager/notes-windows-final.log) ·
  [Notes on Ubuntu](../build/native-format-closeout/workbench-extension-manager/linux-sdk.log) ·
  [VS Code installed extension management](https://code.visualstudio.com/docs/configure/extensions/extension-marketplace#list-installed-extensions)

- **Contextual analysis discovery.** Empty Results leads to Annotations when
  an image has no selection. Analyze selection uses the current settings for
  the primary selected object. Results shows the live preview, then links
  directly to the exact run after Keep. Export CSV and Save are explicit
  actions. The staged Windows replay at 200% used duplicate slide and
  annotation names and kept Workflow closed. Region values, saved run IDs,
  byte-exact CSV, camera, sampled slide RGB and tissue and cell mask registration
  passed. Reopening the project and replaying each native run verified its
  saved inputs and results.
  [Staged replay](../build/native-format-closeout/workbench-contextual-analysis/windows-contextual-geometry.log) ·
  [Packaged startup](../build/native-format-closeout/workbench-contextual-analysis/packaged-identity.log) ·
  [VS Code view actions and welcome content](https://code.visualstudio.com/api/ux-guidelines/views#_welcome-views)

- **Calibration input and validation.** The Image inspector exposes Edit
  calibration through Windows UI Automation. The two drafts expose their
  exact values and micrometre units. Keyboard and UI Automation can correct
  malformed text before Apply. The staged Windows replay verified native
  nonpositive-value rejection, focus return, stale providers, exact Apply,
  explicit Save and reopen, camera and slide pixels. The broader Windows
  check still exercises keyboard focus and both supplied contrast palettes.
  [Calibration controls](../cpp/gui_calibration_editor.hpp) ·
  [Windows UI Automation](../build/native-format-closeout/workbench-accessible-calibration/windows-uia-final.log)

The required workbench scope covers keyboard access and form validation.
The owner removed dedicated Narrator and screen-reader provider work.

Preferences uses the shared settings form. Add reusable form or table
components with the next workflow that needs them.

#### Additional extension and layout capabilities

9. **Extension-owned live providers.** The Notes Draft Index ships as a
    separate native module built against provider ABI 1. The workbench
    authorizes the module and the draft source by package ID. The manifest
    uses API 6 to bind its commands and declare local Boolean and choice
    context keys. Notes supplies the source and opens drafts by exact scope
    and ID. The relocated Windows and Ubuntu SDK replays verified activation,
    unload, missing capabilities, rejected updates, rollback, and refusal of
    commands captured before unload. QuPathXX passed the managed package and
    host-backed Archived Results replays on the same source archive.
    [Provider ABI](../../rmlui_visual/include/rmlui_visual/provider_plugin.h) ·
    [Windows Notes](../build/native-format-closeout/workbench-live-provider/notes-windows-final.log) ·
    [Ubuntu Notes](../build/native-format-closeout/workbench-live-provider/linux-sdk-final.log) ·
    [Archived Results](../build/native-format-closeout/workbench-live-provider/windows-live-results-final.log) ·
    [VS Code context keys](https://code.visualstudio.com/api/references/when-clause-contexts) ·
    [VS Code extension host](https://code.visualstudio.com/api/advanced-topics/extension-host)

10. **O05 whole-region layout presets and toggles.** View → Layout and the
    Command Palette offer Default, Analysis Focus, and Full-Width Tables.
    Default opens both Side Bars and collapses the Panel. Analysis Focus hides
    the Activity Bar, collapses the Primary Side Bar, and opens the Panel at
    editor width. Full-Width Tables collapses both Side Bars and opens Results
    in the full-width bottom Panel. Toggle Activity Bar Visibility restores the
    previous Side or Top position. Toggle Side Bar Position swaps the sides.
    The workspace `.ini` keeps the preset and any subsequent geometry changes.
    Reset Layout Preset restores the default regions and clears the workspace
    preset override. [Workspace layout](../cpp/gui_workspace.hpp) ·
    [Workspace setting](../cpp/gui_preferences.hpp) ·
    [Native save and reopen checks](../cpp/tests/gui_macro_recorder_checks.hpp)

### Workbench navigation and contributions

The review prioritized independent view groups and action discovery. The
editor stays the central surface, and sidebar commands act on their named
area. Applications supply stable IDs, default view locations and action
metadata. This follows the workbench concepts of independent areas, view
contributions and a searchable command list.
[Workbench layout](https://code.visualstudio.com/docs/editing/getting-started/userinterface) ·
[View and command contribution points](https://code.visualstudio.com/api/references/contribution-points)

| Finding | Before | Improvement |
| --- | --- | --- |
| Design smell, medium severity, high confidence | `GuiWorkspace::select` assigned `active_=i;shown_[i]=true;focus_=i;`. Focusing the right Workflow view changed the activity marker for the left sidebar. | The left activity marker reflects the primary sidebar's selected view. Focusing, floating or moving another view can update its own area selection. |
| Design smell, medium severity, high confidence | `GuiWorkspace::activate` used `if(on_left(j))shown_[j]=false;` to collapse the sidebar. Reopening one view left its peers closed. | Each sidebar has a collapse state and retains view selection, closed views and the native splitter. **View → Layout** and the keyboard can toggle the two sidebars independently. |
| Usability issue, medium severity, high confidence | The Analyze menu called `ui::ToolMenus(tools,tool_context);`. Tool discovery and workflow destinations required knowing the correct menu or task picker. | **View → Command Palette** searches existing commands, workflow destinations and tools. Choosing a result reuses the menu or tool route and its availability rules. |

`Ctrl+Shift+P` opens the Command Palette, `Ctrl+B` toggles the primary sidebar,
and `Ctrl+Shift+B` toggles the secondary sidebar. Arrow keys change the command
selection, Enter activates it, and Escape dismisses the palette.

The framework owns view state, search and the retained Quick Pick surface.
QuPathXX hosts the picker in its native popup stack and dispatches the selected
ID through the same actions as menus and shortcuts. Native docking geometry
and scientific controls are checked through their existing workflows.

### Baseline comparison from 2026-11-10

The workbench navigation implementation above closed baseline findings 1 and
5. The current gap list supersedes this snapshot for prioritization.

Reviewed 2026-11-10 against Microsoft's [workbench anatomy](https://code.visualstudio.com/docs/editing/getting-started/userinterface), [custom layout](https://code.visualstudio.com/docs/configure/custom-layout), [sidebar guidelines](https://code.visualstudio.com/api/ux-guidelines/sidebars) and [view guidelines](https://code.visualstudio.com/api/ux-guidelines/views). The review compared the official workbench image with native captures `final-lifecycle-checks/lifecycle-reopen.png`, `lifecycle-floating.png` and TMA views. Baseline runtime SHA-256 `cb1c996f147eeaa08f9cc052308e76c40498f18c7607ec5444318ed1675df9d6`. Evidence is under `build/ui-docking-lifecycle/vscode-review`.

The main gap is workbench navigation. The shared activity dimensions/selection
indicator, image browser with selected-entry metadata, viewport-local toolbar,
primary close/reopen, persisted visibility and Image placement policy are useful
foundations. VS Code's state/container conventions provide the next practical
reference. Small cosmetic differences do not justify another visual campaign.

All five findings below are usability/design smells with **high confidence**;
none demonstrates a scientific correctness or persistence failure. Priority is
relative within this UI scope. Evidence lines describe the reviewed snapshot.

| Order / severity | Finding and exact evidence | User impact / smallest improvement | Decisive validation |
| --- | --- | --- | --- |
| 1 / medium | **Primary activity selection and focused pane share state.** `gui_workspace.hpp:174`: `active_=i;shown_[i]=true;focus_=i;`; `gui_shell.cpp:145`: `selected=i<4?snapshot.pane==i:`. Floating Image capture shows Project on the left while Image owns the rail marker. | Focusing a right/floating pane changes the left rail's selection even though left content stays put. Separate primary-sidebar selection from focused pane and secondary-sidebar selection. Retain Image left/floating. | Open Project left plus Workflow right; focus right/floating content and confirm the left marker still identifies the left container. Clicking its active activity hides/reveals the left group without affecting the right. |
| 2 / medium | **Workflow mixes object properties, scientific operations, results, tool discovery and source management behind one chooser.** `gui_workflow.hpp:7`: `"Measurements","Region analysis","Threshold tissue mask","Watershed cells","Tables","Tools","Source and files"`; `gui.cpp:1793`: `BeginCombo("##Task"`. | Users must remember hidden locations and distinguish Measurements from Tables. First clarify those labels as Object measurements and Result tables. Then group related analysis operations under an explicit Analysis area; give results/jobs stable visible destinations and keep Tools/source access in clear named routes. Keep every existing controller, option and result. | Trace select annotation → configure/run → review/keep → table/export and running/cancel/error paths; destinations remain visible and the 12 parent/4 child routes and current native controls remain available. |
| 3 / medium | **The viewer toolbar rearranges into multiple rows.** `assets/ui/workspace.rcss:10`: `.toolbar { position: absolute; display: flex; flex-wrap: wrap; align-content: flex-start;`. The 1100px reopen capture shows two rows above the 440px-wide viewer. | Common controls shift vertically and reduce viewing height. Keep selection/drawing/undo in stable groups; place lower-frequency commands in a named, keyboard-accessible overflow menu when width is insufficient. Keep the toolbar above the slide. | At narrow, normal and 200% scale, every command is reachable, groups/order stay predictable, tooltips/shortcuts work, and the viewer/overlay geometry remains correct. |
| 4 / low | **Floating inspectors retain an almost empty command row.** `gui_workspace.hpp:193`: `ui::ActionRow row(extra_actions+1+(docked?1:0));`; line197: `ImGui::InvisibleButton("##Drag panel",{row.field_width(),height});`. Floating Image has one layout button between its native title and image name. | The duplicate heading is fixed, but this row still consumes useful space. Move placement commands to the title/context menu; retain an in-body command row only for actual content actions. Preserve the native X/resize and accessible placement commands. | Floating Image has one title and starts its content directly beneath it. Close, keyboard/context placement, docking, saved geometry and any Project Add/Save actions remain usable. |
| 5 / low | **Sidebar visibility lacks shared global toggle commands.** `gui_workspace.hpp:244` routes Ctrl+1–4 to `select`; `gui.cpp:1630`: `if(ui::MenuItem("Project")) focus_pane(GuiWorkspace::project_pane);`. | Mouse rail toggling works, but keyboard/View routes only reveal named panes. Add shared Toggle primary sidebar / Toggle secondary sidebar actions, with menu, shortcut and optional layout controls using the same dispatcher. Preserve Ctrl+Alt+B for Batch rather than copying VS Code's binding blindly. Coordinate entry placement with the in-progress header work. | Verify mouse/menu/keyboard use the same visibility state, respect modal ownership, restore each side independently and preserve running jobs and user data. |

Code lane: traced pane selection, rendering and command dispatch. Design lane:
checked primary/secondary ownership and seven-task grouping. UX lane: inspected
normal/float/narrow captures, exit/reopen, command density and keyboard routes.
These notes were reconciled into the five findings; no delegated review or new
native build was needed. Existing 37 UI scenarios/17 source contracts retain
only their original passing scope and do not qualify these proposed changes.

Optional capability difference: qupathxx's current floats remain inside the
application (`gui.cpp:309` enables docking, not multi-viewport windows). VS Code
supports detached windows and multi-monitor use. Treat that as a separately
selected feature if researchers need it, not a defect requiring immediate work.

This is a read-only review of application behavior: no app source/resource,
project, runtime or layout change. No commit/merge. Proposed fixes require their
own scoped implementation and checks; no feature or parity phase is selected.

## Detail audit: buttons, repeated sections and wording

Milestone 1 is delivered, 2026-11-11: all twelve findings below have verified
dispositions in the [implementation receipt](benchmarks/ui-workflow-simplification/README.md).
The table preserves baseline evidence and the selected corrections.
Implementation sequencing and acceptance checks are in the
[workflow simplification plan](ui-workflow-simplification-plan.md).

Owner-selected audit, 2026-11-10. Scope is the workbench's Project/Image/
Annotations/Workflow content and existing classifier, density and TMA tools.
Checked six rendered native views (Region, Cells, Tables, Annotations, Pixel
classifier and TMA setup), current handlers and native semantics where wording
could change interpretation. The captures retain their last qualified runtime
identity; concurrent header/Help work is outside this audit. Source quotations
and line numbers are frozen in `build/ui-docking-lifecycle/detail-audit/evidence.json`.
No application changes or additional native build were made by this pass.

These are **12 high-confidence usability/design findings**, grouped by the
smallest useful correction. Medium findings should precede low-priority density
polish. This baseline review predates implementation; the linked receipt owns
the current verification status and residual scope.

| Order / severity | Finding and baseline evidence | Concrete improvement | Check when implemented |
| --- | --- | --- | --- |
| 1 / medium | **The same X means cancel work and hide a panel.** `gui_raw_pixel.hpp:94`: `button("Cancel operation",...ui::Icon::Close)` and `button("Hide panel",...ui::Icon::Close)` are adjacent; their handlers call `jobs_.cancel()` and set `options_.open=false`. Pixel classifier also has an in-body Cancel X below the native window X. | Use Stop/Cancel only for running work; native X closes/hides. Remove duplicate in-body Hide presentation only after routing its existing replay target to the retained close action. Keep tooltip/accessible names explicit. | Cancel and Hide have distinct hit targets/icons; hiding does not cancel work, cancellation does not close, public replay targets remain usable. |
| 2 / medium | **Result navigation appears before there is a result to show.** `gui.cpp:2676`: `ui::Button("Go to tables###ROI tables")` is unconditional; the following Keep action requires `analysis.result()`. Region capture shows table navigation but no Keep button/result. Tables exports consume kept results. | Group result values, Keep and table navigation together. Use **View kept results**; show/enable it when the relevant family has kept rows. For an unkept preview show **Keep this result to include it in tables.** Keep the full Tables destination reachable elsewhere. | Run → Keep → View results reaches the expected family/current image; viewing older kept results is explicit, with no unintended save or discarded preview. |
| 3 / medium | **Two Apply buttons commit different drafts.** `gui.cpp:2387`: `PrimaryButton("Apply object edit")`; line2411: `Button("Apply###Apply object display state")`. The latter also edits reported class probability, which is metadata. | Label the first **Apply object changes** and the second **Apply color and probability**, or split the latter's visual and reported-probability fields into accurately named groups. Do not call the whole operation appearance-only. Disable each until its own draft changes. | Name/class/geometry and color/reported probability apply independently, retain precision and native Undo, and do not commit each other's drafts. |
| 4 / medium | **Object creation and retained results use overlapping verbs.** `gui.cpp:2808`: `Add annotations`; `gui_pixel_classifier.hpp:220`: `Publish class annotations`; `gui_fluorescence.cpp:140`: `Keep fluorescence cells` publishes cell objects, while `Keep fluorescence run` retains a result. | Standardize actual effects: **Add annotations**, **Add cells**, **Keep result** / **Keep training data**, **Save project**, **Export CSV**. Retain separate Add/Keep actions; they are different native operations. Show a brief explanation only at the relevant result step. | Correct native object creation versus archival calls, exact result IDs/rows, persistence, publish guards and Undo remain unchanged. |
| 5 / medium | **Region has overlapping input sections before the main action.** `gui.cpp:2479`: `Image analysis settings`; line2503: `Active inputs`; line2559: `Analysis inputs`. The normal capture repeats profile/current/input terminology before Run. | Use one **Analysis inputs** area: current measurement/white reference first; clearly distinguish **Saved profile: H&E (not applied)** with an explicit **Use profile** action. Keep advanced model files/estimation available through their existing controls or one named advanced route. Do not reintroduce many folded sections. | Saved versus active values are unmistakable; applying a profile remains explicit; OD and supplied-stain modes, calibration and existing editors remain accurate/reachable. |
| 6 / medium | **Preview and kept results have inconsistent labels; Saved can imply disk persistence.** `gui.cpp:2690`: `Saved analysis`; line2695: `Saved channel %d`. Current means above it use `Mean OD R` or `Mean stain 1`. `latest_analysis` may be retained in an unsaved project. | Use **Preview result** and **Kept result**, with each result's own domain-aware channel labels. Keep both when they differ; expose result identity/provenance and recheck state. Explain disk persistence through the existing Save project action/status. | Change active settings after keeping a result: stored values keep their own kind/IDs/calibration labels and remain visually distinguishable from a new preview. |
| 7 / low | **Shortcuts and Undo explanations bloat action captions.** `gui.cpp:2636`: `Analyze region (Ctrl+M)`; `gui_object_classifier.hpp:172`: `Apply predictions (one Undo)`; table export captions include long chords. | Use concise visible verbs: **Run analysis**, **Apply predictions**, **Export CSV**. Put shortcut hints in a consistent trailing hint/tooltip; show **Undo available** after the operation. Keep target IDs and keyboard handlers stable. | Narrow/French/200% labels fit; keyboard hints and accessible names remain available; all shortcuts still route to the same actions. |
| 8 / low | **Export repeats its prompt and re-encodes selected scope in the button.** Tables shows `Export destination`, a `.csv destination` hint and `Choose an export destination.`; the CTA switches among Export image/project cells. | One field label **CSV file**, an example/path hint, and stable **Export CSV**. Scope and table type remain explicit selectors. Show one actionable reason only when an action is unavailable. Preserve currentness and archived-measurement explanations. | Current image/project, cell/live/kept and ROI/tissue variants retain exact native requests; validation errors are visible and output protection remains unchanged. |
| 9 / medium | **Routine density instructions expose implementation terminology.** `gui_project_density.hpp:93`: `Preview cohorts and calibration`; line124: `Cancellation requested. Native geometry/open/save must reach a cancellation point.`; line135 starts `Native default analysis quotas apply.` | **Check inputs** with supporting **Checks image classes and calibration**. Cancellation: **Stopping after the current operation. Completed results are kept.** Use **Previous results folder (optional)**. Put quota/receipt/engine-identity detail in accessible Details; keep save-first, new-folder and actual error/reuse conditions visible. | No promise of immediate cancellation; exact reuse rules, completed output retention, invalid class/calibration feedback and native request inputs stay unchanged. |
| 10 / medium | **TMA labels repeat context and obscure a threshold.** `gui_tma.hpp:279`: `Detected grid name`; repeated Detected rows/columns and Core width/height wrap. Line290: `Missing tissue fraction`; native `tma_dearray.cpp:322` tests `core.tissue_density<o.missing_density`. | **Grid name**, **Rows**, **Columns**, **Width (px)** / **Height (px)** and **Minimum tissue coverage**, with **Cores below this value are marked missing.** Display ordinary values without forced six-zero tails, retaining full editable precision and units. | Below/equal/above-threshold behavior remains native-identical; px/um changes preserve calibrated geometry and exact stored inputs; long locales stay readable. |
| 11 / low | **Classifier stages have weak action hierarchy.** `gui_pixel_classifier.hpp:180` renders non-icon actions through `ui::Button(label)`; the capture gives Train, Predict, Trace, Publish and Keep the same treatment. | Clearly identify **Train → Predict → Add objects** stages. Give the currently available main stage one primary action; keep file/advanced actions secondary and unavailable stages discoverable with their prerequisite. Do not automatically run the next stage. | Model-only and train-first paths, cancellation, contour settings, Keep/Publish separation and all existing controller routes remain. |
| 12 / low | **Measurements repeat labels over several lines.** `gui_measurements.hpp:9,12` renders `Area` once in pixels and again in micrometers, similarly for Length and nucleus values; Annotations capture shows four lines for two quantities. | Compact rows such as **Area: 330 µm² (2640 px²)** and **Length: 74 µm (208 px)**, or aligned unit columns. Keep pixels available and calibration-unknown explicit. Do not rename every Length to Perimeter: the selected geometry may be open. | Exact native values, calibration units, nucleus distinction and literal imported metadata remain readable, including missing calibration and enlarged fonts. |

### Copy and action rules for the next implementation

- One primary action per active stage. Text verbs for scientific actions; icons
  for familiar utilities such as Close, Info, Open, Save and Refresh.
- Use one vocabulary by effect: Add creates objects, Keep retains a result,
  Save project writes the project, Export creates an external file. Never
  merge these operations merely to remove buttons.
- Section titles establish context; field/button labels need not repeat it.
  Show help once at the relevant step, not above every action or while its
  referenced button is absent.
- Preserve mode/channel names, physical units, reported-probability meaning,
  exact result identity, stale/currentness state, validation errors and loss
  acknowledgments. For QPTMA, present actual omissions as a short list using the
  existing native omission report; keep the acknowledgment before export.
- Move technical background into reachable Details, while keeping any condition
  that changes the user's decision beside its control. Preserve literal names,
  scientific inputs, native validation and persisted values.

Not reported as defects: blank space below a short list; needed distinction
between current and retained results; purposeful repeated access to properties
from their context; font/pixel equivalence with VS Code. No scientific control
removal or new native algorithm is selected. Implementation should start with
findings1–6 as a cohesive usability pass and validate affected routes, state,
Undo/data/persistence and locale/scale behavior under the existing build policy.

## Existing feature map

All entries below remain available. Menus and tool rows share one inventory;
existing keyboard handlers, replay target IDs, modal ownership and native action
controllers remain the authorities. The compact API inspector retains a compact
Tools section instead of inserting a long list into its continuous form.

| Family | Retained features | Entry and nested surfaces | Evidence / boundary |
| --- | --- | --- | --- |
| Workspace | Activity rail, viewer toolbar, fit/pan/zoom, undo/redo, object visibility, theme, scale, language, docking/stacking/floating/reset/persistence | View, Language, workspace settings, pane layout icons, Ctrl+1–4 | `gui_workspace.hpp`, `gui_shell.*`, docking/shell/i18n tests; presentation only |
| Whole-region layout (O05) | Default, Analysis Focus, Full-Width Tables, Activity Bar visibility and Side Bar position | View → Layout, Command Palette, Layout Preset setting | Portable workspace `.ini`, including custom geometry, the last visible Activity Bar position, and reset. [Workspace layout](../cpp/gui_workspace.hpp) |
| Action macros | Native C++ recording of registered header, project, viewer and analysis dispatches and workflow focus. Deterministic JSON export and load preserve typed parameter metadata and action context. | Start Macro Recording, Stop Macro Recording, Clear Recorded Macro, Validate Recorded Macro, Run Recorded Macro in the Command Palette. The native recorder API saves and loads `.json` files. | Validation checks registered action availability and optional current-target bindings without dispatching. Run uses the existing action handlers and their live settings. [Macro recorder](../cpp/gui_macro_recorder.hpp) · [Headless checks](../cpp/tests/gui_macro_recorder_checks.hpp) |
| Native desktop CI | Ubuntu 24.04 x86-64 and macOS 15 arm64 Release builds, headless GUI tests and installed smoke checks | `native-desktop` on matching changes, `desktop-cross-platform` through the `desktop_cross_platform` dispatch input | Jobs verify the workbench source pin and inspect the Python-free install and runtime linkage before archiving the desktop. [Native CI](../.github/workflows/native-only.yml) · [Manual desktop CI](../.github/workflows/ci.yml) |
| Projects | New/open/native/QuPath import review, add/readers, save/as, replace/close, recovery/checkpoints | File, Project switcher/settings, registered confirmation dialogs | `gui.cpp`, entry/startup/project/recovery checks; native project services retained |
| Image catalogue | Thumbnails, search, metadata grouping, recent projects, missing-file filter, row actions/relink/remove, rename, metadata/description/tags | Project list, row/context menu, lower metadata inspector | `gui_project_*`, metadata/relink/remove contracts; selection is not image activation |
| Image | Display mode, black/white/gamma/reset, calibration apply/clear/undo, overview, image information/imported properties/analysis profile | Image inspector and registered information/calibration dialogs | `gui_calibration_editor.hpp`, inspector checks; display never changes raw samples |
| Objects | Draw/edit ROI shapes and holes, ordered/multiple selection, visibility/locks, geometry/hierarchy, classes, appearance/probability, historical properties | Annotations and canvas tools; Object information | `gui.cpp`, class/editor/replay checks; native edits and identities unchanged |
| Object exchange | Copy/paste/current plane, GeoJSON import/export, object measurements, scope and compatibility choices | Annotations Import/export, Edit, F6/F7, clipboard shortcuts | Native interchange/export guards, replacement dialog and export workflow checks |
| Measurements | Shape values, calibrated/unknown units, mean RGB and captured cell features | Workflow → Measurements | `gui_measurements.hpp`, sampling and exact native result evidence |
| Region | OD/stains, sampling/intensity options, image profile, model files/estimation, run/cancel/keep/recheck/provenance | Workflow → Region analysis; native shortcuts | Existing analysis/stain controllers and retained-result/export tests |
| Tissue | Feature/threshold/smoothing/grid/area options, preview, contours/add annotations, keep/recheck/provenance | Workflow → Threshold tissue mask | `gui_tissue.hpp`, tissue/contour/archive checks; native kernels unchanged |
| Cells | Detector/features/grid/area options, nuclei/body preview, publish/keep/recheck/export | Workflow → Watershed cells | Cell workflow checks; selected latest saved run remains distinct from live/project exports |
| Tables | Cells/ROI/tissue, image/project scope, saved/live cell source, current-result requirements, destinations/format/limits, progress/cancel/errors/replacement | Workflow → Tables and result links/shortcuts | `gui_export.hpp`, exact two-kept-run export oracle and protected destinations |
| Object classifiers | Features/training, models, prediction/review/apply, retained training and classifier records | Tools or Analyze → Classifiers; F4 | `gui_object_classifier.hpp`; train capability gates stay native |
| Pixel classifiers | Training/prediction, model files, preview, contours/publish, retained runs, stream export | Tools or Analyze → Classifiers; F5 | `gui_pixel_classifier.hpp`, pixel archive and contour/stream contracts |
| Pixel stream files | Open/verify/read/navigate/close, preview, retained links/relink/remove | Pixel classifiers → Saved stream files | `gui_pixel_stream_browser.hpp`; separate file lifecycle retained |
| Raw pixel classifier | Training/models, preview/files, retained files, streamed contours/replay/apply | Tools or Analyze → Classifiers | `gui_raw_pixel.hpp`; may open file/model tools without an image |
| Quantitative image | Display/axes/series, native data measurements/exports, results, retained analysis/verification/removal | Raw channels F2/toolbar; Tools or Analyze → Project tools | `gui_raw.hpp`; quantitative-image gate and reader integration preserved |
| Spatial analysis | Source/target selection, distances/neighborhood/density options, tissue/exclusions, run/cancel/keep/recheck/export/catalogue | Spatial toolbar; Tools or Analyze → Spatial and fluorescence | `gui_spatial.hpp`; all spatial operations remain native |
| Project density | Saved project/image/class cohorts, preview/calibration, run/cancel/resume/reuse, outputs/status | Tools or Analyze → Project tools | `gui_project_density.hpp`; saved-project requirement and native density service retained |
| Project batch | ROI/tissue/cells/pixel/raw modes, filters, selected/TMA scopes, budgets/checkpoints/resume/report/cancel | Tools or Analyze → Project tools; Ctrl+Alt+B; TMA per-core batch | `gui_batch.hpp`; no batch state machine or defaults changed |
| TMA | Detect/import/manual grid, preview/apply/discard, core selection/missing/case/geometry, rows/columns, grid labels/translation, batch, metadata/QPTMA export | TMA menu; Tools/Analyze; Core/Grid/Export tabs | `gui_tma.hpp`; creation/undo, replay target membership and native import/export retained |
| Fluorescence | Segmentation inputs, sampling, preview, records/provenance/export, correction/unmixing domain choices | Tools/Analyze → Spatial and fluorescence | `gui_fluorescence.*`; requires an open image, native feature gates retained |
| Fluorescence preparation | Marker rules, dark/flat correction, linear unmixing, their preview/model/result controls | Tools search or Fluorescence cells → named child windows | `gui_marker_rules.*`, `gui_dark_flat.*`, `gui_linear_unmixing.*`; not removed merely because absent from the top-level tool list |
| Gene expression | Dense/backed views, gene selection/normalization/display, ROI summary, comparison and existing capability-specific options | Tools/Analyze; Gene comparison child window | `gui_genes.hpp`, `gui_backed_genes.hpp`; unrelated expression-service work remains separate |
| Registration | Landmark pairs, fit/transform/preview, records/verification/export | Tools/Analyze → Landmark registration | `gui_registration.*`; no transform or geometry change |
| Spatial import | Existing open-format sources including indexed/H5AD paths, input previews, image/project choice, calibration/alignment, validation/commit/cancel | Tools/Analyze → Import spatial expression; file picker | `gui_spatial_import.hpp`, indexed-import/file-picker contracts; native import interpretation retained |
| Source and files | Checksums, active/file source, source review/acceptance, optional output/progress/cancel, recorded source state | Workflow → Source and files | Native fingerprint/source verification; exact stored identity is not relaxed |
| Dialogs and menus | All 13 registered modal kinds, action roles/ownership, cancel/escape/close, replacement and destructive choices | `gui_dialog_contract.hpp` inventory and shared menu components | Existing registry/action tests retained; no modal or target enum entry removed |

The desktop matrices enable OME-Zarr for the existing headless TMA fixture.
`cmake/Tests.cmake` sets `/bigobj` on `qupathxx_gui_shell_tests` for MSVC builds.

## Coverage limits

New validation targets navigation, conditional availability, collection sizing,
normal/scaled/localized rendering and data preservation. Unchanged scientific
recipes reuse their existing source-scoped evidence; this does not assert every
combination, biological acceptance or full QuPath parity. Native tool windows
remain free to expose advanced parameters; simplification removes navigation
duplication and unused layout space rather than scientific controls.

Reviewed: code duplication, design boundaries, navigation/usability, nested
surfaces, conditional tools and exit paths. No deceptive-choice finding was
reported; no checkout, consent or subscription flow exists in this scope.
Tooling: native catalogue/handler/sizing/docking tests, normal/French-200% views,
TMA edits/undo/exact CSV, raw channels/planes/measurement/keep/save/reopen,
public target membership, and existing source contracts. The preservation check
retains 331 static control/result captions across the six affected scientific
tool modules and keeps public input/target enums and all modal definitions exact.

Residual scope: unchanged advanced scientific operations retain their previous
evidence. Integration-only reader, gene and expression changes remain separate
and are not requalified by these UI checks. Unchanged advanced scientific
combinations retain their earlier source-scoped receipts.
