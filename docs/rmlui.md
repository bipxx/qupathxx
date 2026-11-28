# RmlUi desktop presentation

The docked desktop uses the `rmlui_visual::workbench` CMake target for its
command center, activity rail, grouped slide toolbar and bottom Panel header.
QuPathXX supplies [workspace.rml](../assets/ui/workspace.rml) and
[workspace.rcss](../assets/ui/workspace.rcss) for its control layout, icon sizes
and themes. It also hosts the slide viewer, inspectors, menus, dialogs and dock
layout. The compact API layout uses its native toolbar.

The app menu groups Help with File, Edit, View and Analyze. **Find project
images** and **Commands** share the same top row. At narrow widths, the
compact **Search** and **>** controls open the same pickers. Language, theme
and UI scale are in the Activity Bar's Settings gear. The editor shows the active
slide name and a single row of tools. **More tools** opens the actions that
do not fit. Tab to the overflow button and press Enter, then use the picker
to choose an action. Point at a shortened tab name or focus the tab to read
its full label below the app bar.

![RmlUi shell over the retained CMU-1 slide](images/rmlui-dark-en.png)

[Light Chinese view](images/rmlui-light-zh-CN.png) ·
[Validation evidence](benchmarks/rmlui-shell/README.md)

## Boundary

The framework owns the RmlUi context, GLFW/OpenGL backend, control layout,
keyboard and pointer routing, tooltips and transactional resource reload.
Applications contribute stable control IDs, labels, availability and selection.
The framework can generate a default activity rail and toolbar from those
contributions. Its standalone example uses a different command set.

The framework stores view order, selection, sizes and collapse by area. QuPathXX
saves the portable state alongside its native docking geometry. It can rebuild
the named regions from the portable state alone. Older layouts are upgraded
when saved. Use **View → Layout**, **Ctrl+B** or **Ctrl+Shift+B** to toggle the
sidebars. Closing one view and collapsing a sidebar are separate actions. The
left activity marker follows the primary sidebar's selection.

Use **Move View** in the Command Palette or **View → Layout** to choose an
inspector and a supported dock location. **Reset View Location** restores one
inspector's default placement. The inspector's layout menu provides the same
placement and reset actions.

Drag **Results** or **Selection** between the bottom Panel and either sidebar, or use
**Move View** in the Command Palette. Drop on the highlighted region or on a
tab at the indicated insertion point. Panel tabs can also be reordered in
their current group. Press **Escape** to cancel a drag or use
**Reset View Location** to return Results to its original tab position.
Moving Results preserves the selected kept run.

When a sidebar runs out of tab space, **More views** lists the hidden tabs
beside the header. Tab to the button and press Enter, then use the arrow keys
and Enter to switch views. Escape returns focus to the same button. The
chosen view takes over the header and body in its existing dock group.

Choose **View → Layout → Stack Project and Annotations** to see both views
in the Project sidebar. Choose it again to return to tabs. Activate a section
heading to collapse or expand it. Drag the line between the sections to resize
them, or focus a section and press **Ctrl+Up** or **Ctrl+Down**. Drag a heading
above or below its neighbor to reorder it. The arrow actions on the headings
also work with Tab and Enter. The workspace saves order, height, collapse, and
which section had focus.

Open the bottom Panel with **Ctrl+Alt+J** or **View → Layout**. The **Analysis**
container has Results, Jobs and Selection. Selection shows measurements for the
active annotation. **Activity** holds the session's notification history and is
also reachable from the status bar. **View actions** opens a menu beside its
header button for collapsing, reordering or moving the selected tab, and for
focusing its content or choosing tabs that do not fit. Clicking a collapsed
tab opens its content.
Choose **Align Panel to Editor** in **View → Layout** or the Command Palette
to put the Panel under the slide and give both sidebars the full height.
Choose **Full-Width Panel** to put it below the sidebars and give tables more
room. The portable layout saves the alignment, height and selected view.
`rmlui_visual` calculates the shared workbench regions and focus order.
The QuPathXX adapter mounts the slide and native docks in those regions. The
independent Notes sample uses the same layout for its draft and retained views.
[Workbench layout API](../../rmlui_visual/include/rmlui_visual/workbench_layout.hpp)

