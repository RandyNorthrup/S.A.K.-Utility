# UI standard

The one standard every panel, sub-tab, dialog and wizard page of S.A.K. Utility follows. It is
written from what `include/sak/style_constants.h`, `include/sak/design_token_constants.h`,
`include/sak/widget_helpers.h`, `sak::addLogFooter` and the app theme (`src/gui/windows11_theme.cpp`)
already define. Where the code had several competing values, one is chosen here and the reason is
given. `tests/unit/test_ui_uniformity.cpp` reads the measurable rules off the real window in both
themes; a rule it checks is marked **[gate]**.

All sizes are logical pixels (Qt high-DPI scaling multiplies them: 150% draws 12 px as 18). Font
sizes are points. A value is always a named token from `sak::ui`, never a literal in a panel.

Standing owner rules this standard carries (2026-11-19): icon and text centered together with a fixed
gap; one outlined chevron style, no Unicode triangles in text; one single-line field height, with the
buttons on its row aligned to it; full-row highlight in multi-column lists; section headers clearly
distinct from items, with separator lines between sections; no per-panel status bars; panel-level
actions right-aligned in the Log footer row; glyphs and icons theme-aware and visible in both themes;
the app stays Qt Widgets.

## 1. Spacing scale [gate]

`0, 2, 4, 6, 8, 10, 12, 16, 20, 24`, plus `1` for a framed pop-up's hairline inset only. Every
layout margin and spacing is on it. This is Fluent 2's spacing ramp up to 24.

Dropped: `kSpacingXLarge` (15) is off every grid and has no role; use 16. A layout left at Qt's
default margins (9 px for a child, 11 for a window) is off the scale and is a finding: set it.

| Role | Value | Token |
|---|---|---|
| Icon to its label inside a compound widget | 4 | `kSpacingTight` |
| Icon to text on a button | 8 | `kUiIconTextGap` (L13) |
| Between controls in a row; between rows of a form | 8 | `kSpacingMedium` |
| Label column to field column in a form | 12 | `kSpacingLarge` |
| Between sections, groups and cards on a page | 12 | `kSpacingLarge` |
| Dense lists of chips, toggles, small buttons | 6 | `kSpacingSmall` |

### Gaps between buttons [gate: button-gaps]

Two adjacent buttons in a row never touch: the least gap between them is set by the row's role
(coordinator ruling 2026-11-20). This table is the one source; the gate reads the role from the row.

| Row | Least gap | Token |
|---|---|---|
| A tool bar or command bar (section 15), File Explorer's command bar included | 8 | `kSpacingMedium` |
| Any other row of small buttons (a paging row, a dense group) | 6 | `kSpacingSmall` |
| A tab row (its "+" and tab-actions buttons) | the tab strip's own gap between tabs | not this table |
| The segments of one segmented control (an exclusive button group, a Details / Preview pill) | 0: one control | not this table |

