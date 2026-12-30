---
name: kgroundcontrol-ui
description: Design, implement, rework or review KGroundControl (KGC) Qt Widgets panels, tabs, lists and editors using Parameters as the visual standard. Use for layout, spacing, navigation, selection behavior and refinements to KGC UI conventions. Skip backend-only work.
---

# KGroundControl panel design

Use the live Parameters implementation in `src/mavlink_communication/parameter_window.cpp` as the primary reference. Start with the constructor, `ParameterRow`, `populateNames` and `showDetails`. The baseline is commit `6567308`. Inspect the target's Designer form and runtime setup together. Runtime code often supplies the delegates, split ratios, dynamic pages and behavior.

Before editing, identify the panel-wide context, what users choose, what they compare, and what they change. Map those tasks onto the sequence below. Keep only levels with a distinct purpose. Preserve specialized work surfaces such as plots and maps, applying these conventions to their surrounding controls.

## Main workspace

Register managers in `KGroundControl::setupWorkspace` through `widget_helpers::PanelWorkspace`. Use the left group list as the single source of manager identity. Open views inline and start immediately with their controls. Omit repeated page titles, blank header bands and Back actions. Keep native titles on detached windows. Give the shared detach action the last position in the top toolbar or the corner of a tab widget.

Choose an explicit policy. Settings stays attached. Connections and Motion Capture each have one view, hidden from navigation while detached and returned on close. Other managers can have independent views over the same services. Move the live widget when detaching so selection, edits and plots survive. Keep services outside the views. Confirm main-window shutdown before changing state. Test cancellation, simultaneous windows, reattachment, background activity and closing with detached views open. Check that a wide manager cannot force other pages or the whole window to grow. After detaching, let deferred deletions finish, then switch tabs and drag each visible splitter through both limits. Verify that the original container no longer references removed controls during repaint.

## Parameters as the default

- **Across the top** put shared source selectors and acquisition actions first, flexible progress or status in the middle and global actions at the far end. Keep filters immediately above the list they affect. Keep item actions inside the selected item's pane.
- **Left** show groups in a narrow, persistent list. Use centered labels with full-text tooltips. Offer an aggregate group when browsing across categories is useful. Name it after the items being filtered, such as “All relays” in Data Bridge, to avoid implying a bulk action.
- **Middle** give the most space to comparing items. Use a stretchable clearable search box and compact relevant toggles above the list. Make search scope clear. Align identity, current value or state, then a quieter short description across rows. Keep the group and list visible while editing.
- **Right** show one selection in a resizable, frameless scroll area. Use local tabs for distinct views of that item. Lead with Editor for an editing task. Place identity or summary above the value, units beside it, draft actions together, then external read/write actions separately. Follow with constraints, hints and wrapped explanations. Keep exceptional overrides away from routine actions. Put secondary metadata in Details. A single coherent form can stand alone.

Hide dependent splitter panes as a whole when they have no data or selection. Keep source controls, active filters and creation actions reachable. Reveal the editor for a new draft even when the list is empty. Test startup, first and last data, no matches, clearing filters and cancelling creation. Preserve user splitter proportions through those transitions.

Use aligned name/value rows grouped by meaning for read-only details. Separate groups with clear spacing and a slightly darker background behind each group’s fields. Keep headings on the surrounding surface. Let expandable headings span all columns. Keep disclosure arrows and avoid selection highlights or text color changes on informational headings. Check the longest real labels and values at minimum width.

## Reuse panel controls

Before adding local styling or interaction handlers, inspect `widget_helpers::PanelStyle` in `include/general/widget_helpers.h` and `src/general/widget_helpers.cpp`. Use it for group navigation, data lists, interactive connection rows, tab pages, standalone tab bars and trees, including Designer-created widgets. Assemble managers from these shared parts. Keep specialized content in delegates and preserve the visual baseline when migrating a manager. Use palette roles that follow the global appearance preference. Verify System, Light and Dark, including switching with populated windows open. Extend shared components in place for recurring behavior. Keep related controls together and keep panel-specific logic with its owner. Define appearance in code once so a correction reaches all consumers. Document the intended behavior here.

