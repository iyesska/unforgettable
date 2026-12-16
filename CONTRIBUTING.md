# Contributing

Thanks for your interest in Unforgettable.

## Before you start

- This is a native Windows C++23 app (Win32 + Direct2D/DirectWrite). No Electron/Chromium/JS runtime.
- The project is licensed under the MIT License (see `LICENSE`). By submitting a contribution, you agree that your contribution will be licensed under the same license.
- Please open an issue first for non-trivial changes so the direction is clear.

## Build and test

Requirements:
- Windows 10/11 (x64 or ARM64)
- Visual Studio 2022 Build Tools (Desktop development with C++ / MSVC 19.38+)
- CMake 3.25+ and Ninja (the build script can use the copies bundled with Visual Studio)
- PowerShell 5.1+

Build + run unit tests:

```powershell
powershell -ExecutionPolicy Bypass -File scripts\build.ps1 -Configuration Release -Test
```

Useful variants:

```powershell
# Debug build
powershell -ExecutionPolicy Bypass -File scripts\build.ps1 -Configuration Debug -Test

# ARM64 build (on an ARM64 host)
powershell -ExecutionPolicy Bypass -File scripts\build.ps1 -Configuration Release -Architecture arm64 -Test
```

Run the UI smoke test manually (needs an interactive desktop session):

```powershell
.\build\release\bin\unforgettable-ui-tests.exe .\build\release\bin\Unforgettable.exe
```

## Project rules (important)

- Never fabricate file data or show UI/actions that do nothing.
- Keep filesystem work off the UI thread.
- Use the Windows shell APIs for file operations (copy/move/delete/drag-drop) rather than custom reimplementations.
- For any UI change, follow the project design skill: `.opencode/skills/unforgettable-design/SKILL.md`.
- Colors come from `src/ui/theme`, shared metrics from `src/ui/ui_geometry.h`, icons from `src/ui/rendering/icons.*`, and user-visible strings from `core::tr`.

## Pull requests

- Keep PRs focused and small when possible.
- Include: what changed, why, and how you verified it (commands run + manual UI checks for UI changes).
- Make sure `build.ps1 -Test` passes locally for the relevant architecture.
- Do not commit build outputs (`build/`, `dist/`) or local machine files.

## Reporting bugs

Please use the bug report issue template and include Windows version, CPU architecture (x64/ARM64), app version, exact steps, and expected vs actual behavior.