`kSpacingDefault` (10) stays legal (it is on the ramp and the theme's own paddings use it), but no
new layout uses it for a role in the table: the 39 layouts that do are a burn-down item, each moved
to 8 or 12 by its role.

## 2. Margins

| Container | Margin | Token |
|---|---|---|
| Tool panel page (each side) | 12 | `kMarginMedium` |
| Sub-tab page inside a tab pane | 12 | `kMarginMedium` |
| Group box contents | the theme's padding: 12 top below the title, 10 sides and bottom; the group's own layout margins 0 (`useGroupBoxPadding`) | `kUiGroupBox*` |
| Card (`createActionCard`, `cardFrameStyle`) | 12 padding | `kMarginMedium` |
| Dialog and wizard page | 16 | `kMarginLarge` |
| Wizard page, as seen: frame edge to content, header to content | 16 | `kMarginLarge` via `WizardPageInset` |
| A layout nested inside another (a row, a column) | 0 | `kMarginNone` |

Why 16 for dialogs: a top-level window needs more air than a pane inside one, Fluent dialogs use a
larger inset than panes, and 12 already belongs to panes. Most dialogs today use Qt's default 11 or
12; they move to 16.

A wizard page's 16 is the inset the user sees (coordinator, 2026-11-23): QWizard first insets a
page by margins of its own, which change with the style and the scale, so no fixed page margin
holds. `useAppWizardStyle` gives every page the layout margin that is left of 16 after QWizard's
inset, measured where the page sits (`WizardPageInset`); the gate measures the page's content rect
against the wizard's inner frame on the left and right, and against the header's bottom edge, at
100% and 150%. [gate]

## 3. Control heights [gate]

| Control | Height | Token |
|---|---|---|
| Single-line field: line edit, combo, spin, date and time box | 32 | `kUiFieldHeight` (L13) |
| Button with text, any tone; a button on a field's row; dialog and wizard buttons | 32 | `kUiFieldHeight` |
| Compact button: icon-only or one glyph, in a dense row or a cell | 28 | `kUiButtonSizeInline` |
| Large action button on an action card | 48 | `kButtonHeightTall` |
| Action link (not a button: see "Action links" below) | 22 | `kUiActionLinkHeight` |
| Toolbar or command bar | 40 (a 32 control and 4 above and below) | |
| Tab (main and sub-tab bars) | the theme's: one 20 px icon or text line, 4 padding, 2 border, 2 margin | |
| List, table and tree row | 30 | `kPartitionTableRowHeight` becomes the shared row token |
| Header row | 30 | |
| Progress bar | 18 | `kUiProgressBarHeight` |

Decided (owner, 2026-11-19): one 32 px height for every text button, the theme's button padding
`6px 14px`. Competing values replaced: text buttons were 36 (the theme's `8px 14px` padding around an 18 px
line) next to 32 px fields, which is the "buttons not aligned with the field" the owner saw; dialog
buttons 34 (`kUiButtonHeightDialog`); mini buttons 30 (`kUiButtonHeightMini`). One height for a
field and a button means any row of them lines up without per-row code. Ribbon buttons (text under
icon) are sized by their ribbon and are not on this table.

Icon-only buttons (owner question, 2026-11-20): 28 x 28 (`kUiButtonSizeInline`) in a toolbar, a
command bar, a paging row, a table cell or any dense row; 32 x 32 (`kUiFieldHeight`) on a
single-line field's row (beside a path or a search box) or in a row of 32 px text buttons (a
footer), so the row keeps one height. No other height: 31 or 33 is a finding. An icon-only button
without a menu is square; one WITH a menu chevron (a command-bar flyout) is 28 tall and as wide as
its icon and chevron need, never narrower than 28. File Explorer's selection flyout (command bar)
is therefore 28 tall.
In a tab row (owner ruling 2026-11-20), an icon button (a "+" new-tab button, a tab-actions menu)
matches the tab height instead: as tall as the tabs, on the tabs' center line, square without a
menu chevron and at least as wide as tall with one.
A command-bar flyout's width (coordinator ruling 2026-11-20) is P + 16 px icon (`kUiIconSmall`) +
icon-to-chevron gap (`kUiIconChevronGap`) + 12 px chevron (`kUiMenuChevronSize`) + P, where P is the
command-bar helper's horizontal padding constant; the icon and chevron are centered as one group, so
the chevron ends P inside the button's edge, and the next button is at least 8 px away (the gap
table in section 1). The gate allows 1 px for the 1.5 scale's rounding.

How: `isStandardTextButton` (`field_height_policy.h`) gives every push or tool button that draws
text the field height when it is first polished, whether or not a field shares its row; the
theme's `kButtonPaddingDefaultCss` and `kButtonPaddingCompactCss` are `6px` vertical so the text
box inside a 32 px button is a full line (the gate checks it). `kUiButtonHeightDialog` is now 32,
the field height. Buttons whose code sets a height of their own, and why (sweep of `src/gui`,
2026-11-20):