Selection should indicate an active target that changes another part of the UI. Treat group navigation, informational values and empty space as distinct from selection. Make the full branch row toggle expansion, keeping the arrow, checkboxes, drag handles and embedded controls independently functional. Verify that a single click acts once and the selection has one treatment spanning the indented row without coloring ancestor gutters. Check keyboard focus, blank cells, nested groups and both themes.

Prefer inline creation and editing when an item already has a settings pane. Select the new item and reveal its editor. Use double-click and keyboard renaming for editable names. Keep short instructions in tooltips and reserve layout space for meaningful status or validation. Make important actions discoverable through their initial visibility.

## Match the visual rhythm

Use these measurements as starting points for comparable widgets. Follow Qt style defaults elsewhere.

- Use a horizontal `QSplitter` with non-collapsible primary panes. Parameters starts at 220 / 540 / 400 in an 1180 × 680 window. Use initial proportions and let users resize. Remove duplicate inner margins around the filter/list column. Use 10 px vertical spacing in editor and detail forms.
- Group rows use 2 px list spacing and 11 px vertical / 8 px horizontal padding. Use palette button and button-text, midlight on unselected hover, highlight and highlighted-text on selection.
- Data rows use 10 px horizontal / 8 px vertical insets and a subtle bottom divider. Use alternate base on hover, a translucent highlight (alpha 45) and a 4 px leading stripe on selection. Preserve legible semantic colors on both palettes. Reserve strong emphasis for meaningful state changes.
- Size rows with font metrics. Parameters moves the summary below name and value below 72 average character widths. Elide within columns and expose full text on hover. Prefer per-pixel vertical scrolling without horizontal scrolling for these lists. Recalculate row heights on resize. Use uniform item sizes only for equal-height rows.

## Keep controls readable during resizing

For every affected panel, check all tabs and menus, including expanded sections, long dropdown selections, spin boxes with units, and button rows. Drag each splitter independently through narrow, intermediate and wide positions, then back again. Repeat with short windows and larger fonts. Inspect the rendered controls at wrapping thresholds, including after opening a section at its narrowest width.

Let labels move above fields before values clip. Preserve the full height of each control and propagate the wrapped content height through nested containers. Use vertical scrolling when space runs out. Keep buttons reachable and verify that narrowing a pane does not squeeze controls, truncate common choices or force an oversized window.

## Control surplus height

Keep controls and related sections packed from the top at their natural spacing. Give surplus height to useful content such as an expanded report history. When there is none, leave one blank area below the final section, including its collapsed header. Keep long lists scrollable when space is tight.

Check the entire layout chain. A stretch inside a scroll area can keep rows compact while leaving the next section stranded at the bottom. Bound the control pane by its live content size and allow the outer spacer to absorb the remainder. Prefer Qt layout constraints over repeatedly moving splitters or resizing windows. Test populated panels at short and tall heights, after collapse and re-expansion, and with the splitter dragged toward both limits. Watch for jumps during live updates.

## Choose the closest variation

- **Settings** — When a group directly determines the form, use group list → scrollable stacked page. See `settingsSplitter` in `ui/kgroundcontrol.ui` and `setupSettingsGroups` in `src/kgroundcontrol.cpp`.
- **Communication** — When an item has a frequent independent toggle, use a checkable row with name above type and state. Keep selection, toggling and editing distinct. Switch the right pane between summary with relay targets and the add/edit form. See `connectionSplitter` in the same files. Reuse `widget_helpers::installConnectionRows` from `src/general/widget_helpers.cpp` for compatible connection data, passing false for compact targets.
- **MAVLink Inspector** — For independent information sharing a source, keep vehicle commands and collapsible reports together alongside streams → expandable fields. Opening details should leave controls stationary. Use expansion for real children. See `splitter_main` and `commandReportsSplitter` in `ui/mavlink_inspector.ui` and `src/mavlink_communication/mavlink_inspector.cpp`.
- **Joystick** — Use top-level tabs when the user's task and selection hierarchy both change. Configuration runs device → inputs → input settings. Remote Control runs roles → outputs → output settings. Keep each workflow's navigation inside its tab. See `ui/joystick_manager.ui` and `src/hardware_io/joystick_manager.cpp`.
- **Motion Capture** — Use shared source status across acquisition and routing workflows. In Motion Capture, keep source settings beside live frames → measurements and diagnostics. In Data Bridge, use frame groups → independently checkable relay rows → configuration and details. Separate draft edits, selection and enablement. Keep saved routes visible when their input disappears. See `src/mocap/mocap_manager.cpp` and `src/mocap/mocap_service.cpp`.
- **Plotting** — Use top-level 2D and 3D tabs with a shared canvas. Place searchable signals or groups above related settings in a resizable sidebar. Filtering changes visibility in the browser only. Keep direct plot actions in a pinnable toolbar that slides in at the center of the right edge. Start with the toolbar pinned and the sidebar collapsed. Allow the controls pane to collapse and reopen by dragging the same splitter handle or using the toolbar. Keep destructive and infrequent actions in settings. Exclude overlays from saved images. See `src/plot/plotting_manager.cpp` and `src/plot/plot_overlay.cpp`.

