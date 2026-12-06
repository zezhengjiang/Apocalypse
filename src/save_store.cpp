// ── Slot store: filename keys, scans, prune, migration ────────────────────────
// Split OUT of save.cpp VERBATIM (same bodies, same order): the payload
// codec (saveWrite/saveRead + its value gates) and the FILE-NAMED store are
// two contracts, and the split hard-codes their direction — this side calls
// saveWrite()/saveRead() (public, declared in save.hpp) while the codec side
// has no idea the store exists (audited: zero cross-references the other
// way), so neither file can drag the other's helpers in by accident. Files
// only — no SFML render types, no Game state; screenshots are written BY
// Game beside the .apoc this layer hands back.

#include "save.hpp"

#include <algorithm> // std::sort
#include <charconv>  // parseNum: from_chars
#include <cstdio>    // slotKey: snprintf
#include <ctime>     // nextSlotKey: time(nullptr)
#include <fstream>   // migrateLegacy: byte-copy streams
#include <iostream>  // list(): the corrupt-slot removal log
#include <string>
#include <system_error>

// ── Slot store ─────────────────────────────────────────────────────────
// Files only — the layout/semantics contract lives in save.hpp. No SFML
// render types, no Game state: screenshots are written BY Game beside the
// .apoc this layer hands back; here they are just a sibling filename.

namespace {

// "<10-digit epoch>_<6-digit seq>": both fields fixed width, so the FILE
// NAMES sort lexicographically in write order too (10-digit epochs hold
// until year 2286), while the parsed numeric pair is the source of truth.
std::string slotKey(long long epoch, long long seq) {
    char buf[32];
    std::snprintf(buf, sizeof buf, "%010lld_%06lld", epoch, seq);
    return buf;
}

// Strictly-digits parse (from_chars: no sign, no junk, empty = error);
// -1 marks a name that is not a slot key at all.
long long parseNum(const char* b, const char* e) {
    long long v = -1;
    const std::from_chars_result r = std::from_chars(b, e, v);
    if (r.ec != std::errc() || r.ptr != e || v < 0)
        return -1;
    return v;
}

struct SlotFile {
    long long epoch = -1, seq = -1; // -1/-1 = garbage name, not a key
    std::filesystem::path apoc;

    std::filesystem::path png() const {
        std::filesystem::path p = apoc;
        p.replace_extension(".png");
        return p;
    }
    bool keyOk() const { return epoch >= 0 && seq >= 0; }
    bool operator<(const SlotFile& o) const { // ascending = oldest first
        return epoch != o.epoch ? epoch < o.epoch : seq < o.seq;
    }
};

void dropPair(const SlotFile& f) { // one slot's files; errors don't matter
    std::error_code ec;
    std::filesystem::remove(f.apoc, ec);
    std::filesystem::remove(f.png(), ec);
}

// Every *.apoc in `dir`, oldest first (garbage-named ones included — they
// carry -1 keys, so they sort to the front). Missing dir → empty vector.
std::vector<SlotFile> scanSlots(const std::filesystem::path& dir) {
    std::vector<SlotFile> out;
    std::error_code ec;
    std::filesystem::directory_iterator it(dir, ec);
    if (ec)
        return out;
    for (const auto& e : it) {
        if (!e.is_regular_file(ec) || e.path().extension() != ".apoc")
            continue;
        SlotFile f;
        f.apoc = e.path();
        const std::string stem = e.path().stem().string();
        if (const auto us = stem.find('_'); us != std::string::npos) {
            f.epoch = parseNum(stem.data(), stem.data() + us);
            f.seq   = parseNum(stem.data() + us + 1, stem.data() + stem.size());
        }
        out.push_back(std::move(f));
    }
    std::sort(out.begin(), out.end());
    return out;
}

// Next strictly-increasing key: (now, 1) when that lands past the newest
// slot, else the newest slot's epoch with seq+1 — same second, or a wall
// clock stepped backwards. Keys never repeat, so order never inverts.
std::pair<long long, long long> nextSlotKey(const std::filesystem::path& dir) {
    const long long now = static_cast<long long>(std::time(nullptr));
    bool           have = false;
    SlotFile       max{};
    for (const SlotFile& f : scanSlots(dir)) {
        if (f.keyOk() && (!have || max < f)) {
            max  = f;
            have = true;
        }
    }
    if (!have)
        return {now, 1};
    if (now > max.epoch)
        return {now, 1};
    return {max.epoch, max.seq + 1};
}

// After every successful write: drop the OLDEST pairs until the bound
// holds. .apoc AND .png go together; silent by design (eviction is
// routine, not an event — no log spam).
void pruneSlots(const std::filesystem::path& dir) {
    std::vector<SlotFile> slots;
    for (const SlotFile& f : scanSlots(dir))
        if (f.keyOk()) // garbage names aren't slots; list() removes those
            slots.push_back(f);
    while (static_cast<int>(slots.size()) > SAVE_MAX_SLOTS) {
        dropPair(slots.front());
        slots.erase(slots.begin());
    }
}

} // namespace

