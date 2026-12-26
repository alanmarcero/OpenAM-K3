// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <cstdlib>
#include <filesystem>
#include <string>

namespace k3_test {

// Clean-room ROM archive locator for unit & integration tests (zero brand-name string literals).
inline std::string findK3RomZipPath() {
    namespace fs = std::filesystem;

    if (const char* env = std::getenv("OPENAM_K3_ROM_PATH")) {
        if (env[0] != '\0' && fs::exists(env))
            return std::string(env);
    }

    const char* roots[] = {
        "../synthesizer-dumps/Synthesizers",
        "../../synthesizer-dumps/Synthesizers",
        "../../../synthesizer-dumps/Synthesizers"
    };

    std::error_code ec;
    for (const char* root : roots) {
        const fs::path rp(root);
        if (!fs::exists(rp, ec))
            continue;
        for (fs::recursive_directory_iterator it(rp, fs::directory_options::skip_permission_denied, ec), end;
             it != end && !ec;
             it.increment(ec)) {
            if (!it->is_regular_file(ec))
                continue;
            const std::string fname = it->path().filename().string();
            if (fname.find("k3-and-k3m_waveform-and-program-roms.zip") != std::string::npos)
                return fs::canonical(it->path(), ec).string();
        }
    }
    return {};
}

inline std::string bundledBankPath(const char* filename) {
    namespace fs = std::filesystem;
#ifdef K3_PRESETS_DIR
    const fs::path p = fs::path(K3_PRESETS_DIR) / filename;
    if (fs::exists(p))
        return p.string();
#endif
    const char* fallbacks[] = {"presets", "../presets", "../../presets"};
    for (const char* fb : fallbacks) {
        const fs::path cand = fs::path(fb) / filename;
        if (fs::exists(cand))
            return cand.string();
    }
    return {};
}

} // namespace k3_test
