// SPDX-License-Identifier: AGPL-3.0-only
#include "ObsInstall.h"
#include <chrono>
#include <cstdio>
#include <fstream>

#define CHECK(x)                                                                                             \
    do {                                                                                                     \
        if (!(x)) {                                                                                          \
            std::fprintf(stderr, "line %d: %s\n", __LINE__, #x);                                             \
            return 1;                                                                                        \
        }                                                                                                    \
    } while (false)
namespace fs = std::filesystem;
using namespace kotoa;
int wmain(int argc, wchar_t** argv) {
    CHECK(argc == 2);
    const fs::path package(argv[1]);
    // Only read the OBS major version. All writes are below the test build.
    std::printf("Detected OBS major %u. Using private staging directories.\n", obsMajorVersion());
    const auto base = package / L"plugin check" /
                      std::to_wstring(std::chrono::steady_clock::now().time_since_epoch().count());
    CHECK(!fs::exists(base));
    CHECK(copyObsPlugin(package, base, 31) == ObsInstall::unsupported);
    CHECK(copyObsPlugin(base, base, 32) == ObsInstall::incomplete);
    CHECK(!fs::exists(base));
    const auto source = package / L"obs" / L"kotoa-audio" / L"bin" / L"64bit" / L"kotoa-audio.dll";
    for (const auto major : {32u, 33u}) {
        const auto root = base / (L"临时目录 " + std::to_wstring(major));
        const auto target = root / L"kotoa-audio";
        const auto dll = (major == 32 ? target / L"bin" / L"64bit" : target) / L"kotoa-audio.dll";
        CHECK(copyObsPlugin(package, root, major) == ObsInstall::installed);
        CHECK(fs::file_size(dll) == fs::file_size(source));
        CHECK(fs::file_size(target / L"data" / L"README.md") > 100);
        CHECK(fs::exists(target / L"bin") == (major == 32));
        std::ofstream(dll, std::ios::binary | std::ios::trunc) << "kept";
        CHECK(copyObsPlugin(package, root, major) == ObsInstall::exists);
        CHECK(fs::file_size(dll) == 4);
        fs::remove(dll);
        fs::remove(target / L"data" / L"README.md");
        fs::remove(target / L"data");
        fs::remove(target / L"bin" / L"64bit");
        fs::remove(target / L"bin");
        fs::remove(target);
        fs::remove(root);
    }
    CHECK(fs::remove(base));
    std::puts("OBS 32/33 install layouts and overwrite protection passed");
}