| Where | Height | Why |
|---|---|---|
| About links, Image Flasher's download-card buttons, User Migration's start button (`kButtonHeightTall`) | 48 | Action cards (on a `sakCard` frame); Image Flasher's "Select Image File" below the cards is a 32 px text button |
| Square icon buttons: Advanced Search match previous/next, info button, Wi-Fi password eye, File Explorer status cards and tab close, the AI copy button | their square | Icon-only, compact or glyph size |
| File Explorer address buttons, Email Inspector search | 32 | The field height, beside a field |
| File Explorer details pane pills | 32 | The standard height |
| Main tab bar scroll buttons (`kUiTabScrollButtonHeight`) | 30 | Tab bar chrome, sized with the tabs |
| AI Assistant send button (`kUiButtonHeightMini`) | 30 | The old AI panel, replaced in 0.10.0; report-only in the gate |

### Action links [gate: action-links]

An action link is its own control, not a button (owner, 2026-11-20): a text command in a list of
commands, such as Partition Manager's sidebar actions, where a column of 32 px framed buttons would
be a wall of boxes. Metrics:

- Flat and frameless: no border, no fill, square (`QToolButton` with `autoRaise`, or a flat
  `QPushButton`); the text in the body color, a 16 px icon at most, beside the text.
- Left-aligned (`text-align: left`), filling its list's width (`QSizePolicy::Expanding`), so every
  link's text starts at the list's edge.
- Compact: 22 px tall (`kUiActionLinkHeight`), padding 2 px top and bottom, 4 px left and right.
- Hover: the link color (`kColorPrimaryDark`) on a 12% primary tint; pressed a stronger tint;
  disabled in the muted text color on no fill.
- Marked with `markActionLink` (`field_height_policy.h`, property `sakActionLink`) where the link
  is built, once per factory (Partition Manager: `createActionLink`). The 32 px text-button height
  does not apply to a marked link; the gate's action-links family checks the metrics above instead.

## 4. Type scale [gate]

| Role | Size | Weight | Color token |
|---|---|---|---|
| Window title (About, splash) | 18 pt | 700 | `kColorTextPrimary` |
| Page header title (`createPanelHeader`) | 13 pt | 700 | `kColorTextPrimary` |
| Section header (in-page heading, sidebar section) | 11 pt | 600 | `kColorTextHeading` |
| Group box title | 10 pt | as the theme draws it | `kColorTextHeading` |
| Label, body, field text, button text | 10 pt | 400 (buttons 600) | `kColorTextBody` |
| Caption, hint, page subtitle | 9 pt | 400 | `kColorTextMuted` |
| Fine print | 8 pt | 400 | `kColorTextMuted` |
| Monospace (logs, previews, commands) | 10 pt Consolas | 400 | `kColorTextBody` |

Only these point sizes: 8, 9, 10, 11, 13, 18 (`kFontSize*`). No pixel font sizes. A size goes
through the style sheet (`fontSizeStyle`), because the theme's `* { font-size: 10pt }` beats
`setFont()`.

## 5. Color and theme tokens

Colors come from `include/sak/color_constants.h` through `cssColor()` (style sheets) or
`themedColor()` (painting), never a hex literal in a panel. The light tokens map to palette roles
(`kCssColorAliases`), and the dark theme swaps tints and status colors (`kDarkHtmlAliases`,
`kDarkStatusTextAliases`). Text meets 4.5:1 and icons and borders 3:1 on their surface in both
themes (`test_app_theme` reads them).

Surfaces: page `kColorBgPage`; tab pane, dialog and card surfaces as the theme sets them; inputs
and views their own fill. Borders `kColorBorderDefault`, 1 px (`kCssBorderWidthDefaultPx`).

## 6. Radius

| Element | Radius |
|---|---|
| Group box, tab pane, card, field, button, list and table frame | 10 (`kCssRadiusXLargePx`) |
| Tab | 10 |
| Menu, tooltip, popup | 8 (`kCssRadiusLargePx`) |
| Menu item, list item, chip | 6 (`kCssRadiusMediumPx`) |
| Check box | 4 (`kCssRadiusSmallPx`) |
| Table and tree cells | 0 (a selected row is one band) |

## 7. Icons [gate: sizes]

