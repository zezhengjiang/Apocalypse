#include "options.hpp"

#include <fstream>
#include <string>

namespace {

// Clamp a parsed int into range; anything non-finite (the line said "abc")
// falls back to `fallback` — one bad line must not poison the file.
int clampInt(const std::string& v, int lo, int hi, int fallback) {
    std::size_t pos = 0;
    int n = 0;
    try {
        n = std::stoi(v, &pos);
    } catch (...) {
        return fallback;
    }
    if (pos == 0)
        return fallback;
    return n < lo ? lo : (n > hi ? hi : n);
}

} // namespace

Options loadOptions(const std::filesystem::path& file) {
    Options o; // defaults first: every unread field keeps them
    std::ifstream in(file);
    if (!in)
        return o; // no file yet — factory settings, not an error

    std::string key;
    while (in >> key) {
        std::string val;
        in >> val;
        if (val.empty())
            break; // trailing key with no value: stop, keep what we have
        if (key == "master")
            o.master = clampInt(val, 0, 100, o.master);
        else if (key == "sfx")
            o.sfx = clampInt(val, 0, 100, o.sfx);
        else if (key == "amb")
            o.amb = clampInt(val, 0, 100, o.amb);
        else if (key == "lang")
            o.lang = clampInt(val, 0, 1, static_cast<int>(o.lang)) == 0
                         ? Lang::ZH
                         : Lang::EN;
        else if (key == "shake")
            o.shake = clampInt(val, 0, 1, o.shake ? 1 : 0) != 0;
        else if (key == "autopickup")
            o.autoPickup = clampInt(val, 0, 1, o.autoPickup ? 1 : 0) != 0;
        else if (key == "chestmode")
            o.chestMode = clampInt(val, 0, 1, o.chestMode);
        // unknown key → ignored on purpose (forward compatibility: an
        // older build reading a newer file keeps ITS defaults for it)
    }
    return o;
}

bool saveOptions(const std::filesystem::path& file, const Options& o) {
    // Write-through a temp file + rename, the same crash-safe shape the
    // slot store uses: a power cut mid-write must not leave a truncated
    // options file behind (the loader would silently reset everything).
    const std::filesystem::path tmp = file.string() + ".tmp";
    {
        std::ofstream out(tmp, std::ios::trunc);
        if (!out)
            return false;
        out << "apoc-options 1\n"
            << "master " << o.master << "\n"
            << "sfx " << o.sfx << "\n"
            << "amb " << o.amb << "\n"
            << "lang " << (o.lang == Lang::ZH ? 0 : 1) << "\n"
            << "shake " << (o.shake ? 1 : 0) << "\n"
            << "autopickup " << (o.autoPickup ? 1 : 0) << "\n"
            << "chestmode " << o.chestMode << "\n";
        if (!out)
            return false;
    }
    std::error_code ec;
    std::filesystem::rename(tmp, file, ec);
    if (ec) {
        std::filesystem::remove(tmp, ec);
        return false;
    }
    return true;
}
