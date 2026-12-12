# Project rules

Unforgettable is a native C++23 file manager: Win32, Direct2D, DirectWrite, WIC and
CMake/Ninja. No Electron, Chromium or JavaScript runtime, and no fabricated data or
controls that do nothing.

## UI work

Before changing any pixel, load the `unforgettable-design` skill at
`.opencode/skills/unforgettable-design/SKILL.md`. It is the authority for colors,
typography, spacing, components, states, motion, localization and accessibility in
this repository, and it overrides generic design skills.

Colors come from `src/ui/theme`, shared metrics from `src/ui/ui_geometry.h`, icons
from `src/ui/rendering/icons.*`, and user-visible strings from `core::tr`.

## Verification

Build with `powershell -ExecutionPolicy Bypass -File scripts\build.ps1 -Configuration Release -Test`.
Stop `Unforgettable.exe` before rebuilding Release. Run the UI suite when
interaction changes, and keep the working tree clean after committing.