| Use | Size |
|---|---|
| Indicator, chevron, spin arrow | 12 (`kUiIconTiny`) |
| Tab-bar scroll arrow, dense row | 14 (`kUiIconCompact`) |
| Button, menu, list, table, status bar | 16 (`kUiIconSmall`) |
| Tab, command bar | 20 (`kUiIconMedium`) |
| Large list icon, ribbon | 24 or 32 |
| Page header, action card logo | 48 |

Tints: a one-color glyph is drawn in its label's color (`buttonIcon`, `themedGlyphIcon`); a
drawing with a dark-theme variant is loaded through `themedIcon` / `tabIcon` so it follows a theme
change. Every icon reads 3:1 on its surface in both themes.

Ribbons use one size: 28 in Email Tools and 30 in Partition Manager today; both become 32.

## 8. Chevrons [gate]

One outlined chevron set: `icons8-selector-chevron-{up,down,left,right}` with its `-dark`,
`-on-tone` and `-disabled` drawings (`kIconSelectorChevron*`). A field that is off dims its arrow
with its text. Combo and spin arrows, a date edit's drop-down (the
combo's chevron, not a calendar glyph), menu indicators and split-button arrows, tree branch arrows
(their own pair, `branch-chevron-{right,down}`: one solid stroke in the set's color, right when
closed and down when open, at least 4.5:1 in light and 7:1 in dark at 1x),
table sort indicators, every tab bar's scroll arrows and previous/next buttons all use it. A sort
indicator sits at the right of its header text, vertically centered, in every table. No filled triangle anywhere:
no `QToolButton::arrowType`, no native branch arrow, and no Unicode triangle (U+25B2-U+25C5,
U+276E-U+276F) in any text, button, tab, menu or cell. A "more" menu on a text button shows the
chevron as its menu indicator, not a character in its label.

## 9. Check boxes, radio buttons and toggles

The theme's 16 px indicator (`kUiIconSmall`), 8 px to its text, centered on the row like a field. A
check box that turns a feature on and off in a settings form sits in the field column with its
label as its own text; it does not get a separate form label. The Log switch is the app's one
toggle switch (`LogToggleSwitch`).

## 10. Forms

- `QFormLayout` or `alignLabelColumn` so a form has one label column, left-aligned, vertically
  centered on its field, ending without a colon.
- A label is dimmed while its field is, and is the field's buddy, so a screen reader names the field
  by it (`installFieldLabelPolicy`). In a row that is not a form, the label ends with a colon or
  sets its buddy itself. [gate]
- Label column as wide as its widest label; fields take the rest (`QSizePolicy::Expanding`), except
  a field whose content has a natural width (a port, a count), which stays at its hint.
- Rows 8 apart, label to field 12.
- A field's trailing button (Browse, Refresh) sits on the field's row, at the field's height.
- A drop-down's "Add" action is the drop-down's top entry ("+ Add <thing>..."), drawn as an action
  with a separator under it, never left as the chosen value; no "Add" button beside or under the
  drop-down (owner, 2026-11-19). Other one-off actions on the list ("Scan disks...") follow it
  above the separator.

## 11. Group boxes and section headers [gate: group box]

A group box is drawn by the theme's one rule set; no widget restyles `QGroupBox` in its own style
sheet.

The title is a legend notched into the top border: its center on the border line, the border line
stopping 6 px either side of the text, the title 12 px in from the box's left edge (clear of the 10
px corner), in `kColorTextHeading`. Its background is the surface behind the group, so nothing
paints a lighter rectangle under it. (Choice and shots: section 21.)

A section header that is not a group box (a heading over a list, a sidebar section) is 11 pt 600
in `kColorTextHeading`, 12 above it and 6 below, with a 1 px `kColorBorderDefault` separator line
above every section after the first. One helper makes it; no panel styles a header label itself.

## 12. Separators

1 px (`kUiSeparatorWidth`), `kColorBorderDefault`, full width of their container. Between sections
of a page, sidebar or menu. Not between rows of a form.

## 13. Tables and lists [gate: selection]

- Multi-column tables and trees select whole rows (`SelectRows`), and the selected row's band is
  the focus mark. No tree sets `allColumnsShowFocus`: Qt then draws a dotted frame around the row
  that no style sheet can remove. `configureStandardTable` sets the baseline.
