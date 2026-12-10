# Product

<!-- impeccable:product-schema 1 -->

## Platform

windows

## Stack

C++23, Win32, Direct2D, DirectWrite, Windows Imaging Component, CMake, Ninja. A native Win32 application; no Electron, Chromium or JavaScript runtime.

## Users

Windows 10 and Windows 11 users who work with files every day and want a faster, quieter, more legible alternative to File Explorer. They value keyboard control, low resource use and a visually calm workspace. The first release targets x64 and ARM64 Windows.

## Product Purpose

Unforgettable is a premium, lightweight native file manager. It makes browsing, finding and managing local files feel immediate and effortless. Success means the app opens fast, stays out of the way at idle, ships no fake states, and is trustworthy with user files.

## Positioning

Explorer-class file management rebuilt as a small native application: instant custom-rendered navigation, a restrained Manrope-based visual system, explicit resource budgets, and no mandatory indexing or background services. The product is defined by restraint: everything in its place, nothing in the user's way.

## Operating Context

Daily file work on local Windows drives: browsing folders, navigating by breadcrumbs and keyboard, opening files, selecting and comparing items, searching a folder tree or open ZIP archive by name or optional text content, keeping several folders open in tabs, working across several independent windows, browsing inside ZIP archives including archives nested inside other archives, extracting selected entries, the current archive folder or whole archives, compressing selected items into a new ZIP archive including selections already inside an archive, creating folders and text files inside archives, renaming, deleting from, pasting into or editing archived and nested-archived folders, and dragging files into or out of an archive. The prototype is tested on Windows with real filesystem data only. Content indexing and drive-wide search are later phases.

## Capabilities and Constraints

Prototype scope: native window, Direct2D/DirectWrite rendering, embedded Manrope, dark and light themes with system theme detection, English and Spanish interface with system-language detection and an in-app language switch, asynchronous directory enumeration, details view with lazy background thumbnails including images inside ZIP archives, recursive filename search under the current folder or open archive with an optional text-content mode, sorting, sidebar with known folders including OneDrive, favorites, local or mapped network drives and discovered network servers, breadcrumbs, path editing, keyboard navigation, marquee selection, Quick Look previews for text, images, folders and shell thumbnails with recursive folder summaries, content-search hits revealed at their matching line and wheel zoom, pan and reset for images, navigation history, tabbed folders with independent history, selection and scroll state, session tab restoration, multiple independent windows, split view with two independent panes, status bar, live process RAM/CPU readings and persisted settings including per-folder column widths. File management through the Windows shell on background STA threads: copy, cut, paste, inline rename, Explorer-style batch rename with in-app undo and redo, Recycle Bin and permanent delete, ZIP browsing including nested archives, extraction, compression of a selection into a new ZIP in a real folder or inside an archive, paste, new folder and new text file inside archives, rename and delete with a verified ZIP rewrite at any nesting depth, opening archived files through their default application with automatic write-back of saved changes, new folder, new text file, shortcuts, open with, clipboard interoperability with Explorer, and OLE drag and drop between Unforgettable and other shell applications, including extracting dragged archive entries to a temporary folder and copying dropped files into an open archive. Distribution is a portable ZIP and a per-user Inno Setup installer; both are produced by CI with Authenticode signing from a certificate thumbprint or PFX plus RFC 3161 timestamps and verification, and neither requires elevation. The appearance menu links to the signed releases page; there is no silent self-updater.

Design and engineering constraints: no fabricated file data, no unimplemented visible actions, no UI-thread filesystem work, no telemetry, no privilege elevation, safe path handling. License selection is deliberately pending before public release.

## Brand Commitments

Product name: Unforgettable. Developer: iyesska. Slogan: "Everything in its place. Nothing in your way." Official typeface: Manrope (embedded with its OFL license). Minimalist premium direction; restrained colour, precise spacing, consistent iconography.

## Evidence on Hand

The product specification provided by iyesska. Real Windows filesystem data. Manrope font files under `assets/fonts/` with the SIL Open Font License. Application icon under `assets/icons/`. No testimonials, benchmarks or screenshots may be invented.

## Product Principles

1. Trust is the feature: never risk or silently alter user data.
2. Speed is felt: the UI answers before the filesystem does.
3. Restraint over decoration: every surface earns its place.
4. Native to Windows, not a web page in a frame.
5. Honest engineering: measured claims, explicit limitations, no mockups.

## Accessibility & Inclusion

Keyboard operation is required for core navigation and file selection. High-DPI, system theme and Windows high-contrast support are required. High-contrast mode maps every surface, text, accent and selection token to the current system colors. A window-hosted UI Automation provider exposes the title-bar buttons, tabs, toolbar, address suggestions and filter editors, sidebar places, both file panes as a data grid with every row, Quick Look, open menus and the status line as a live tree with Invoke, Selection, SelectionItem, Value, Scroll, ScrollItem, Toggle, Grid and GridItem patterns, live-region announcements, and column headers with their position in the header row, so screen readers and automation clients can enumerate, select, activate, scroll, toggle and navigate without the mouse. File-row element identity includes a hash of the entry name, so a stale element cannot act on a different file after the folder changes.