## Background operation

For continuous acquisition, simulation and forwarding, let an application-owned service manage worker lifetimes. Restore background work without creating a window. Closing or hiding a view stops rendering only. Explicit stop controls define which producers and outputs stop and which settings persist.

Keep acquisition, sample collection and relay timing independent of the GUI event loop. Deliver writes directly to the port's I/O thread. Publish snapshots or coalesce updates for visible views. Keep locks short and release them before plotting, rendering or sending. Distinguish simulated and live inputs even if their numeric IDs match. Test with the window closed and with the GUI thread deliberately busy, then check restart, reconfiguration, disabled outputs and shutdown.

For live timing, reuse `StreamRate` in `include/general/stream_rate.h` with arrival timestamps per source. Share one displayed frequency and smoothed age across lists, diagnostics and related details. Keep raw timestamps exact. Use actual age for stale state and forwarding decisions. Check stable streams, rate changes, stalls and restarts.

For live plots, pause the displayed data independently per window and keep acquisition running. Stop periodic repainting while paused or hidden. Check pause during incoming data, mode switches, axis edits, hover and pin behavior, and image dimensions and DPI in both modes. Exercise populated plots with long legends while dragging both ways through minimum sizes in a Debug build. Bound content to available space before clamping its position. Measure and draw the same legend text, testing nearly identical labels at several font sizes. Elide only when the available plot area requires it.

Keep displayed defaults and settings synchronized. Support direct editing of plot titles from the rendered label or its axis when empty. Derive hit areas from drawing geometry and verify them after rotation and resizing. Preserve separate 2D and 3D edits, including custom titles when units change. Test accepting, cancelling and moving focus away with the sidebar collapsed.

## Preserve behavior and verify

Keep acquisition and device operations in existing managers or stores. Refresh views without queuing work per sample. Restore selection by stable identity when possible, blocking incidental signals during repopulation. Keep valid drafts through background refresh. Never transfer a draft to a different target. Clear stale details on empty results and gate actions on selection, connectivity, validation and pending operations. Preserve existing distinctions between local edits and commands sent to hardware.

Review the changed code and adjacent setup before finishing. Remove obsolete sizing overrides, duplicated state changes and unused helpers. Give layouts meaningful names. Comment the reason for unusual Qt behavior or constraints where the code alone cannot explain it. Keep cleanup scoped to the feature and verify that it preserves behavior.

For implementation work, build the affected target and exercise relevant states where available. Check narrow and wide splitters, larger fonts, both themes, long labels, empty/filter results, selection changes, independent toggles, expansion and refresh during editing. Verify that browsing alone sends no commands. Use simulated or disconnected devices for interaction checks. Report any unverified behavior.

## Learn from feedback

Maintain this repository skill in place under `.agents/skills/kgroundcontrol-ui` as the single source of truth. When the user refines KGC UI conventions, update this skill in the same task without waiting for a separate reminder. Fold reusable feedback into the relevant rule, replace superseded guidance and keep panel-specific exceptions local. Distinguish a one-off request from a general preference. Preserve the Parameters baseline unless the user revises it. Validate skill edits with the skill-creator quick validator when available and briefly mention what changed. Apply feedback within the requested scope.
