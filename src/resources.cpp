#include "resources.hpp"

#include <vector>

std::filesystem::path findResourceRoot(const char* argv0) {
    namespace fs = std::filesystem;
    std::error_code ec;

    fs::path exeDir;
    if (argv0 && *argv0) {
        fs::path exePath = fs::weakly_canonical(argv0, ec);
        if (!ec) exeDir = exePath.parent_path();
    }
    if (exeDir.empty()) {
        exeDir = fs::current_path(ec);
    }

    std::vector<fs::path> candidates;
    fs::path p = exeDir;
    for (int i = 0; i < 4; ++i) {
        candidates.push_back(p / "models");
        if (!p.has_parent_path()) break;
        p = p.parent_path();
    }
    candidates.push_back(fs::current_path(ec) / "models");
    candidates.push_back(fs::current_path(ec).parent_path() / "models");

    for (const auto& c : candidates) {
        if (fs::exists(c, ec) && fs::is_directory(c, ec))
            return c;
    }
    return exeDir / "models";
}
