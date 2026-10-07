#include "save.hpp"

// Deliberately does NOT include game.hpp — saveWrite/saveRead only ever see
// a SaveState snapshot (see save.hpp), which keeps this module testable and
// free of include cycles. Game::writeNewSlot()/loadSlot() do the copying.
// The slot store below is likewise files-only: directory scans, name keys
// and PNG bookkeeping — no SFML render types, no window, no Game state.

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <sstream>
#include <system_error>

namespace {

constexpr const char* MAGIC   = "apoc-save";
constexpr int         MAX_COUNT = 100000; // sanity cap for ground/enemy lists

// Strict "keyword v1 v2 …" line reader: the first token must equal `kw`,
// every listed value must parse, and nothing may be left over on the line
// (trailing junk like "player 1 2 3xyz" is a failed read, not a shrug).
template <class... Ts>
bool parseLine(const std::string& line, const char* kw, Ts&... out) {
    std::istringstream is(line);
    std::string w;
    if (!(is >> w) || w != kw)
        return false;
    if constexpr (sizeof...(Ts) > 0)
        if (!((is >> ... >> out)))
            return false;
    is >> std::ws;
    return is.eof();
}

// Range guards — every enum/bool/index written to disk is re-validated on
// the way back in, so a hand-edited save can't smuggle an out-of-range
// value into Dir/Frame/ItemType.
bool inRange(int v, int lo, int hi) { return v >= lo && v <= hi; }

// Highest ItemType value (inclusive) a `slot`/`gitem` line may carry for the
// format version being read — the value gate, versioned because ItemType is
// append-only but its GROWTH is versioned: v1–3 predate materials (0..3),
// v4 adds Cloth..Alcohol (…7), v5 will add weapons (…10). Frozen enum names,
// not Count-1, so when Count grows again the OLD branch still returns the
// number that version's readers could actually handle.
int maxTypeFor(int version) {
    if (version <= 3) return static_cast<int>(ItemType::Medkit);  // legacy consumables
    if (version <= 4) return static_cast<int>(ItemType::Alcohol);  // step B materials
    if (version <= 5) return static_cast<int>(ItemType::Knife);    // step C weapons
    if (version <= 6) return static_cast<int>(ItemType::Torch);   // step D results
    return static_cast<int>(ItemType::Count) - 1; // next step appends here
}

template <class... Fs>
bool allFinite(const Fs&... v) {
    return (std::isfinite(v) && ...);
}

// in-range for a WORLD coordinate — and therefore inside the table the room
// math indexes. The writer clamps live player positions to [0, WORLD_PX)
// (player.cpp movePlayer) and places loot/enemies inside the world, so every
// honest save passes; only a hand-edited file can fail this. It runs BEFORE
// any float→int room conversion (static_cast<int>(x / ROOM_PX)): a 9e9 parsed
// as "finite" would still be UB at that cast — UB the district() clamp, the
// isWallAt() early-out and every other downstream guard CANNOT prevent,
// because each converts FIRST and clamps after. Reject, don't reinterpret:
// the same contract the item-type value gate uses.
bool inWorld(float v) {
    return std::isfinite(v) && v >= 0.f && v < WORLD_PX;
}

} // namespace