- Row 30, header 30, item padding 6, header padding 6 8, no vertical header in a read-only table.
- Sort indicator: the 12 px outlined chevron at the right of the header text, vertically centered
  (`QHeaderView::up-arrow` / `::down-arrow`), never Qt's caret at the top of the section.
- A paging row (previous, page, next, per page) is one row of compact 28 px square chevron buttons
  and a 32 px combo on one center line; a count that has nothing to say is hidden, not left as an
  empty band.
- Alternating rows on for tables of records; off for short pick lists.
- The selected row is one band in the selection color: square cells, one opaque shade. No cell of
  it is transparent: over a transparent one Qt's Windows 11 style draws its accent mark, a blue
  tick in every cell.
- An empty view says so in its center (`view_empty_state.h`), muted 10 pt, never a blank frame.
  What is loading is said there too, and only while there are no rows: never over them.
- Columns (owner, 2026-11-19): every column is the user's to resize (`QHeaderView::Interactive`)
  and the last one fills the row; a double-click on a divider fits that column. At the default
  size every other column is as wide as its contents (never under its header text), and the
  name column gets the room left, never
  under a third of the view (or its contents, when narrower). When that is wider than the view,
  the view scrolls sideways.
  `fitColumnsToContents` applies this; it refits as data arrives until the user drags a divider.
- Hover, selection and alternate-row stripes cover the whole row, a tree's indentation and branch
  area included; a group row shows its label, with the outlined chevron to expand it.
- A pick-a-set list chosen by check boxes (owner, 2026-11-19): the check box is the selection. It
  sits at the far left in the theme's style; a click anywhere on the row or Space toggles it; the
  row may show hover but no selection highlight (`NoSelection`); a group row has a tri-state box
  for its children; Select All and Select None set the boxes. The first column always has room
  for the box, the indentation and the name.
- A check-box list whose code also uses the row selection (a details pane, a Customize button) keeps
  a selection band, but a subtle one: the hover color one step stronger, normal text color, never
  the accent fill, so a selected row is never mistaken for a checked one. The row painter applies it
  to any view whose rows carry check states and whose selection mode is not NoSelection
  (`item_view_rows.h`); a view whose check boxes ARE its selection (File Explorer) sets
  `kCheckBoxesFollowSelectionProperty` and keeps the accent. Owner, 2026-11-20. [gate:
  checkable-selection-band]
- Select All and Select None are one tri-state check box in that column's header, aligned with the
  rows' boxes (`sak::CheckableHeaderView`): empty when none are checked, checked when all are,
  partial between; a click checks all or unchecks all; Space works on it; accessible name "Select
  all". It acts on the rows the list shows (a filter narrows it, and its tooltip says so). No
  Select All or Select None buttons beside such a list.
- A view whose columns need more room than it has scrolls sideways (pill scroll bar, per pixel)
  rather than squeezing a column under its minimum; when everything fits, the last column takes
  the slack and no bar shows. No item view turns its horizontal scroll bar off.
- A column of paths, URLs, registry keys or command lines (`showWholePaths`): one line per row,
  shortened in the middle so the drive and the file name both show, the whole text in the tooltip
  and on Ctrl+C. Header labels align with the cells under them: left for text, right for numbers.

### Header rows and scroll bars [gate]

- A header row sits flush inside its rounded view: the first visible section rounds its top-left
  corner and the last visible section its top-right, to the view's inner radius (the 10 px frame
  less its 4 px padding: 6, `kCssRadiusMediumPx`); a single section rounds both. Qt's `:first`,
  `:last` and `:only-one` follow visible sections, so a hidden column does not leave a square end.
  The app is left-to-right only, so the corners are fixed.
- Scroll bars are thin pills: 12 px across both ways (8 px bar inside a 2 px margin), the track
  and the handle both rounded to half the bar (4), the track a faint tint of the border color,
  the handle darker, hover darker still. No arrow buttons. The corner where two bars meet takes the
  view's surface.
- Both come from the theme's one rule set; no widget restyles `QHeaderView` or `QScrollBar`.

