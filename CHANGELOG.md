# Changelog

All notable changes to Unforgettable are documented here.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project follows [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]

### Changed
- Documentation and repository maintenance cleanup (README formatting fixes, badges, community/issue templates).
- Packaging/signing status documented clearly (unsigned packages may trigger SmartScreen until a certificate is configured).

## [0.2.0] - 2026-12-16

First public release.

### Added
- Native Win32/Direct2D/DirectWrite file manager (no Electron/Chromium runtime).
- Details view with sorting, lazy thumbnails, and responsive background enumeration.
- Navigation history, breadcrumbs, editable path bar with suggestions, tabs, split view, and multiple windows.
- File operations through Windows shell APIs: copy/cut/paste, rename, batch rename, Recycle Bin/permanent delete, copy/move to folder.
- ZIP archive browsing (including nested archives), extraction/compression, and in-archive file operations.
- Quick Look previews (text, images with zoom/pan, folders, ZIP contents).
- Drag and drop with Explorer/other shell apps.
- Sidebar places/favorites/drives/network locations.
- English and Spanish UI, light/dark/system themes, Windows high-contrast support.
- Keyboard-first workflow and UI Automation accessibility tree.
- Portable and installer packaging scripts; GitHub Actions Windows CI.

[Unreleased]: https://github.com/iyesska/unforgettable/compare/v0.2.0...HEAD
[0.2.0]: https://github.com/iyesska/unforgettable/releases/tag/v0.2.0