bool saveWrite(const std::filesystem::path& path, const SaveState& s) {
    // Atomic: build the whole file next to the target, then rename over it
    // (same filesystem ⇒ rename is atomic). a slot is only ever complete.
    std::filesystem::path tmp = path;
    tmp += ".tmp";

    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
    if (!out)
        return false;
    // max_digits10 significant digits ⇒ every float round-trips bit-exact.
    out << std::setprecision(std::numeric_limits<float>::max_digits10);

    out << MAGIC << ' ' << SAVE_VERSION << '\n';
    out << "lang " << static_cast<int>(s.lang) << '\n';

    // v2: day/night clock (visual only). `tod` rides the max_digits10
    // precision set above, so it round-trips bit-exact like every float.
    out << "days " << s.days << '\n';
    out << "tod " << s.timeOfDay << '\n';

    // v3: per-night dusk-hint latch — the ONLY bit a load must restore, so
    // continuing at 21:05 can't re-pop the 20:30 toast. Always written
    // (0|1), right after `tod`; readers of v1/v2 never see this line and
    // keep SaveState's default (false = not yet warned).
    out << "warn " << (s.nightWarned ? 1 : 0) << '\n';

    out << "player " << s.playerX << ' ' << s.playerY << ' '
        << s.lastDirC << ' ' << s.lastDirR << ' '
        << s.dir << ' ' << s.frame << ' '
        << s.animTimer << ' ' << (s.stepToggle ? 1 : 0) << '\n';

    out << "survival " << s.survival.health << ' '
        << s.survival.hunger.level << ' ' << s.survival.hunger.saturation << ' '
        << s.survival.hunger.exhaustion << ' '
        << s.survival.thirst.level << ' ' << s.survival.thirst.saturation << ' '
        << s.survival.thirst.exhaustion << ' '
        << s.survival.regenTimer << ' ' << s.survival.starveTimer << ' '
        << s.survival.safeTimer << '\n';

    out << "inv " << s.inv.selected << '\n';
    // v5: slot gains durability (weapons' whole state; 0 for everything
    // else, which the reader verifies — a non-zero dur on a non-weapon is
    // corrupt, not tolerated).
    for (int i = 0; i < HOTBAR_SLOTS; ++i)
        out << "slot " << i << ' '
            << static_cast<int>(s.inv.slots[i].type) << ' '
            << s.inv.slots[i].count << ' '
            << s.inv.slots[i].durability << '\n';

    out << "combat " << s.attackCd << ' ' << s.attackFlash << ' '
        << s.hurtFlash << ' ' << s.pickupTimer << ' ' << s.toastTimer << ' '
        << s.bannerTimer << ' ' << s.lastBlockR << ' ' << s.lastBlockC << ' '
        << s.hudAlpha << '\n';

    // Value = rest of the line (may be empty; may be UTF-8).
    out << "toast " << s.toast << '\n';

    out << "ground " << s.groundItems.size() << '\n';
    for (const GroundItem& g : s.groundItems)
        out << "gitem " << static_cast<int>(g.type) << ' ' << g.x << ' '
            << g.y << '\n';

    out << "enemy " << s.enemies.size() << '\n';
    for (const Enemy& e : s.enemies)
        out << "erec " << e.id << ' ' << e.x << ' ' << e.y << ' ' << e.hp << ' '
            << (e.alive ? 1 : 0) << ' '
            << static_cast<int>(e.dir) << ' ' << static_cast<int>(e.frame) << ' '
            << e.animTimer << ' ' << (e.stepToggle ? 1 : 0) << ' '
            << (e.moving ? 1 : 0) << ' '
            << e.attackCd << ' ' << e.hitFlash << ' ' << e.wanderTimer << ' '
            << e.wanderC << ' ' << e.wanderR << ' ' << e.rng << '\n';

    out << "end\n";

    out.flush();
    const bool ok = static_cast<bool>(out);
    out.close();
    if (!ok) {
        std::error_code ec;
        std::filesystem::remove(tmp, ec);
        return false;
    }

    std::error_code ec;
    std::filesystem::rename(tmp, path, ec); // atomic replace
    if (ec) {
        std::filesystem::remove(tmp, ec);
        return false;
    }
    return true;
}

