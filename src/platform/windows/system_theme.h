#pragma once

namespace uf::platform {

/// Reads the user's Windows app theme preference. Defaults to light when the
/// value is missing, matching a fresh Windows installation.
bool system_uses_light_theme();

} // namespace uf::platform
