# Unforgettable

**Everything in its place. Nothing in your way.**

A premium, lightweight file manager for Windows, built as a native C++23 application with Win32, Direct2D and DirectWrite. No Electron, no Chromium, no JavaScript runtime.

[![Windows CI](https://github.com/iyesska/unforgettable/actions/workflows/windows.yml/badge.svg)](https://github.com/iyesska/unforgettable/actions/workflows/windows.yml)
[![Release](https://img.shields.io/github/v/release/iyesska/unforgettable?label=release)](https://github.com/iyesska/unforgettable/releases/latest)
[![Platform](https://img.shields.io/badge/platform-Windows%2010%2F11%20x64%20%7C%20ARM64-0078D4)](https://github.com/iyesska/unforgettable/releases/latest)
[![License: MIT](https://img.shields.io/badge/license-MIT-blue.svg)](LICENSE)

<p>
  <a href="https://github.com/iyesska/unforgettable/releases/latest"><strong>Download latest release</strong></a>
  &middot;
  <a href="#build">Build from source</a>
  &middot;
  <a href="CHANGELOG.md">Changelog</a>
  &middot;
  <a href="#contributing">Contributing</a>
</p>

![Unforgettable, dark theme](screenshots/unforgettable-dark.png)

## Status

Version **0.2.0** is a complete desktop file manager for daily use: it browses real folders and performs the everyday file operations - copy, cut, paste, rename, delete, new folder, drag and drop, tabs and split view - through the Windows shell engine. It never ships fabricated or placeholder data.

The interface ships in English and Spanish, follows the Windows display language by default and can be switched from the appearance menu. Light and dark themes are complete, as is a system theme that follows the Windows app theme. Windows high-contrast mode replaces the palette with the current system colors, including selected-row text.

<p align="center">
  <img src="screenshots/unforgettable-light.png" alt="Unforgettable, light theme" width="100%">
</p>

## Download

Prebuilt packages are published on the [releases page](https://github.com/iyesska/unforgettable/releases) when a version is released: a portable ZIP and a per-user installer for x64, plus a portable ZIP for ARM64. Neither package requires administrator rights.

## What works

- **Details view** with Name, Type, Size and Date modified. Sorting by any column, ascending or descending, with an optional "folders before files" rule.
- **Lazy list thumbnails** for images, videos, PDFs, ebooks, camera raw files and common design formats. The shell renders them on a background thread as rows become visible; the UI thread only uploads finished pixels, and the cache keeps scrolling and revisiting folders fast. Images inside a ZIP archive are decoded from the archive stream instead. Folders and unsupported types keep their icons. Shell extraction has a four-second budget, so a broken thumbnail provider cannot block the other previews or rows.
- **Real, asynchronous filesystem access.** Directory enumeration and sorting run on a worker thread; the UI thread never touches the disk. Large folders stay responsive (5,000 entries load in about 2 ms of core work). The open folder is watched, so files created, renamed or deleted by another program appear without a manual refresh; changes that arrive during a load or an inline rename are deferred until the pending edit finishes.
- **Navigation** with a real history: back, forward, up, breadcrumb segments, and an editable path field that accepts environment variables (`%TEMP%`), quotes, forward slashes, extended-length paths and relative paths such as `..` or a child folder, resolved against the current folder. Typing a partial path lists the matching subfolders in a themed drop-down built by the background worker, never on the UI thread; choose one with the arrow keys, complete its name with `Tab` or click it, and `Enter` opens the highlighted folder. Right-click Back or Forward to list the folders in that direction and jump straight to one. When a path is too long for the toolbar, the middle segments collapse into an ellipsis that opens a menu listing them, with "Edit address" as the last entry. Launching the app with a path opens that folder; when the argument names a file, its folder opens with the file already selected.
- **Recursive search**: press `Ctrl`+`Shift`+`F` or choose "Search subfolders" from the folder menu to search the current folder and every subfolder, or the open ZIP archive. Results appear with paths relative to the folder, update after a short debounce as you type, respect the hidden/system visibility toggles, and show relative paths for nested matches. Search terms are case-insensitive substrings, and a term containing `*` or `?` matches the whole name as a wildcard, so `*.txt` or `report-?.pdf` work; the `Ctrl`+`F` filter shares the same matcher. The search runs on the tab's background worker, can be canceled at any moment, skips reparse points to avoid loops, and returns every match. A search stays with its tab: switching away and back restores the query and its results, refreshed on that tab's worker. While results are shown, the searched tree is watched recursively, so a file created, renamed or deleted in any subfolder joins or leaves the results without a manual refresh. An optional "Search file contents" toggle in the folder menu also streams and scans common text and source files of any size, including files inside the open ZIP archive. "Open containing folder" jumps to a nested result's folder with the item selected, and renaming a single result does the same before starting the inline editor. Batch rename, paste and new-item actions are disabled while results are shown; press `Esc` or click the clear button to return to the folder.
- **Tabs** for keeping several folders open in one window. Each tab owns its history, listing, selection and scroll position, so switching away and back restores exactly where you were. Returning to a tab re-enumerates its folder on the tab's worker, so changes made while it was inactive appear without losing the selection or scroll position. Tabs persist across restarts. Create a tab with `+`, `Ctrl`+`T` or a double-click on empty tab-strip space; close it with the tab button, a middle-click or `Ctrl`+`W`. `Ctrl`+`Shift`+`T` or "Reopen closed tab" in the tab menu brings back the most recently closed tab. Drag a tab to reorder it, or move the active tab with `Ctrl`+`Shift`+`Page Up`/`Page Down` or "Move tab left"/"Move tab right" in its menu; right-click it to close it, close the others, close everything to its right, duplicate it in the folder it is showing, reopen the last closed tab, open it in split view or open it in a new window, and drop files on it to move or copy them into that tab's folder and bring it to the front. Renaming a folder from any tab updates every other tab, history entry, closed tab and favorite that pointed inside it, so a folder can be renamed without breaking the places already open. When tabs outgrow the strip the `+` button stays pinned and clickable, wheel or the visible arrow buttons scroll the row, and the active tab is always brought into view.
- **Multiple windows** with `Ctrl`+`N` or "Open in new window". Each window is an independent process with its own tabs, split view, history and background operations, so a slow folder or a file dialog never freezes the others, and files can be dragged between windows with the same OLE drag and drop used everywhere else. A folder renamed in one window is followed by every other window that has it open, including its tabs, histories, split pane and search root. Secondary windows open at the current folder, never write the settings file and leave the primary session untouched.
- **Split view** with two independent panes. Toggle it from the toolbar button, the folder menu or `Ctrl`+`Shift`+`E`; press `F6` to move focus between panes. A sidebar place or another tab can also open directly in the second pane from its context menu, without moving the first pane. Each pane keeps its own folder, history, filter, selection and column widths, and every file action applies to the focused pane. The sort order is shared by the window, so sorting from either pane reorders both and the column header state always matches what both panes show. Drag the divider to resize the panes; its position and whether split view was open, with the second pane's folder, are remembered for the next window.
- **File management** through Windows `IFileOperation`: copy, cut, paste, rename inline and delete with native progress and error reporting. Paste can target the current folder, any folder row or a sidebar place directly, without opening it first; **Copy to...** and **Move to...** send the selection to a folder chosen in the native picker. Deletions go to the Recycle Bin by default; permanent deletion requires an explicit confirmation. Copying into the same folder generates Explorer-style `- Copy` names.
- **Batch rename**: select several items, press `F2` and type a base name. Items become `Base (1).ext`, `Base (2).ext` and so on in list order, each keeping its own extension. Existing names are skipped and every generated name is validated before the first rename runs.
- **ZIP archives**: double-click a `.zip` to browse it in place, including a ZIP stored inside another ZIP. Folders, names, sizes and dates come from a built-in ZIP reader, so navigation, sorting, filtering, tabs, split view, multiple windows, recursive search, Quick Look and thumbnails work on the virtual path and on archives nested at any depth. Select entries and choose "Extract next to archive" to copy only those items into the archive's real folder, or choose "Extract all" in the background menu to unpack the current folder (or the whole archive at its root) into a new sibling folder. "Extract to..." opens a native folder picker when another destination is wanted. Extraction runs on a background thread with the native progress UI, and nested archives are extracted directly from the reader. Pasting files or folders copies them into the open archive; a name that already exists is rejected instead of overwritten. "Compress to ZIP" builds a new archive next to the selection and copies the selected files and folders into it; inside an archive it adds the new ZIP to the same folder. New folder and New text file create real entries in the open archive folder, including nested folders. Double-clicking a file inside an archive extracts a private temporary copy, opens it with its default application and writes every saved change back into the archive, including nested archives, while Unforgettable is running; editors that replace the file when saving are supported and transient archive locks are retried. `F2` renames a file or folder at any depth, and `Delete` removes the selection, including every entry below a folder; both operations rewrite the archive through a verified temporary copy and work on standard and ZIP64 archives, including entries stored in nested archives. Archives have no Recycle Bin, so archive deletions are permanent.
- **Undo and redo for renames**: `Ctrl+Z` reverts the last rename or batch rename and `Ctrl+Y` (or `Ctrl+Shift+Z`) applies it again. The folder menu lists "Undo rename" and "Redo rename" with the same state, so the history is reachable without the keyboard, and a rename that only changes letter case can be undone as well. Every step is checked for missing sources and name collisions before anything is touched, and starting a copy, move or delete clears the rename history so it can never act on stale paths.
- **Drag and drop** between Unforgettable and Explorer or any other shell application. Drop onto empty list space, a folder row, a sidebar place or a tab; hold `Ctrl` to copy and `Shift` to move. A `Ctrl`-drag back onto the item's own folder creates an Explorer-style `- Copy` duplicate instead of doing nothing. Internal drags highlight the exact destination, hovering a folder during a drag opens it after a moment, and external drags show the native Windows drag image. Entries dragged out of a ZIP are extracted to a temporary folder for the target and cleaned up when the drag ends; files dropped on an open ZIP are copied into it, so archive drops always copy.
- **Places and favorites sidebar** for Home, Desktop, Downloads, Documents, Pictures, Music, Videos and OneDrive when available, plus a FAVORITES section and every local or mapped network drive with its actual free space. A NETWORK section shows servers discovered by the Windows network providers; open a server root such as `\\SERVER` to list its disk shares, or type any UNC path in the path bar. Right-click a place for open, open in split view, new tab, new window, paste, favorites, Explorer, copy path and Properties. Favorites keep their order and can be moved up or down from the same menu. Drag the sidebar's right edge to resize it, or hide it with `Ctrl`+`B` or the "Show sidebar" toggle so the list uses the full window width; the chosen width and visibility persist, and keyboard focus skips the sidebar while it is hidden.
- **Custom window chrome** drawn with Direct2D: borderless window with native resize borders, snapping, shadow, maximize handling and taskbar icon. The supplied Unforgettable mark is used as the app icon and title-bar mark.
- **Context menus** drawn inside the window: open, open an archive, open in a new tab, split view or new window, open a PowerShell terminal in a folder, open with, extract a ZIP or the selected entries, compress to ZIP, show in Windows Explorer, cut, copy, copy or move to a chosen folder, rename, delete (including permanent), create shortcut, add to favorites, copy path(s), new folder, new text file, paste into the current folder, a folder row or a sidebar place and the standard Windows Properties sheet, merged into one sheet for a multiple selection and also available for the current folder from empty space.
- **Status bar** with real data only: item and folder counts, selected size (marked as files-only when the selection contains folders), drive free space, process working set and CPU usage.
- **Hover hints** for icon-only toolbar buttons, tabs, sidebar places and truncated file names. After a short delay a small themed tooltip reveals the full action name, folder path or file name; it is also published to UI Automation as a tooltip node and disappears on leave, click, wheel, key press, drag or menu.
- **Keyboard-first operation**, with `Tab` and `Shift`+`Tab` traversal across the tabs, address bar, sidebar and file list, range and multi-selection plus direct path editing.
- **Marquee selection**: drag a rectangle over empty list space to select every row it touches, or hold `Ctrl` to add those rows to the current selection.
- **Quick Look**: press `Space` on a selection to preview it without opening anything. Text files show their first lines - long previews scroll with the mouse wheel, `Page Up`/`Page Down`, `Home` and `End`, or by dragging the slim scrollbar thumb - and when the file came from a content search the preview opens at the first matching line, tints it and reports its number in the header, so a long file does not need to be read by hand. Images decode at full quality with their EXIF orientation applied, so phone photos appear upright; scroll over one or press `+`/`-` to zoom in up to 8x, drag or use the arrow keys to pan while zoomed, press `0` or double-click to return to fit, and the current magnification appears in the corner of the card while zoomed. Other files use the Windows shell thumbnail. Works inside ZIP archives too, including nested ones: the entry is decompressed from the archive, so nothing is extracted. A folder preview reports its recursive size, file count and subfolder count - inside ZIP archives too - calculated on the preview worker with reparse points skipped. A ZIP file preview does the same for its own contents, reporting the file and folder counts and the uncompressed size without opening the archive. Selecting several items shows their combined file size, and if the selection contains folders the preview says that folder contents are not included rather than presenting a zero total. Open the previewed item with `Enter` or the Open button, `Up`/`Down` preview the previous or next item while the card stays open, and close with `Space`, `Esc`, a click outside the card or the close button; any other command closes the preview before it acts, so a shortcut never changes the list hidden under the card.
- **Local settings** in `%LOCALAPPDATA%\Unforgettable\settings.ini`. Theme, language, sorting, last folder, open tabs, favorites, per-folder column widths, column visibility, sidebar width and visibility and window geometry persist across restarts.
- **No telemetry, no background services, no indexing, no elevation.** The app links only against Windows system libraries and the embedded Manrope font.

## Keyboard shortcuts

| Shortcut | Action |
| --- | --- |
| `Alt`+`Left` / `Alt`+`Right` | Back / forward |
| `Alt`+`Up` or `Backspace` | Go to parent folder |
| `Alt`+`D` or `Ctrl`+`L` | Edit the current path |
| `Ctrl`+`F` | Filter the current folder |
| `Ctrl`+`,` | Open the appearance, sorting and language menu |
| `Ctrl`+`Shift`+`F` | Search the current folder or archive and its subfolders |
| `Enter` | In the path editor: navigate. In the list: open the focused item. In the search field: focus the results. While renaming: commit |
| `Esc` | Exit search, cancel path editing or inline rename, close a menu or Quick Look, return focus to the list from the tabs or sidebar, or clear the list selection |
| `Space` | Open or close Quick Look for the current selection |
| `Page Up` / `Page Down` / `Home` / `End` (Quick Look) | Scroll a long text preview |
| `Up` / `Down` (Quick Look) | Preview the previous / next item |
| `+` / `-` (Quick Look image) | Zoom in / out |
| `0` (Quick Look image) | Return the image to fit |
| Arrow keys (Quick Look image while zoomed) | Pan the image |
| `Tab` / `Shift`+`Tab` | Move keyboard focus between the tabs, address bar, sidebar and file list |
| `Left` / `Right` (tabs focused) | Previous / next tab |
| `Up` / `Down` (address editor) | Choose a matching subfolder; `Enter` opens it and `Tab` completes its name |
| `Up` / `Down` (sidebar focused) | Move the place cursor; `Enter` opens it |
| `F2` | Rename the selected item inline, or a multi-selection as `Name (1)`, `Name (2)`... |
| `Ctrl`+`Z` | Undo the last rename or batch rename |
| `Ctrl`+`Y` / `Ctrl`+`Shift`+`Z` | Redo the last undone rename |
| `Delete` | Move the selection to the Recycle Bin |
| `Shift`+`Delete` | Delete the selection permanently (confirmation required) |
| `Ctrl`+`C` | Copy the selected files |
| `Ctrl`+`X` | Cut the selected files |
| `Ctrl`+`V` | Paste files into the current folder |
| `Ctrl`+`Shift`+`C` | Copy the selected path(s) as text |
| `Ctrl`+`Shift`+`N` | Create a new folder and rename it inline |
| `F5` or `Ctrl`+`R` | Refresh the current folder |
| `Ctrl`+`T` | Open a new tab in the current folder |
| `Ctrl`+`N` | Open a new window at the current folder |
| `Ctrl`+`W` | Close the active tab |
| `Ctrl`+`Shift`+`E` | Toggle split view |
| `Ctrl`+`B` | Show or hide the sidebar |
| `F6` | Move focus between split panes |
| `Ctrl`+`Tab` / `Ctrl`+`Shift`+`Tab` | Next / previous tab |
| `Ctrl`+`Shift`+`Page Up` / `Page Down` | Move the active tab left / right |
| `Ctrl`+`1` ... `Ctrl`+`8` | Select that tab |
| `Ctrl`+`9` | Select the last tab |
| `Up` / `Down` | Move the selection |
| `Page Up` / `Page Down` | Move one screen |
| `Home` / `End` | First / last item |
| `Shift`+arrows / `Shift`+click | Extend the selection |
| `Ctrl`+click | Toggle one item in the selection |
| `Ctrl`+`A` | Select all items |
| `Ctrl`+`Shift`+`H` | Show or hide hidden items |
| `Ctrl`+`Shift`+`S` | Show or hide protected system items |
| `Alt`+`Enter` | Windows Properties for the selection, merged when several items are selected, or for the current folder when nothing is selected |
| `Shift`+`F10` or the Menu key | Open the context menu for the focused file, tab, sidebar place or current folder |

Double-click opens an item. Column headers sort; clicking the active column reverses the order. The appearance menu offers the same sort keys, the sort direction and the folders-first rule for keyboard and screen-reader use. Right-click a column header for the same sorting options plus "Show type column", "Show date column", "Show size column" and "Reset column widths"; the type and date columns still collapse automatically on narrow windows. A right-click on empty list space opens folder actions. Middle-click a tab to close it, a sidebar place to open it in a new tab, or a folder to open it in a new tab. Drag a column divider to resize the column, double-click one to fit the column to its rows, drag the split divider to resize the panes, and drag the sidebar's right edge to resize it. Right-click the title bar for the standard Windows system menu, and hover the maximize button for the Windows 11 snap layouts. Inside the inline rename editor, `Ctrl`+`A`, `Ctrl`+`C`, `Ctrl`+`X` and `Ctrl`+`V` work on the file name text.

Drag files with the left mouse button. The default effect is a move inside one volume and a copy across volumes; `Ctrl` forces a copy and `Shift` forces a move. Dropping a folder into itself or a descendant is rejected.

## Build

### Requirements

- Windows 10 or Windows 11, x64 or ARM64
- Visual Studio 2022 Build Tools with the **Desktop development with C++** workload (MSVC 19.38 or newer)
- CMake 3.25 or newer and Ninja. `scripts/build.ps1` locates the copies bundled with Visual Studio.
- PowerShell 5.1 or newer

### One command

```powershell
powershell -ExecutionPolicy Bypass -File scripts\build.ps1 -Configuration Release -Test
```

The script imports the MSVC environment, configures the matching preset, builds and runs the test suite. The executable is written to:

```
build\release\bin\Unforgettable.exe
```

Available configurations are `Debug`, `Release` and `RelWithDebInfo`. Add `-Clean` to recreate the build directory. Pass `-Architecture arm64` to build for ARM64: a native ARM64 host uses the native toolchain, while an x64 host cross-compiles with the ARM64 MSVC tools and writes to `build\arm64\release-arm64\bin`. ARM64 tests run only on an ARM64 host, so a cross-build reports a warning and skips them.

### Manual CMake

Run these from a shell where `vcvars64.bat` has been imported:

```powershell
cmake --preset release
cmake --build --preset release
ctest --preset release
```

For ARM64, import `vcvarsarm64.bat` on an ARM64 host (or `vcvarsamd64_arm64.bat` to cross-compile) and use the `release-arm64` presets.

### Run

```powershell
.\build\release\bin\Unforgettable.exe
.\build\release\bin\Unforgettable.exe "C:\Windows\System32"
```

An optional first argument sets the starting folder. Without one, the app restores the last folder from settings.

### Package

```powershell
powershell -ExecutionPolicy Bypass -File scripts\package.ps1 -Configuration Release -Architecture x64 -Installer
```

The script rebuilds unless `-SkipBuild` is passed, stages the executable with the documentation and font license, and writes to `dist\`:

- `Unforgettable-<version>-win-x64-portable.zip`, ready to extract and run.
- `Unforgettable-<version>-win-x64-setup.exe` when Inno Setup 6 is installed. The installer is per user (`%LOCALAPPDATA%\Programs\Unforgettable`), requests no elevation, registers an uninstaller and adds Start Menu and optional desktop shortcuts.

Pass `-Sign` with either `-CertificateThumbprint <SHA1>` (or `UNFORGETTABLE_CERT_THUMBPRINT`) for a certificate already in the Windows store, or `-CertificatePath <file.pfx>` (or `UNFORGETTABLE_CERT_PATH`) plus `UNFORGETTABLE_CERT_PASSWORD` for a PFX. The script signs the executable and installer with SHA-256, adds an RFC 3161 timestamp from `-TimestampServer` (DigiCert by default), and verifies every signature with `signtool verify /pa`. Without a certificate the packages are produced unsigned.

CI builds both x64 packages and the ARM64 portable archive on every push/PR. When the `UNFORGETTABLE_CERT_BASE64` and `UNFORGETTABLE_CERT_PASSWORD` repository secrets are configured, CI also signs the x64 release artifacts. Until a code-signing certificate is configured, published packages may be unsigned and Windows SmartScreen can show a warning.

The appearance menu links to the GitHub releases page. The app does not download or install updates by itself; releases stay as explicit, user-initiated downloads.

## Architecture

| Layer | Responsibility |
| --- | --- |
| `src/core` | Path normalization and breadcrumbs, directory enumeration, immutable listings and sort indices, navigation history, settings, value formatting. No UI dependencies. |
| `src/services` | `DirectoryLoader`: one background worker per tab, coalesced navigation requests, generation tokens and cancellation, asynchronous sorting. `ThumbnailLoader`: queued shell and archive-stream thumbnails on one STA thread. `PreviewLoader`: Quick Look decoding. |
| `src/platform/windows` | Drives, known folders, network discovery and share enumeration, shell actions, ZIP parsing, nested-archive browsing, extraction and rewriting, a verified ZIP rewrite path for replacements, renames and deletions, file clipboard, OLE drag and drop, `IFileOperation` file management, task dialogs, system theme, process metrics, a window-hosted UI Automation provider, and localized Win32/HRESULT error mapping. |
| `src/ui` | Direct2D/DirectWrite renderer, theme tokens, icons, list thumbnail cache, custom title bar, tab strip, toolbar, sidebar, status bar, popup menus and the virtualized details view. |
| `src/app` | Window creation, message loop, layout, commands and resource wiring. |

Design decisions worth knowing:

- **Immutable snapshots.** A completed enumeration produces a `DirectoryListing` shared by `shared_ptr`. Sorting creates a new index over the same entries rather than mutating them, so painting never observes a partially updated list.
- **Accessibility scales with the folder.** The UI Automation tree is published as an immutable snapshot rebuilt only when the structure changes, and not at all while no assistive technology is listening; a client that attaches later receives a fresh snapshot on its first request. Selection, focus, name and value updates are applied against that snapshot, so moving through a large folder or typing in the address bar does not rebuild every row. Switching tabs republishes the tree for the folder that becomes active, so clients never keep reading the previous tab's rows or path. Visible column headers are exposed as buttons that sort their column and report their position and count in the header row, the inline rename editor is published as an editable text field, so assistive technology can read and replace the current name, and the file list publishes the ScrollPattern with its vertical position and visible share, so a long folder can be scrolled by row, page or percentage from a screen reader; each row also serves the ScrollItemPattern, so assistive technology can bring a specific offscreen item into view. The list is exposed as a data grid with its row and visible column counts, and every row reports its grid position and column span, so clients can move through a folder by coordinates instead of walking the tree. The active sort is published as item status on the folder and its column header, so a screen reader can tell which column orders the list and whether it is ascending. Checkable menu commands - themes, hidden and system items, sort keys and direction, columns, search scope and language - publish the TogglePattern with their live state, while plain commands do not, so a screen reader offers a toggle only where one exists. The status line is a polite live region: action feedback such as split-view changes, copy results and errors raises a LiveRegionChanged event, so a screen reader announces it without moving focus. Path suggestions are grouped in their own list, and the row highlighted with the arrow keys reports itself as selected, so the address field's completion is discoverable and operable without sight.
- **The UI thread never blocks on the filesystem.** Each tab has its own worker, so a slow folder in one tab does not delay another. Only workers enumerate or sort; results arrive as window messages. A new navigation in a tab supersedes that tab's pending work instead of queueing behind it.
- **Custom chrome without losing native behavior.** `WM_NCCALCSIZE` removes the standard frame while `WM_NCHITTEST`, `WM_GETMINMAXINFO` and DWM preserve resize borders, snap layouts, shadows, maximizing to the work area and the taskbar icon.
- **Shell-native file operations.** The clipboard uses `CF_HDROP` plus the Preferred DropEffect format, so items copied here paste in Explorer and vice versa. Copy, move and delete run asynchronously through `IFileOperation` with a progress sink; the UI stays responsive and refreshes when the shell finishes. Permanent deletion always requires an explicit task-dialog confirmation.
- **Standards-based drag and drop.** Dragging publishes `CF_HDROP` through an `IDataObject` and `IDropSource`; dropping accepts the same format through an `IDropTarget`, so files move between Unforgettable and Explorer without a private protocol. The shell's `IDropTargetHelper` draws the native drag image over the app, and destinations are validated before any operation starts.
- **One tab state, restored exactly.** Every tab keeps its own `DirectoryListing`, selected names, focused row and scroll offset. Names rather than indices are stored, so a refreshed tab reattaches the selection even if the sort order changed.
- **One rename, every window.** A successful rename is sent to the other Unforgettable windows over `WM_COPYDATA`. Each receiver remaps its tabs, histories, search roots, split view, closed tabs, favorites and rename history to the new path, then reloads or restarts its search locally, so a folder renamed anywhere stays open everywhere without a manual refresh.
- **One visual system.** Manrope is embedded at five static weights; color, spacing and type tokens live in `src/ui/theme`. Menus are drawn by the same renderer as the rest of the window, so light, dark and system high-contrast palettes stay consistent. Every UI addition follows the project design skill in `.opencode/skills/unforgettable-design/SKILL.md`, which fixes the token, type, spacing, component, state, motion and accessibility rules for the app.
- **Honest state.** Loading, empty and error states are distinct; errors use the actual Win32 code, mapped to stable text in the current interface language. Buttons that appear are wired to real actions.

### Project layout

```
assets/            Logo files, .ico, Manrope fonts and OFL license
scripts/build.ps1  MSVC + CMake + Ninja build entry point
src/app/           Application entry point, main window, resources
src/core/          Filesystem, formatting, navigation and settings logic
src/platform/      Windows-specific services
src/services/      Background directory loader
src/ui/            Renderer, theme, components and views
tests/unit/        Native unit-test runner and suites
```

## Performance

Measured on Windows 11, 16 logical processors, Release build, warm filesystem cache:

| Metric | Result |
| --- | --- |
| Start to first window | 216-317 ms (3 runs) |
| Enumerate `C:\Windows\System32` (4,997 entries) | 1.7-2.1 ms core work (5 runs) |
| Working set / private memory after 3 s idle | ~54 MB / ~70 MB |
| Idle CPU, sampled by the app | 0.1-0.4 % |
| Executable size | 1.50 MB |

These are measurements, not budgets. Enumeration and sorting stay off the UI thread, and the list is virtualized, so only visible rows are painted.

## Testing

The native test executable covers path normalization, listing construction and sorting, directory enumeration, formatting, file-name validation, drop destination rules, settings round-trips, navigation history, preview classification, thumbnail classification, ZIP path detection, ZIP64 parsing and rewriting, entry replacement and renaming, DEFLATE decoding, nested-archive enumeration, extraction and mutation, and localization lookup. Run it with:

```powershell
ctest --preset release
```

or directly:

```powershell
.\build\release\bin\unforgettable-tests.exe
```

The core suite currently has **206 cases** and passes. GitHub Actions builds and runs it on x64 Debug, x64 Release and a native Windows 11 ARM64 runner, and produces the x64 installer, x64 portable archive and ARM64 portable archive as artifacts. UI behavior - window chrome, themes, menus, path editing with asynchronous folder completion, keyboard navigation, recursive filename search, including inside ZIP archives, optional text-content search including inside ZIP archives, and its empty state, inline rename, batch rename, rename undo and redo, renaming files and folders inside ZIP archives, new folder, copy/cut/paste, Recycle Bin, permanent deletion, ZIP browsing, all extraction modes including the current archive subfolder, compressing a selection into a new ZIP in a real folder or inside an archive, pasting files and folders into archives, creating folders and text files inside archives, deleting or renaming entries and folders inside nested archives, editing archived files through their default app with automatic write-back, list thumbnails inside ZIP archives, drag and drop in both directions with Explorer, including dragging entries out of a ZIP and dropping files into one, spring-open folders during a drag, shortcut creation, per-folder column widths, favorites, sidebar resizing and hiding, marquee selection, Quick Look previews, hover tooltips on toolbar buttons and elided names, list thumbnails, UNC server and share browsing, tab creation, switching and overflow scrolling, dropping files on tabs, session restoration and closing, renaming a folder that is open in another tab, in the split pane, in another window and as a favorite, split view, multiple windows, OneDrive browsing, drive arrival and removal, the Spanish interface, UI Automation traversal and activation of tabs, toolbar, sidebar, path suggestions and file rows through the Windows UI Automation client APIs, and installer installation and uninstallation - was verified manually on a disposable folder.

A second CTest target named `ui` runs an end-to-end UI Automation smoke test: it launches the real executable on a disposable folder, finds the window through the UI Automation client API, checks the exposed tree and screen bounds, reads the active sort from item status, reads the file list's data-grid row and column counts and locates its first item through GridItemPattern, waits for a file created outside the app to appear through the folder watcher, opens Quick Look on a text file and checks its summary and decoded text, previews the next item with `Down` and returns to the previous one with `Up` while the card stays open, scrolls a long text preview to the end and back to the top with the keyboard and then drags its scrollbar thumb to the bottom, checking the reported position at each step, switches on content search, finds a file by a word that appears only in its body, opens Quick Look from the result menu and checks that it reports the matching line, opens an image preview, zooms it with the wheel and checks the reported magnification before a double-click returns it to fit, also zooms with the keyboard, pans the zoomed image with the arrow keys and checks that the card stays open before `0` returns it to fit, opens a folder preview and checks its recursive file and folder counts, previews a ZIP fixture and checks its file count and uncompressed size, selects a row, moves the selection to another row, opens a folder, right-clicks Back and jumps to the previous folder from its history menu, returns with Forward and then Back, opens a folder with more rows than fit and drives the file list's ScrollPattern by page and percentage, brings an offscreen row back with ScrollIntoView, creates tabs and switches between them, renames a folder from the first tab and checks that a tab which had it open follows the new path, overflows the tab strip to check the pinned new-tab button and its scroll arrows, starts a subfolder search from the folder menu, checks that a file created in a deep subfolder joins the active results without a manual refresh, switches to another tab and back to check that the query and its results stay with the tab, then returns to the folder with `Escape`, searches again with a `*.txt` wildcard and checks that only text files remain, enables split view, moves focus between the panes with `F6` and sorts both from one header, closes the second pane again, navigates to a deep path whose breadcrumbs collapse, opens the hidden-segment menu and jumps to a collapsed segment, walks the `Tab` focus cycle across the tabs, address bar, sidebar and list, types a path prefix, selects a suggestion without navigating and checks that the suggestion list reports the arrow-key highlight through SelectionItemPattern, opens the highlighted folder, navigates with a child folder and `..` through the exposed address node and checks the editor closes with focus back on the list, renames a file through the exposed inline editor, renames a second file with only a letter-case change and undoes it from the folder menu's Undo rename command, checks that Redo rename starts disabled, renames an entry inside a ZIP with only a letter-case change and checks the new spelling, hovers an icon-only toolbar button to read its exposed tooltip, opens the column header menu to check its sort and column actions, hides and restores the size column through its exposed TogglePattern, confirms plain menu commands do not advertise that pattern, checks the accessible column header buttons and their position in the set, hides and restores the sidebar through its exposed TogglePattern and checks that the file list takes the freed space, verifies that the status line is a polite live region and that an action status update raises LiveRegionChanged, extends the selection and opens the merged Windows Properties sheet for two files, and opens and closes the tab, sidebar and context menus from the keyboard, checks that the tab menu exposes Reopen closed tab, closes a tab from that menu and reopens it, moves the active tab left and back through the same menu, navigates inside the active tab, checks that its accessible name and help report the folder on screen, duplicates it from that menu to check the new tab opens that folder, closes the duplicate, checking the place menu's folder actions and the folder row's window, Terminal, Properties, Copy to and Move to actions, before opening the settings menu and closing the window through its accessible close button, then launches a second window on a folder, renames that folder from the first window and checks that the second window follows the new path in its list and address, and finally launches an instance with a file path and checks that the folder opens with that file selected. It requires an interactive desktop and reports a skip when none is available, so CI agents without a visible window station do not fail. Run it explicitly with:

```powershell
.\build\release\bin\unforgettable-ui-tests.exe .\build\release\bin\Unforgettable.exe
```

## Scope and limitations

Unforgettable 0.2.0 is a focused, complete file manager rather than a clone of every Explorer feature. For the current download/signing status and known CI notes, see the [latest release notes](https://github.com/iyesska/unforgettable/releases/latest).

- Drag and drop moves or copies files and can create shortcuts from the context menu, but does not reorder rows.
- Copy, move and delete are delegated to the Windows shell engine, so conflict, elevation and long-operation prompts are the native Windows ones. In-app undo and redo cover renames only; deleted items are restored from the Recycle Bin.
- Search matches names and relative paths under the current folder or open ZIP archive, including nested archives, and can optionally stream the contents of common text files of any size, including files inside the open ZIP archive and nested archives. Name terms are case-insensitive substrings unless they contain `*` or `?`, which turn the term into a whole-name wildcard; content search still looks for literal terms. There is no persistent content index and drive-wide search is limited to the current root. Batch rename, paste and new-item actions are disabled while search results are shown.
- ZIP archives are browsable, previewable and extractable, selections can be compressed into a new ZIP, archives accept pasted or dropped files and folders, new folders and text files can be created, entries can be renamed or deleted at any depth, and a file opened from an archive is written back when its external editor saves over the temporary copy. Unforgettable has no built-in document editor, and the write-back only happens while the app is running. Archives nested inside other archives can be browsed, searched, previewed, thumbnailed, extracted, renamed, deleted, pasted into and edited; a stored nested archive opens in place at any size, a deflated one is decompressed to a temporary file and opened at any size, and extraction streams both stored and deflated files of any size. Dragging an entry out extracts it to a temporary folder that is removed when the drag data object is released. Temporary edit, drag and nested-archive files left behind by a crashed or killed process are removed at the next start. Archive drops always copy; moving into an archive is not offered. Rename, delete and content updates rewrite standard and ZIP64 ZIP files; multi-disk archives and encrypted entries are rejected.
- Network shares and cloud placeholders go through the same Windows filesystem APIs as local folders: mapped drives appear in the sidebar, UNC paths work in the path bar, and opening a server root lists its disk shares. Server discovery uses the Windows network providers and runs off the UI thread; on a workgroup with the computer browser unavailable it can stay empty or take a while, which is why direct UNC paths remain the reliable route. Credential and provider prompts are the Windows ones. The sidebar follows drive arrival and removal as Windows reports device changes; a folder that disappears while open shows the usual Windows error when refreshed.
- Updates are explicit signed packages from the releases page; there is no silent download or self-install path. The app never checks for updates on its own and never stores a GitHub token.
- English and Spanish are included; other Windows display languages fall back to English. Windows error codes are mapped to stable in-app text rather than `FormatMessage` output.
- Windows open as independent processes with tabs. Settings are per user and shared between windows; secondary windows never replace the primary session or write the settings file. The primary window restores its size, position and maximized state at launch, keeping a saved position on a monitor only while that monitor is still available, and the split-view divider position is kept too. The session is written on a normal exit and also on Windows sign-out or shutdown, which can end the process without a close message. When split view was open, it reopens with its last second-pane folder if that folder still exists. The app never requests elevation.
- x64 Debug and Release and ARM64 Release are built and tested on GitHub Actions, including the unit suite on a native Windows 11 ARM64 runner.
- A very long path is passed to Win32 with the `\\?\` prefix internally; behavior still depends on what the filesystem and Windows components accept.

## Contributing

See [CONTRIBUTING.md](CONTRIBUTING.md). Please report security issues privately via [SECURITY.md](SECURITY.md).

## License

Unforgettable is released under the [MIT License](LICENSE). Copyright (c) 2026 iyesska.

Manrope is Copyright 2018 The Manrope Project Authors and is licensed under the SIL Open Font License 1.1; see [assets/fonts/OFL.txt](assets/fonts/OFL.txt). The Unforgettable name, logo and mark are brand assets of iyesska and are not covered by the MIT License.
