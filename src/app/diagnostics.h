#pragma once

namespace uf::app {

/// Temporary diagnostics for the ARM64 paint crash. Writes short marker lines to
/// %TEMP%\Unforgettable\trace-<pid>.log so the smoke test can report the last
/// step the application reached before it died. Remove with the SEH barrier
/// once the crash is fixed.
void trace_event(const char* text);
void trace_value(const char* format, long long value);

} // namespace uf::app
