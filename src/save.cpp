#include "save.hpp"

// Deliberately does NOT include game.hpp — saveWrite/saveRead only ever see
// a SaveState snapshot (see save.hpp), which keeps this module testable and
// free of include cycles. Game::writeNewSlot()/loadSlot() do the copying.
// The slot store below is likewise files-only: directory scans, name keys
// and PNG bookkeeping — no SFML render types, no window, no Game state.

#include <cmath>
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
    if (version <= 7) return static_cast<int>(ItemType::Torch);   // task 4: gate frozen
    if (version <= 8) return static_cast<int>(ItemType::Poultice); // content batch
    if (version <= 9) {
        return static_cast<int>(ItemType::Antiseptic); // content batch 2 (v9)
    }
    if (version <= 16) {
        return static_cast<int>(ItemType::Antiseptic); // v10..16 predate the trap
    }
    if (version <= 17) {
        return static_cast<int>(ItemType::BearTrap); // v17 raised the gate for 18
    }
    if (version <= 18) {
        return static_cast<int>(ItemType::Campfire); // v18 raised the gate for 19
    }
    if (version <= 19) {
        return static_cast<int>(ItemType::Molotov); // v19 raised the gate for 20
    }
    if (version <= 21) {
        return static_cast<int>(ItemType::Rattle); // v21 raised it for 22
    }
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
        << s.survival.safeTimer << ' ' << s.survival.dehydrateTimer << ' '
        << s.survival.bleedStacks << ' ' << s.survival.bleedTimer << '\n';

    out << "inv " << s.inv.selected << '\n';
    // v5: slot gains durability (weapons' whole state; 0 for everything
    // else, which the reader verifies — a non-zero dur on a non-weapon is
    // corrupt, not tolerated).
    // v11: the whole bag (hotbar + backpack). v≤10 files carry 9 lines and
    // the reader stops after nine for them, so an old save still loads.
    for (int i = 0; i < INV_SLOTS; ++i)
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
            << g.y << ' ' << g.durability << '\n';

    // v10: chests — position plus the items still inside. Written before
    // `enemy` so the reader's order stays a stable prefix: v≤9 files simply
    // stop after the ground list (their reader never looks for this line,
    // and the apply bridge regenerates containers deterministically).
    out << "chests " << s.chests.size() << '\n';
    for (const Chest& c : s.chests) {
        int used = 0;
        for (const ItemStack& st : c.slots)
            if (st.count > 0)
                ++used;
        out << "chest " << c.x << ' ' << c.y << ' ' << used << '\n';
        for (int i = 0; i < CHEST_SLOTS; ++i) {
            const ItemStack& st = c.slots[static_cast<std::size_t>(i)];
            if (st.count <= 0)
                continue;
            out << "cs " << i << ' ' << static_cast<int>(st.type) << ' '
                << st.count << ' ' << st.durability << '\n';
        }
    }

    // cleared <n> <id...>  (v13) — looted building interiors.
    out << "cleared " << s.clearedBuildings.size();
    for (int id : s.clearedBuildings)
        out << ' ' << id;
    out << '\n';

    // v21: the PARTIALLY looted interiors — the shelf you have left, chest
    // by chest. The cleared list above only covers buildings taken to zero,
    // so without these a save made in the middle of a room came back FULL
    // (the lazy generator saw chests.empty() && !cleared and rebuilt it):
    // take one shelf, save, reload, the shelf refilled — loot straight out
    // of the save file. Written as its own block after `cleared` so the
    // v13 line keeps its shape byte-for-byte (an old reader stops at the
    // block it knows; a v21 reader gates this on version).
    out << "bint " << s.interiorBuildings.size() << '\n';
    for (const SaveState::Interior& group : s.interiorBuildings) {
        out << "bch " << group.id << ' ' << group.chests.size() << '\n';
        for (const Chest& c : group.chests) {
            int used = 0;
            for (const ItemStack& st : c.slots)
                if (st.count > 0)
                    ++used;
            out << "bchest " << c.x << ' ' << c.y << ' ' << used << '\n';
            for (int i = 0; i < CHEST_SLOTS; ++i) {
                const ItemStack& st = c.slots[static_cast<std::size_t>(i)];
                if (st.count <= 0)
                    continue;
                out << "bs " << i << ' ' << static_cast<int>(st.type) << ' '
                    << st.count << ' ' << st.durability << '\n';
            }
        }
    }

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
    s.version = version; // remembered for version-gated apply steps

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

    // survival <health> <hLv> <hSat> <hExh> <tLv> <tSat> <tExh> <regen> <starve> <safe> [dehydrate] [bleedStacks bleedTimer]
    // v15 appends the dehydration accumulator; v≤14 files end at <safe>.
    // v16 appends the bleeding pair; v15 files end at <dehydrate>. Each older
    // shape loads with the fields it predates at Survival's defaults, which is
    // exactly "no wound / a fresh drain cycle".
    bool survivalParsed = false;
    if (version >= 16) {
        survivalParsed =
            next() && parseLine(line, "survival",
                                s.survival.health,
                                s.survival.hunger.level,
                                s.survival.hunger.saturation,
                                s.survival.hunger.exhaustion,
                                s.survival.thirst.level,
                                s.survival.thirst.saturation,
                                s.survival.thirst.exhaustion,
                                s.survival.regenTimer,
                                s.survival.starveTimer,
                                s.survival.safeTimer,
                                s.survival.dehydrateTimer,
                                s.survival.bleedStacks,
                                s.survival.bleedTimer);
    } else if (version >= 15) {
        survivalParsed =
            next() && parseLine(line, "survival",
                                s.survival.health,
                                s.survival.hunger.level,
                                s.survival.hunger.saturation,
                                s.survival.hunger.exhaustion,
                                s.survival.thirst.level,
                                s.survival.thirst.saturation,
                                s.survival.thirst.exhaustion,
                                s.survival.regenTimer,
                                s.survival.starveTimer,
                                s.survival.safeTimer,
                                s.survival.dehydrateTimer);
    } else {
        survivalParsed =
            next() && parseLine(line, "survival",
                                s.survival.health,
                                s.survival.hunger.level,
                                s.survival.hunger.saturation,
                                s.survival.hunger.exhaustion,
                                s.survival.thirst.level,
                                s.survival.thirst.saturation,
                                s.survival.thirst.exhaustion,
                                s.survival.regenTimer,
                                s.survival.starveTimer,
                                s.survival.safeTimer);
    }
    if (!survivalParsed)
        return false;
    if (!allFinite(s.survival.health,
                   s.survival.hunger.level, s.survival.hunger.saturation,
                   s.survival.hunger.exhaustion,
                   s.survival.thirst.level, s.survival.thirst.saturation,
                   s.survival.thirst.exhaustion,
                   s.survival.regenTimer, s.survival.starveTimer,
                   s.survival.safeTimer, s.survival.dehydrateTimer,
                   s.survival.bleedTimer))
        return false;
    if (!inRange(s.survival.bleedStacks, 0, MC_BLEED_MAX_STACKS) ||
        s.survival.bleedTimer < 0.f)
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
    // 9 slots on v≤10 (hotbar only), 36 from v11 (backpack included). The
    // rest of the bag stays default-empty for old files, which is exactly
    // what those builds had.
    // One validator for every (type,count,dur) triple on disk: inventory slots
    // AND chest slots. Two copies of these rules would eventually disagree,
    // and the weapon/lifetime cases are exactly where a wrong answer is
    // dangerous (a torch that reads as already burnt out, a bat with 0 life).
    const auto validStack = [version](int type, int count, int dur) {
        if (!inRange(type, 0, maxTypeFor(version)) ||
            !inRange(count, 0, STACK_MAX))
            return false;
        const ItemDef& d = itemDef(static_cast<ItemType>(type));
        if (d.category == ItemCategory::Weapon) {
            // Weapons are one-count stacks with a live lifetime.
            if (count > 0 && (count != 1 || !inRange(dur, 1, d.durability)))
                return false;
            if (count == 0 && dur != 0)
                return false;
            return true;
        }
        if (version >= 7 && d.durability > 0) {
            // Lifetime item (the torch): fuel IS the stack's meaning.
            if (count > 0 && !inRange(dur, 1, d.durability))
                return false;
            if (count == 0 && dur != 0)
                return false;
            return true;
        }
        // Everything else: dur must stay 0 (pre-v7 torches included).
        return dur == 0;
    };

    const int slotCount = (version >= 11) ? INV_SLOTS : HOTBAR_SLOTS;
    for (int i = 0; i < slotCount; ++i) {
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
        if (!validStack(type, count, dur))
            return false;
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
        int type = 0, dur = 0;
        float x = 0.f, y = 0.f;
        if (!next() ||
            (version >= 14
                 ? !parseLine(line, "gitem", type, x, y, dur)
                 : !parseLine(line, "gitem", type, x, y)))
            return false;
        // Same world gate as player/erec: consistent "reject, don't
        // reinterpret" for every coordinate in the file (no int-cast here,
        // but loot placed outside the world would teleport and pickup-index
        // math would churn on it — inWorld() documents the single rule).
        if (!inRange(type, 0, maxTypeFor(version)) || !allFinite(x, y) ||
            !inWorld(x) || !inWorld(y))
            return false;
        const ItemDef& d = itemDef(static_cast<ItemType>(type));
        if (d.durability > 0) {
            if (version >= 14) {
                if (!inRange(dur, 1, d.durability))
                    return false;
            } else {
                dur = d.durability;
            }
        } else if (type == static_cast<int>(ItemType::Molotov)) {
            // A burning patch (v19): its ItemDef carries NO durability —
            // an unthrown bottle never rests on the floor — but the ground
            // row's `dur` IS the patch's remaining fuel, exactly like the
            // torch's. Fuel in [1, MOLOTOV_START_DUR] or reject; 0 can only
            // be a burned-out patch, and those are erased, never written.
            if (!inRange(dur, 1, MOLOTOV_START_DUR))
                return false;
        } else if (dur != 0) {
            return false;
        }
        s.groundItems.push_back({static_cast<ItemType>(type), x, y, dur});
    }

    // ── chests (v10+) ───────────────────────────────────────────────────
    // Two shapes, because the container model changed:
    //   v10..v11 — `chest <x> <y> <n> <type...>`: n bare types, one item each.
    //   v12+     — `chest <x> <y> <used>` then `used` rows of
    //              `cs <slot> <type> <count> <dur>`: real stacks, so a
    //              64-stack occupies one cell instead of sixty-four.
    // A v≤9 file has no block at all and the apply bridge regenerates.
    if (version >= 10) {
        int cCount = 0;
        if (!next() || !parseLine(line, "chests", cCount) ||
            !inRange(cCount, 0, MAX_COUNT))
            return false;
        s.chests.clear();
        s.chests.reserve(static_cast<std::size_t>(cCount));
        for (int i = 0; i < cCount; ++i) {
            if (!next())
                return false;
            std::istringstream is(line);
            std::string w;
            int n = 0;
            float x = 0.f, y = 0.f;
            if (!(is >> w) || w != "chest" || !(is >> x >> y >> n) ||
                !inRange(n, 0, CHEST_SLOTS) || !allFinite(x, y) ||
                !inWorld(x) || !inWorld(y))
                return false;
            Chest c;
            c.x = x;
            c.y = y;
            if (version >= 12) {
                for (int k = 0; k < n; ++k) {
                    int idx = -1, type = 0, count = 0, dur = 0;
                    if (!next() || !parseLine(line, "cs", idx, type, count, dur))
                        return false;
                    if (!inRange(idx, 0, CHEST_SLOTS - 1) ||
                        !validStack(type, count, dur))
                        return false;
                    if (c.slots[static_cast<std::size_t>(idx)].count != 0)
                        return false; // duplicate cell
                    c.slots[static_cast<std::size_t>(idx)] = {
                        static_cast<ItemType>(type), count, dur};
                }
            } else {
                // v10/v11: the rest of the line is n bare type values.
                for (int k = 0; k < n; ++k) {
                    int type = 0;
                    if (!(is >> type) ||
                        !inRange(type, 0, maxTypeFor(version)))
                        return false;
                    c.slots[static_cast<std::size_t>(k)] = {
                        static_cast<ItemType>(type), 1,
                        itemDef(static_cast<ItemType>(type)).durability};
                }
                is >> std::ws;
                if (!is.eof())
                    return false; // trailing junk
            }
            s.chests.push_back(std::move(c));
        }
    }

    // cleared <n> <id...>  (v13) — which building interiors are already
    // looted. The structures themselves are regenerated deterministically.
    if (version >= 13) {
        if (!next())
            return false;
        std::istringstream is(line);
        std::string w;
        int n = 0;
        if (!(is >> w) || w != "cleared" || !(is >> n) ||
            !inRange(n, 0, 4096))
            return false;
        s.clearedBuildings.clear();
        s.clearedBuildings.reserve(static_cast<std::size_t>(n));
        for (int k = 0; k < n; ++k) {
            int id = -1;
            if (!(is >> id) || !inRange(id, 0, 1 << 20))
                return false;
            s.clearedBuildings.push_back(id);
        }
        is >> std::ws;
        if (!is.eof())
            return false;
    }

    // v21: the PARTIALLY looted interiors (`bint <m>` then m groups of
    // `bch <id> <chests>` + `bchest <x> <y> <used>` + `used` × `bs <slot>
    // <type> <count> <dur>` rows — the world chest shape, prefixed, so the
    // v13 `cleared` line and a v≤20 file without this block both keep
    // parsing unchanged). A v≤20 file has no `bint` line: the reader stops
    // here exactly where an old build did, and the lazy generator builds
    // any interior on first entry — the behaviour those builds shipped.
    if (version >= 21) {
        int m = 0;
        if (!next() || !parseLine(line, "bint", m) || !inRange(m, 0, 64))
            return false;
        s.interiorBuildings.clear();
        s.interiorBuildings.reserve(static_cast<std::size_t>(m));
        for (int g = 0; g < m; ++g) {
            int id = -1, nch = 0;
            if (!next() || !parseLine(line, "bch", id, nch) ||
                !inRange(id, 0, 1 << 20) || !inRange(nch, 0, 64))
                return false;
            SaveState::Interior group;
            group.id = id;
            for (int j = 0; j < nch; ++j) {
                int   used = 0;
                float x = 0.f, y = 0.f;
                if (!next() || !parseLine(line, "bchest", x, y, used) ||
                    !inRange(used, 0, CHEST_SLOTS) || !allFinite(x, y) ||
                    x < 0.f || x >= INTERIOR_PX || y < 0.f || y >= INTERIOR_PX)
                    return false; // interior coords: reject, don't reinterpret
                Chest c;
                c.x = x;
                c.y = y;
                for (int k = 0; k < used; ++k) {
                    int idx = -1, type = 0, count = 0, dur = 0;
                    if (!next() || !parseLine(line, "bs", idx, type, count, dur))
                        return false;
                    if (!inRange(idx, 0, CHEST_SLOTS - 1) ||
                        !validStack(type, count, dur))
                        return false;
                    if (c.slots[static_cast<std::size_t>(idx)].count != 0)
                        return false; // duplicate cell (same rule as `cs`)
                    c.slots[static_cast<std::size_t>(idx)] = {
                        static_cast<ItemType>(type), count, dur};
                }
                group.chests.push_back(std::move(c));
            }
            // The two lists are mutually exclusive by construction (a fully
            // cleared building saves as a NAME, never as an interior group),
            // so an id in both is a corrupt file — reject it here rather than
            // let the apply order decide which one wins.
            for (int cl : s.clearedBuildings)
                if (cl == id)
                    return false;
            for (const SaveState::Interior& seen : s.interiorBuildings)
                if (seen.id == id)
                    return false; // duplicate group
            s.interiorBuildings.push_back(std::move(group));
        }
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