namespace slots {

std::vector<SaveMeta> list(const std::filesystem::path& dir) {
    std::vector<SaveMeta> out;
    const std::vector<SlotFile> files = scanSlots(dir); // oldest first
    // Walk NEWEST first: output comes out ordered with no re-sort (epoch/seq
    // are a total order), and an over-full store — only possible if a prune
    // was interrupted — truncates at the tail instead of the head.
    for (auto it = files.rbegin(); it != files.rend() &&
                                    static_cast<int>(out.size()) < SAVE_MAX_SLOTS;
         ++it) {
        const SlotFile& f = *it;
        if (!f.keyOk()) {
            // Not even a slot name: unorderable and unloadable — treat as
            // corrupt per the contract (skip + delete + one log line).
            std::cout << "[slots] removed garbage file "
                      << f.apoc.filename().generic_string() << std::endl;
            dropPair(f);
            continue;
        }
        SaveState st;
        if (!saveRead(f.apoc, st)) {
            std::cout << "[slots] removed corrupt slot "
                      << f.apoc.filename().generic_string() << std::endl;
            dropPair(f);
            continue;
        }
        SaveMeta m;
        m.slotPath = f.apoc; // whole path: never narrowed to the OS code page
        std::error_code ec;
        if (std::filesystem::exists(f.png(), ec))
            m.pngPath = f.png(); // else: empty → UI shows a placeholder
        m.epoch     = f.epoch;
        m.day       = st.days;
        m.timeOfDay = st.timeOfDay;
        // Same derivation as districtAtPx() (enemy.cpp): the room the saved
        // position sits in → its 5×5 super-block; district() clamps both
        // ends, so hand-edited coordinates can't escape the table.
        m.district  = districtAtRoom(static_cast<int>(st.playerY / ROOM_PX),
                                     static_cast<int>(st.playerX / ROOM_PX)).tag;
        m.health    = st.survival.health;
        m.hunger    = st.survival.hunger.level;
        out.push_back(std::move(m));
    }
    return out;
}

std::filesystem::path write(const std::filesystem::path& dir,
                            const SaveState& s) {
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    if (ec)
        return {};
    const auto [e, seq] = nextSlotKey(dir);
    std::filesystem::path apoc = dir / (slotKey(e, seq) + ".apoc");
    if (!saveWrite(apoc, s)) // atomic .tmp → rename; payload format unchanged
        return {};
    pruneSlots(dir); // rolling bound applies to EVERY writer (auto/manual/spawn)
    return apoc;
}

std::filesystem::path migrateLegacy(const std::filesystem::path& legacyFile,
                                    const std::filesystem::path& dir) {
    std::error_code ec;
    if (!std::filesystem::exists(legacyFile, ec) || ec)
        return {};
    std::filesystem::create_directories(dir, ec);
    if (ec)
        return {};
    const auto [e, seq] = nextSlotKey(dir);
    std::filesystem::path dest = dir / (slotKey(e, seq) + ".apoc");
    std::filesystem::rename(legacyFile, dest, ec); // same tree ⇒ atomic move
    if (ec) {
        // Cross-device fallback (never true today — both paths sit beside
        // the executable). Keep the slot only if the legacy file really
        // went away, or the next boot would migrate it a second time.
        ec.clear();
        std::filesystem::copy_file(legacyFile, dest,
                                   std::filesystem::copy_options::overwrite_existing,
                                   ec);
        if (ec)
            return {};
        std::filesystem::remove(legacyFile, ec);
        if (ec) {
            std::error_code ec2;
            std::filesystem::remove(dest, ec2);
            return {};
        }
    }
    std::filesystem::path stale = legacyFile;
    stale += ".tmp"; // append on the path, not on a narrowed string
    std::filesystem::remove(stale, ec); // stale half-write
    pruneSlots(dir);
    return dest;
}

bool any(const std::filesystem::path& dir) {
    for (const SlotFile& f : scanSlots(dir))
        if (f.keyOk())
            return true;
    return false; // garbage-named files alone don't make a save
}

void clearAll(const std::filesystem::path& dir) {
    // Collect first — never mutate a directory mid-iteration.
    std::vector<std::filesystem::path> victims;
    std::error_code ec;
    std::filesystem::directory_iterator it(dir, ec);
    if (!ec) {
        for (const auto& e : it) {
            if (!e.is_regular_file(ec))
                continue;
            const auto ext = e.path().extension();
            if (ext == ".apoc" || ext == ".png" || ext == ".tmp")
                victims.push_back(e.path());
        }
    }
    for (const auto& p : victims)
        std::filesystem::remove(p, ec);
    // Drop the directory too when (and only when) it is now empty — the
    // pre-run/pre-test state usually was "no saves/ at all".
    std::filesystem::remove(dir, ec);
}

} // namespace slots