Use **Jobs** in the status bar to open the current background job. A failed
job takes precedence, followed by work still running. The Jobs panel shows
the selected job's progress, source, output and available actions. **Open
task** returns to the original task. **Error** or **Warning** in the status
bar opens its notice in Activity. Background updates keep the editor focus.
[VS Code status bar guidelines](https://code.visualstudio.com/api/ux-guidelines/status-bar) ·
[VS Code notification guidelines](https://code.visualstudio.com/api/ux-guidelines/notifications)

In the standalone desktop, use **Find project images**, **Ctrl+P** or **File → Quick Open** to find
project images by name, path, metadata or tag. Recent slides appear first in
an empty search. Duplicate names show their image IDs, and a missing source
has an explanation on its disabled row.

Use **File → Open Several Slides** or the command of the same name in the
palette to open slides together. Click a row or highlight it with the arrow
keys and press **Ctrl+Space** to toggle it. Different searches can contribute
to the same selection. Select **Open Selected Slides** or press **Enter** to
accept. The first checked slide receives focus and the other new tabs open
in the original group. Press **Escape** to cancel.

Quick Open, the Command Palette, collection filters and settings match across
letter case and equivalent Unicode spellings, including composed and
decomposed forms of the same accent. Captions, file paths and command IDs
retain their original values. [Unicode default case algorithms](https://www.unicode.org/versions/Unicode17.0.0/core-spec/chapter-3/)

In **Project** and **Annotations**, Enter in the filter moves focus to the
results. The Clear button restores the list and keeps the selection. Right-click
a row or press **Shift+F10** on the focused row to open its actions. Project
can open, rename, locate or remove the chosen image. Annotations can center
the viewer on the chosen object or focus its name field. The Annotations
filter and selection follow the view when it floats or docks again.

In **Project → Add images**, activate **Reader** to search available readers
by name. Use the arrow keys and Enter to choose, or press Escape to keep the
current reader. The field shows the selected reader when the picker closes.

Opening a slide adds it to the focused editor group. Use the close control on
a tab, **Ctrl+W** for the active tab, or **Ctrl+Shift+T** to reopen the last
closed one. Drag a tab to reorder it. Right-click a tab or press **Shift+F10**
while it has focus for pinning and keyboard reorder. Pinned tabs stay at the
front of their group.

For side-by-side comparison, open both slides and choose **Move Tab to Other
Group** from one tab's menu. Click a tab or canvas to focus its group. The
tab menu also offers **Focus Other Editor Group**. The focused slide owns the
inspector, annotation tools and analysis. Both canvases use their own camera,
annotation geometry and calibration. The layout restores group order, pins,
focused slide, cameras and selections for up to four projects against each
saved generation. Explicit project Save also writes the current view state.

Use **Ctrl+F6** or **Ctrl+Shift+F6** to move keyboard focus through the command
center, activity rail, sidebars, slide toolbar, slide, bottom Panel and Status Bar. The same
actions are in **View → Layout** and the Command Palette. Tab, Enter and Space
operate the focused retained control regardless of pointer position. Use
**Focus panel content** to enter the selected native view. Dismissing the
Command Palette restores the retained control that opened it. A collection
follows its current view area when cycling focus. On the Status Bar, Tab moves
between **Jobs** and **Activity** and Enter opens the focused destination.

Windows UI Automation exposes the workbench's buttons, tabs, tree and list
items, and the Command Palette's search and choices. Project image rows, the
active slide and kept results expose their exact identities.
[Windows walkthrough](../build/native-format-closeout/workbench-windows-accessibility/installed-replay.log)

The image metadata dialog exposes its tabs, text fields, and **Include
description** checkbox to Windows UI Automation. Form errors appear as live
text, and closing the dialog returns focus to the opener. **Edit calibration**
exposes both pixel sizes and their micrometre units. Apply validates both
values before editing the document, and Cancel discards the draft. Jobs reports
the completed and total image counts for measured progress.

When a Windows contrast theme is active, both the workbench and the native
forms use the system's foreground, background, and selection colors. The
palette follows changes while the window is open, including in Quick Pick.
Disabling the contrast theme restores the appearance selected in Settings.

**Commands** in the header, **View → Command Palette**, and **Ctrl+Shift+P** search commands, analysis
destinations and tools. The shared Quick Pick renders the search field, matches,
shortcuts and reasons for unavailable commands. Use the arrow keys to move
between available results and Enter or click to run one. QuPathXX routes the
chosen ID through the same actions used by menus and shortcuts.
[Review and actions](ui-feature-coverage.md#workbench-navigation-and-contributions)

Open **Settings** with **Ctrl+,** or choose **Keyboard Shortcuts** from the
workspace gear menu or Command Palette. Both pages use the same editor.
Choose **User** to apply an edit across workspaces or **Workspace** to override
it for the current layout. Search shortcuts by command name, ID or chord, then
choose a row and select **Record Shortcut**. **Remove Shortcut** explicitly
unbinds a key in that layer. **Reset** restores the inherited value. Built-in
and contributed commands use their resolved binding in menus and in the palette.
The editor names the command and context that own a conflicting chord.

`cpp/gui_shell.cpp` adapts QuPathXX's `ShellSnapshot`, typed `ShellCommand`
values and screen rectangles. It supplies the native theme tokens, vector icon
geometry and authenticated IBM Plex Sans and Noto font bytes. The application
checks commands against its native snapshot and invokes the same actions used
by menus and shortcuts. The workbench updates existing elements as state changes.

Icon meshes retain both vertex alpha and texture coordinates. ImGui1.93 stroke
edges sample a coverage texture; the adapter repacks only the used atlas rows
into an owned premultiplied white-alpha strip. Geometry cache invalidation
includes icon size/color and atlas replacement/dimensions. This preserves edge
antialiasing without borrowing the font GPU texture, copying its full atlas or
changing scientific image filtering. Native GL tests inspect intermediate
ellipse edge coverage at normal/fractional/200% scales in both themes.

The native dock host reserves the rail, toolbar, sidebar tabs and Panel header
rectangles measured by RmlUi. `ActivityBar` projects the rail from the current
view container order. Each dock group mounts its own tab strip and dispatches
scoped view IDs to the native dock host. A collapsed or closed inspector can
be reached again through its Activity Bar destination.
RmlUi draws through an ImGui draw callback before popup windows; the callback
restores the native render state. Slide textures, camera transforms, raw-channel
display, overlays and scientific result services retain their existing owners.

## Local UI extensions

QuPathXX discovers schema versions 1 through 5 of `*.rvis.json` packages in the `ui-extensions`
directory beside its default workspace preferences. On Windows this is
`%APPDATA%\qupathxx\ui-extensions`. Set `QUPATHXX_UI_EXTENSIONS_DIR` to an
absolute directory to override it for a launch. The installed Session
Checklist example is in `qupathxx/examples/ui-extensions`. Install it from
the gear menu and use **Command Palette** to run **Open Session Checklist**.

The **Document Tools** example declares a stacked primary sidebar with two
views. Open it from its **D** activity button or choose **Show Document Tools**
in the Command Palette. **Inspect current document** opens the current slide's
Image information. Use the view's layout menu, the editor's **More tools**
menu, the focused Command Palette, or **Ctrl+Shift+F12**. Search for
**Document inspection** in Settings to pause the action in your user profile
or the current workspace. Notes loads the same manifest and opens the current
draft's Outline.

The installed **Archived Results** example uses the live provider for the
active image. Copy its manifest from the same examples directory and run
**Open Archived Results** in the Command Palette. Right-click a row, or
focus it and press **Shift+F10**, then choose **Open kept result**. The action
opens the exact archived run in Results, where its existing export controls
are available.

**Open latest kept result** is a contextual action. It appears in the
archive's **View actions** menu, the docked archive's layout menu and the
slide editor's **More tools** menu. It also appears in the Command Palette
when the editor or archive has focus. The action uses the captured image
identity and opens its latest kept run. If the image changes while the menu
is open, reopen the menu to use the new image.

Use **Move View** in the Command Palette or drag the **Archived Results**
tab to either sidebar. The collection keeps the same row identities and
actions in each location. Drop it in the bottom Panel or use **Reset View
Location** to return it to its package container. The native **Selection**
view can use the same sidebar groups.

Open **Manage UI extensions** from **Workspace settings** or the Command
Palette. Search by title, package ID, version or diagnostic. Select a row or
press **Enter** to see the exact package ID, installed version, rollback
target and compatibility details. Use the package actions to enable,
disable, roll back or remove the selected version. **Back** restores the
search.

Choose **Install or update UI extension...** to select a local `.rvis.json`
manifest. A failed update shows its reason and keeps the current version
active. A successful retry clears the standing error.

The package store keeps one prior manifest and leaves input files intact.
QuPathXX saves disabled IDs and view placement in workspace preferences.
Removal withdraws the package's views and commands. Reinstall or Roll Back
can restore their placement and availability preferences.
[Manifest and host API](../../rmlui_visual/README.md#local-ui-extensions)

The rail remains rendered through the workspace draw list if a docked tool covers
the Slide tab. The slide toolbar hides on that transition, with no hidden hit
targets; reopening Slide restores it. Visibility changes only on transitions,
and resource reload retains it. Tool tabs/close controls use ordinary native
docking chrome; only primary workbench nodes hide tabs.

## Edit and reload

The build copies `assets/ui` to `ui/` beside `qupathxx_app` and the optional native
module. Installation includes these files. Resources resolve relative to the
owning binary, independent of the working directory.

Edit the packaged `ui/workspace.rml` or `ui/workspace.rcss`, then choose
**View → Reload UI resources** or press **Ctrl+Shift+R**. Valid reloads retain the
native project, jobs, tool/pane selection and camera. Parsing errors, missing
required controls and unsupported schemas retain the last valid document and
show a recoverable resource error. Reload never writes project files or settings.
Each text resource is bounded to 1 MiB. Treat these files as trusted local UI code.

Use `dp` units for visual sizes. The adapter handles monitor/user scaling and
framebuffer density separately. The current schema is 3. Earlier versions
remain readable with their original controls. Keep required IDs under their
registered activity or toolbar regions. Native C++ owns command semantics.
Tooltips use the sixteen-language catalogue and keyboard shortcuts. Appearance
uses the native light, dark or system preference.

RCSS uses semantic token references (for example `${activity-width}` and
`${light.foreground}`) resolved from `gui_design_tokens.hpp` through
`gui_stylesheet.hpp`. Native controls consume the same values. Unknown or
incomplete token references reject reload and retain the current document.
Literal RCSS remains available for deliberate local overrides. The activity bar
uses full48px rows and a separate utility group; its settings command opens the
existing native workspace menu without receiving runtime/scientific pointers.

## Build and verify

Configure with `-DQUPATHXX_BUILD_GUI=ON`. CMake checks the SHA-256 of the
[companion archive](../third_party/rmlui_visual-source.zip) and extracts it in
the build directory. Local and CI builds use the same source. For work in both
projects, pass `-DQUPATHXX_RMLUI_VISUAL_SOURCE_DIR=/path/to/rmlui_visual`.
Pass an empty value to switch an existing developer cache back to the bundle.
The companion pins GLFW 3.4, RmlUi 6.3 and FreeType and installs their notices.

Maintainers can refresh the archive with `python tools/ci/bundle_rmlui_visual.py`
after verifying the companion changes. The `--check` mode compares its source
bytes and pin with the companion checkout. Native configure and build consume
the archive directly. Headless QuPathXX builds omit the companion.

To use the framework in another application, install `rmlui_visual` from its
standalone CMake project and use `find_package(rmlui_visual 0.1 CONFIG
REQUIRED COMPONENTS workbench)`. The package install includes an independent
Notes project, its font and extension manifests. The QuPathXX desktop build
uses the same framework source through its pinned archive.
[Framework install instructions](../../rmlui_visual/README.md#embed-in-an-application)

With a graphical OpenGL 3.3 desktop (macOS core 4.1), build
`qupathxx_gui_shell_tests` and run it with `QUPATHXX_TEST_GUI=1`. An optional first
argument selects a retained evidence directory. The native test covers typed
events, disabled controls, logical/framebuffer scaling, translated labels,
successful and rejected reloads, and an integrated docked slide capture.
Pass `--extension-lifecycle` as the second argument to exercise the shared
store and native installation menu, including a rejected update, rollback,
removal and view placement on reinstall.
Pass `--command-center` to exercise both header routes at French 200% with
collapsed sidebars, exact slide selection, contextual commands and focus
return.
Pass `--widget-management` to verify `ContextKeyService` / `WhenClause`
evaluation on `ActionRegistry`, `ActivityBarPosition` / `SideBarPosition` /
`PanelPosition` persistence (`rmlui-visual-layout/4`), N-way `EditorGroups`
vertical/horizontal splits and sash resize (`editor-groups/2`), slide
breadcrumbs navigation, exact RGB, camera state and saved project SHA-256.
