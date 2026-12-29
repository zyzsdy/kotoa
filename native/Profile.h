// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "Common.h"

namespace kotoa {
class Profile {
  public:
    explicit Profile(File base);
    const File base;
    File current;
    bool fallback = false;
    File selected;
    enum class Choice { invalid, same, migrate, existing };
    Choice choose(const File& folder);
    bool activate(const Value& exported, Choice expected);
    File importFile() const { return current.getChildFile("import.json"); }

  private:
    File pointer() const { return base.getChildFile("profile.json"); }
};
} // namespace kotoa
