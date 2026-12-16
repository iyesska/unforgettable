## Summary

<!-- What does this PR change and why? -->

## How to test

- [ ] `powershell -ExecutionPolicy Bypass -File scripts\build.ps1 -Configuration Release -Test`
- [ ] Manual UI check (describe): 

## Checklist

- [ ] No fabricated file data / no non-functional UI
- [ ] Filesystem work stays off the UI thread
- [ ] UI changes follow `.opencode/skills/unforgettable-design/SKILL.md`
- [ ] User-visible strings use `core::tr` (and translations updated if needed)
- [ ] Screenshots/GIF included for visible UI changes (if applicable)
