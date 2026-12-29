// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include <string>

namespace kotoa {
struct Release {
    std::string status, tag;
};
Release parseRelease(unsigned status, std::string location, const std::string& current);
Release checkRelease();
} // namespace kotoa