### Side-by-side panes [gate]

Panes in a horizontal splitter (Advanced Search's tree, results and preview; Email Inspector;
the File Explorer's two panes; Organizer) share one structure:

- each pane is header row then content box; the header row is the standard row height (32: a
  title and any controls such as Sort, right-aligned), the title without a colon;
- the header row lives inside the splitter's child, so a handle runs the pane's full height and
  never stands above the boxes on its own;
- every pane's content box starts on the same line, with the same border, radius and padding.

Panes with no header row (the File Explorer's sidebar beside its tab strip; Wi-Fi Manager's two
groups) get no fake one (coordinator, 2026-11-23): their outer frames share one top line and one
bottom line, both above the footer row, and a sidebar's first item keeps its list padding. When
such a pane stands beside one that has a header row (the File Explorer's info pane and its
Details / Preview pill), every pane's outer edges, the header row included, share those lines.
[gate]

## 14. Tab bars and sub-tabs

The main tab bar: document mode, one 20 px themed icon per tab, never elided, scroll arrows from
the chevron set. It shows whole tabs only, the first against the left arrow and the open tab among
them (`sak::WholeTabsTabBar`). A sub-tab bar inside a page uses the same tab style without icons,
inside a pane with the page's 12 px margin (`test_app_theme`'s sub-tab margin check). A sub-tab
page paints no background of its own, so the pane's round corners show. A closable tab's close
button is the one close glyph, 16 px, visible in both themes.

## 15. Toolbars and command bars

One row, 40 tall, 8 between items, 32 controls (16 px icons in 28 px compact buttons where a
command bar is icon-only). Overflow goes to a "More" menu button with the chevron indicator.
In a row that mixes them (File Explorer's command bar; ruling 2026-11-20): text buttons (New,
View, More) are 32 tall, as every text button is; icon-only buttons are 28 x 28 and icon+chevron
flyouts 28 tall (section 3); every button sits on the row's one vertical center line, so the mixed
heights read as one row [gate: row-centre]. A text+chevron button such as More is P + text +
icon-to-chevron gap + chevron + P wide, P being the command-bar side inset.

## 16. Footer [gate]

Every tool page ends in one footer row made by `sak::addLogFooter`; on a tab whose sub-tabs share
one footer, it shows the current sub-tab's actions (owner, 2026-11-19): the Log switch at the left on
the page's 12 px margin, then a stretch, then the page's panel-level actions (Settings, Export,
Clear) right-aligned, 8 apart, at the standard button height. No second footer row and no panel
action row of its own above it. Help and About have no footer.

## 17. Status bar [gate]

Status goes to the main window's status bar, through the panel's status signal (L13's per-panel
status mechanism), while the panel is shown; switching tabs clears it. No panel has a status bar,
a status strip or a "Ready" label of its own.

Counts and summaries go there too (owner, 2026-11-19): "N items", "N selected", "N found", "Found N
files" never sit in a label inside a panel. The one exception is a count that is part of a
control, such as the page indicator "1 of 5" between a paging row's arrows. A result count that
must stay in view (a dialog over the main window) belongs in the results group's title ("Email
files (12)"), never in a status label, and the main status bar may repeat it (coordinator,
2026-11-24; the Email File Scanner). A panel's progress shows in its own progress area for its job,
or in the status bar's progress bar.

## 18. Dialogs and wizards

- Margins 16; 12 between the content and the button row.
- Buttons right-aligned in Windows order: the affirmative action first, then Cancel or Close
  (`QDialogButtonBox` does this). The affirmative button is primary, Cancel/Close/No secondary
  (`installDialogButtonTones`), a destructive confirm danger.
- Buttons 32 tall, at least as wide as their text plus 14 padding each side.
- Wizards: one look (`useAppWizardStyle`), Back and Next/Finish as in a dialog. The buttons say
  plain "Back", "Next", "Skip" and "Finish": no "<" or ">" as arrows (owner, 2026-11-19). [gate]
- A wizard page's content sits 16 px in from the wizard's frame and below its header, as seen,
  whatever QWizard's own inset (section 2, `WizardPageInset`). [gate]