bool saveRead(const std::filesystem::path& path, SaveState& out) {
    std::ifstream in(path, std::ios::binary);
    if (!in)
        return false; // no file (or unreadable) → caller stays put

    // Parsed into a scratch snapshot; `out` is only touched after EVERY
    // line has validated, so a failed load leaves the Game untouched.
    SaveState s;
    std::string line;
    auto next = [&] { return static_cast<bool>(std::getline(in, line)); };

    // apoc-save <version> — 1 = legacy (no day/night lines), 2 = +day/night
    // clock, 3 = +per-night `warn` latch. Every version 1..SAVE_VERSION
    // parses; lines added after a file's version take SaveState defaults
    // below (the free-upgrade path).
    int version = 0;
    if (!next() || !parseLine(line, MAGIC, version))
        return false;
    if (version < 1 || version > SAVE_VERSION)
        return false;

    // lang <0|1>
    int lang = 0;
    if (!next() || !parseLine(line, "lang", lang) || !inRange(lang, 0, 1))
        return false;
    s.lang = static_cast<Lang>(lang);

    // v2 adds the day/night clock right after `lang`. A v1 file has no such
    // lines — SaveState's defaults (days=1, timeOfDay=0) stand in, so the
    // legacy load succeeds and the next save upgrades it to the current
    // version. v3 repeats the pattern for `warn`: only a v3 file carries
    // it, v1/v2 keep nightWarned=false (never warned yet — see save.hpp).
    if (version >= 2) {
        if (!next() || !parseLine(line, "days", s.days) || s.days < 1)
            return false;
        if (!next() || !parseLine(line, "tod", s.timeOfDay) ||
            !allFinite(s.timeOfDay) || s.timeOfDay < 0.f || s.timeOfDay > 1.f)
            return false;
    }
    if (version >= 3) {
        int warn = 0;
        if (!next() || !parseLine(line, "warn", warn) || !inRange(warn, 0, 1))
            return false;
        s.nightWarned = warn != 0;
    }

    // player <x> <y> <lastDirC> <lastDirR> <dir> <frame> <animTimer> <stepToggle>
    int lastDirC = 0, lastDirR = 0, pDir = 0, pFrame = 0, pStep = 0;
    if (!next() || !parseLine(line, "player",
                              s.playerX, s.playerY,
                              lastDirC, lastDirR, pDir, pFrame,
                              s.animTimer, pStep))
        return false;
    if (!inRange(pDir, 0, 3) || !inRange(pFrame, 0, 2) || !inRange(pStep, 0, 1) ||
        !allFinite(s.playerX, s.playerY, s.animTimer) ||
        !inWorld(s.playerX) || !inWorld(s.playerY)) // before any room cast
        return false;
    s.lastDirC = lastDirC;
    s.lastDirR = lastDirR;
    s.dir = pDir;
    s.frame = pFrame;
    s.stepToggle = pStep != 0;

    // survival <health> <hLv> <hSat> <hExh> <tLv> <tSat> <tExh> <regen> <starve> <safe>
    if (!next() || !parseLine(line, "survival",
                              s.survival.health,
                              s.survival.hunger.level,
                              s.survival.hunger.saturation,
                              s.survival.hunger.exhaustion,
                              s.survival.thirst.level,
                              s.survival.thirst.saturation,
                              s.survival.thirst.exhaustion,
                              s.survival.regenTimer,
                              s.survival.starveTimer,
                              s.survival.safeTimer))
        return false;
    if (!allFinite(s.survival.health,
                   s.survival.hunger.level, s.survival.hunger.saturation,
                   s.survival.hunger.exhaustion,
                   s.survival.thirst.level, s.survival.thirst.saturation,
                   s.survival.thirst.exhaustion,
                   s.survival.regenTimer, s.survival.starveTimer,
                   s.survival.safeTimer))
        return false;

    // inv <selected>
    if (!next() || !parseLine(line, "inv", s.inv.selected))
        return false;
    if (!inRange(s.inv.selected, 0, HOTBAR_SLOTS - 1))
        return false;

    // slot <i> <type> <count> [dur]  (×9, i = 0..8 in order)
    // v5 adds `dur`; v≤4 files stop after count (dur defaults 0 — see the
    // value gate: their type bound (≤7) predates weapons, so no v≤4 file
    // can legally name one and 0 is the only honest default).
    for (int i = 0; i < HOTBAR_SLOTS; ++i) {
        int idx = -1, type = 0, count = 0, dur = 0;
        if (version >= 5) {
            if (!next() || !parseLine(line, "slot", idx, type, count, dur))
                return false;
        } else if (!next() || !parseLine(line, "slot", idx, type, count)) {
            return false;
        }
        if (idx != i || !inRange(type, 0, maxTypeFor(version)) ||
            !inRange(count, 0, STACK_MAX))
            return false;
        const ItemDef& d = itemDef(static_cast<ItemType>(type));
        if (d.category == ItemCategory::Weapon) {
            // A weapon is a one-count stack with a live lifetime: 1..max.
            // count==0 would be an empty slot (dur must be 0 too).
            if (count > 0 && (count != 1 || !inRange(dur, 1, d.durability)))
                return false;
            if (count == 0 && dur != 0)
                return false;
        } else if (dur != 0) {
            return false; // durability on a non-weapon = corruption
        }
        s.inv.slots[i] = {static_cast<ItemType>(type), count, dur};
    }

    // combat <attackCd> <attackFlash> <hurtFlash> <pickupTimer> <toastTimer>
    //        <banner> <lastR> <lastC> <hudAlpha>
    if (!next() || !parseLine(line, "combat",
                              s.attackCd, s.attackFlash, s.hurtFlash,
                              s.pickupTimer, s.toastTimer, s.bannerTimer,
                              s.lastBlockR, s.lastBlockC, s.hudAlpha))
        return false;
    if (!allFinite(s.attackCd, s.attackFlash, s.hurtFlash, s.toastTimer,
                   s.bannerTimer, s.hudAlpha))
        return false;

    // toast <rest of line> — value is everything after "toast "; an empty
    // value arrives as a bare "toast" or a trailing "toast ".
    if (!next())
        return false;
    if (line.compare(0, 6, "toast ") == 0)
        s.toast = line.substr(6);
    else if (line == "toast")
        s.toast.clear();
    else
        return false;

    // ground <count>
    int gCount = 0;
    if (!next() || !parseLine(line, "ground", gCount) ||
        !inRange(gCount, 0, MAX_COUNT))
        return false;
    s.groundItems.clear();
    s.groundItems.reserve(static_cast<std::size_t>(gCount));
    for (int i = 0; i < gCount; ++i) {
        int type = 0;
        float x = 0.f, y = 0.f;
        if (!next() || !parseLine(line, "gitem", type, x, y))
            return false;
        // Same world gate as player/erec: consistent "reject, don't
        // reinterpret" for every coordinate in the file (no int-cast here,
        // but loot placed outside the world would teleport and pickup-index
        // math would churn on it — inWorld() documents the single rule).
        if (!inRange(type, 0, maxTypeFor(version)) || !allFinite(x, y) ||
            !inWorld(x) || !inWorld(y))
            return false;
        s.groundItems.push_back({static_cast<ItemType>(type), x, y});
    }

    // enemy <count>
    int eCount = 0;
    if (!next() || !parseLine(line, "enemy", eCount) ||
        !inRange(eCount, 0, MAX_COUNT))
        return false;
    s.enemies.clear();
    s.enemies.reserve(static_cast<std::size_t>(eCount));
    for (int i = 0; i < eCount; ++i) {
        Enemy e; // every field below is overwritten from the line
        unsigned id = 0, rng = 0;
        int alive = 0, eDir = 0, eFrame = 0, step = 0, moving = 0;
        if (!next() || !parseLine(line, "erec",
                                  id, e.x, e.y, e.hp, alive, eDir, eFrame,
                                  e.animTimer, step, moving,
                                  e.attackCd, e.hitFlash, e.wanderTimer,
                                  e.wanderC, e.wanderR, rng))
            return false;
        if (!inRange(alive, 0, 1) || !inRange(eDir, 0, 3) ||
            !inRange(eFrame, 0, 2) || !inRange(step, 0, 1) ||
            !inRange(moving, 0, 1))
            return false;
        if (!allFinite(e.x, e.y, e.hp, e.animTimer, e.attackCd, e.hitFlash,
                       e.wanderTimer) ||
            !inWorld(e.x) || !inWorld(e.y)) // before any room cast
            return false;
        e.id = id;
        e.alive = alive != 0;
        e.dir = static_cast<Dir>(eDir);
        e.frame = static_cast<Frame>(eFrame);
        e.stepToggle = step != 0;
        e.moving = moving != 0;
        e.rng = rng;
        s.enemies.push_back(e);
    }

    // end — anything after this line is trailing garbage and is ignored.
    if (!next() || !parseLine(line, "end"))
        return false;

    out = std::move(s);
    return true;
}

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
        m.slotPath = f.apoc.string();
        std::error_code ec;
        if (std::filesystem::exists(f.png(), ec))
            m.pngPath = f.png().string(); // else: "" → UI shows a placeholder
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
    std::filesystem::remove(legacyFile.string() + ".tmp", ec); // stale half-write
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
