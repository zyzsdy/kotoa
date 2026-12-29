// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include <filesystem>

namespace kotoa {
enum class ObsInstall { installed, unsupported, incomplete, exists, denied };
unsigned obsMajorVersion();
ObsInstall copyObsPlugin(const std::filesystem::path& package, const std::filesystem::path& plugins,
                         unsigned major) noexcept;
ObsInstall installObsPlugin(const std::filesystem::path& package) noexcept;
const char* obsInstallMessage(ObsInstall result);
} // namespace kotoa