- A question dialog wraps its text and is wide enough for what it asks.

### Settings dialogs

A settings dialog with three or fewer simple options (a combo, a check box, a spin box) does not
earn a modal (owner, 2026-11-19): its options sit inline in the panel, where they act, and the
Settings button and dialog go. A dialog with more keeps its dialog, standardized: title "<Panel>
Settings", one form (section 10), OK (primary, "Save") and Cancel at the standard height.

## 19. Progress and busy states

Every action that can take more than about 100 ms answers its click at once, and the window never
freezes. Slow work (folder walks, registry, WMI, PowerShell or any child process, network, raw disk)
runs off the GUI thread: `QtConcurrent::run` with a `QFutureWatcher`, or a `WorkerBase` thread.
Never `waitForFinished`, `QThread::wait` or a synchronous scan in a slot, a dialog constructor or
`initializePage`. A busy label set just before synchronous work does not count: the window cannot
paint it until the work ends.

Within 100 ms the person sees one of:
- the control's busy state: the button disabled with its busy text ("Scanning...",
  `sak::setButtonBusy`), with a busy line beside or under it; or
- a loading state where the result will appear: the dialog or page opens at once with its rows
  marked "Waiting" / "Reading...", or `ViewEmptyState::setLoading` over a view that is still empty.

`sak::BusyStrip` (`busy_feedback.h`) is the busy line: a progress bar 18 tall
(`kUiProgressBarHeight`), a line saying what is happening and to what ("Reading folders in Pat:
Downloads (4 of 9), 12,345 items so far"), and Stop.
- Countable work (folders, files, accounts, steps) shows done of total with its percentage. Work
  with no known total shows a busy bar, with a running count in the text. Never a spinning glyph.
- Anything that can run past about 3 s has Stop, in the danger tone, and closing the dialog or page
  stops it too, without waiting for it. Stop says "Stopping..." until the work has ended, then says
  what was and was not done.
- Results appear as they arrive where that makes sense (one folder, one account at a time). What
  has not arrived is marked so, never shown as empty or 0.
- A failure is said in place, in the error style (`BusyStrip::fail`, `warningPanelStyle`), naming
  what failed and why. A failed or stopped scan is never shown as "found nothing".
- The controls that would start the work again stay disabled until it ends, and a page's Next
  waits (`isComplete`) for data it needs rather than going on with half of it.

## 20. Error and empty states, and empty space

An error says what failed and what to do, in `kColorErrorText` on the error panel
(`warningPanelStyle`) or in a message box; never only color. A refused action keeps its control
enabled and says why when pressed, or is disabled with the reason in its tooltip.

One empty-state look everywhere: `ViewEmptyState` (`view_empty_state.h`), muted 10 pt text
centered in the view it describes, or a busy state while the view loads. Never a blank frame, and
never the same look for "empty" and "failed".

Space follows content (owner, 2026-11-19, Network Adapters): a detail area that has nothing to
show until something is selected takes one empty-state line (32 tall) and gives the rest of its
height to the list above it; once something is selected it grows to its natural height, and the
list keeps at least five rows. No page at its default size leaves a tall empty band between its
last content and its footer.

## 21. Decided by the owner (2026-11-19)

- Group box: the notched legend with no fill (section 11). The other option, a title above a filled
  box, was clean too but had no notch; a fill cannot sit under a notched title in Qt's style
  sheets (Qt paints a group's fill inside its border, so it showed under the title's lower half).
  Shots: before, notched, title-above, both themes, 100% and 150%.
- Text buttons 32 px, one height (section 3).
- Dialog and wizard margins 16 (section 2).
- No colons on form labels (section 10), one mechanical pass, Partition Manager last. [gate]
- Wizard buttons "Back", "Next", "Skip" (section 18). [gate]
- The Log switch is the only slider switch; any other on/off control is a check box (section 9).
  [gate]
- Wrapper tabs (App Management, Network, Email) get one shared footer that shows the current
  sub-tab's actions at its right (section 16).
- The 39 layouts that use 10 px spacing move to 8 or 12 by their role (section 1).
