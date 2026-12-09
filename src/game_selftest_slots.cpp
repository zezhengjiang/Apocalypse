// ── APOC_SLOTS_TEST harness (its own file: one harness, one file — this
// battery (migration, prune, round-trip, corrupt, v1/v2 upgrades) is the
// largest one and pushed the shared file past the ~600-line ceiling) ─────
#include "game.hpp"

#include "save.hpp"

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <sstream>

// ── APOC_SLOTS_TEST=1: the rolling SAVE_MAX_SLOTS store ───────────────
// Same env-var pattern (exit 0 = pass), runs BEFORE the window loop.
// Contract points, in order:
//   1. migration — a fabricated legacy save.dat MOVES into saves/ as the
//      first slot, the old file is gone, the payload parses bit-exact;
//   2. rolling prune — 10 writes into an empty store leave EXACTLY 8
//      (SAVE_MAX_SLOTS), newest first, the 2 oldest FILES deleted;
//   3. round-trip — write a known state, loadSlot() restores every field
//      bit-exactly AND leaves the slot itself untouched (load = read);
//   4. corrupt slot — a garbage .apoc (+ junk .png) is skipped AND both
//      files deleted, the 8 good slots stay in place;
//   5. upgrades — hand-stripped v3/v2/v1 versions of the round-trip slot
//      parse under the CURRENT SAVE_VERSION, fields their version predates
//      take SaveState defaults (days/tod/warn), a v3 file that names a
//      v4-only item type is REJECTED by the value gate, and the next write
//      emits the current header; a version from the future is rejected;
//   6. clearAllSaves — store empty, anySaves() false, dir restored.
// Every artifact it creates is removed before returning.
int Game::slotsSelfTest() {
    int fails = 0;
    const auto check = [&fails](bool ok, const char* what) {
        std::printf("[slotstest] %-3s %s\n", ok ? "OK" : "FAIL", what);
        if (!ok) ++fails;
    };
    const std::filesystem::path dir = savesDir();
    const auto countExt = [&](const char* ext) {
        int n = 0;
        std::error_code ec;
        std::filesystem::directory_iterator it(dir, ec);
        if (ec)
            return 0;
        for (const auto& e : it)
            if (e.is_regular_file(ec) && e.path().extension() == ext)
                ++n;
        return n;
    };
    std::error_code ec;

    // 0. Populated world for the battery (startRun = clear + spawn slot),
    //    then wipe so step 1 starts from an empty store; drop any stray
    //    legacy file the boot migration didn't already consume.
    startRun();
    clearAllSaves();
    std::filesystem::remove(legacySavePath(), ec);
    if (enemies_.empty() || chests_.empty()) {
        std::printf("[slotstest] FAIL: empty world (enemies=%zu chests=%zu)\n",
                    enemies_.size(), chests_.size());
        window_.close();
        return 1;
    }

    // ── 1. Legacy migration ──
    {
        SaveState s;
        s.playerX = 1234.5f;
        s.playerY = 678.25f;
        s.days = 9;
        s.timeOfDay = 0.42f;
        s.survival.health = 6.5f;
        s.survival.hunger.level = 11.25f;
        s.inv.selected = 4;
        s.inv.slots[0] = {ItemType::Water, 3};
        s.toast = "legacy 迁移";
        s.groundItems.push_back(GroundItem{ItemType::Bread, 55.f, 66.f});
        Enemy e;
        e.x = 77.f;
        e.y = 88.f;
        e.hp = 3.5f;
        e.alive = true;
        s.enemies.push_back(e);
        if (!saveWrite(legacySavePath(), s)) {
            std::printf("[slotstest] FAIL: could not fabricate save.dat\n");
            window_.close();
            return 1;
        }
        const std::filesystem::path slot =
            slots::migrateLegacy(legacySavePath(), dir);
        check(!slot.empty(), "migration created a slot");
        check(!std::filesystem::exists(legacySavePath(), ec),
              "legacy save.dat is gone");
        SaveState back;
        const bool parsed = !slot.empty() && saveRead(slot, back);
        check(parsed && back.playerX == 1234.5f && back.playerY == 678.25f &&
                  back.days == 9 && back.timeOfDay == 0.42f &&
                  back.survival.health == 6.5f &&
                  back.survival.hunger.level == 11.25f &&
                  back.inv.selected == 4 &&
                  back.inv.slots[0].type == ItemType::Water &&
                  back.inv.slots[0].count == 3 && back.toast == "legacy 迁移" &&
                  back.groundItems.size() == 1 && back.enemies.size() == 1 &&
                  back.enemies[0].hp == 3.5f,
              "legacy slot parses bit-exact (payload/version untouched)");
    }

    // ── 2. Rolling prune: 10 writes into an EMPTY store → exactly 8 ──
    clearAllSaves(); // step 1's migration slot is not part of this count
    for (int i = 1; i <= 10; ++i) {
        survival_.health = 1.f + static_cast<float>(i); // order marker
        if (!writeNewSlot()) {
            std::printf("[slotstest] FAIL: write #%d failed\n", i);
            break;
        }
    }
    {
        const std::vector<SaveMeta> list = listSaves();
        check(static_cast<int>(list.size()) == SAVE_MAX_SLOTS,
              "10 writes leave exactly 8 slots");
        check(countExt(".apoc") == SAVE_MAX_SLOTS,
              "the 2 oldest .apoc files are physically deleted");
        bool ordered = true;
        for (std::size_t k = 1; k < list.size(); ++k)
            if (!(list[k - 1].slotPath > list[k].slotPath))
                ordered = false;
        check(ordered, "listSaves() newest-first (slot keys strictly descend)");
        check(!list.empty() && list.front().health == 11.f,
              "newest slot is write #10 (health 11)");
        check(!list.empty() && list.back().health == 4.f,
              "oldest surviving slot is write #3 (health 4)");
    }

    // ── 3. Round-trip through a slot (the save-test field battery) ──
    // The floor starts EMPTY now (world loot lives in chests), so put one
    // item down before capturing the baseline — otherwise the ground-list
    // round-trip below would compare 0 with 0 and prove nothing.
    groundItems_.push_back({ItemType::Bread, 123.f, 456.f});
    groundItems_.push_back({ItemType::Torch, 234.f, 567.f, 73});
    const std::size_t groundN = groundItems_.size();
    player_.x += 123.f;
    player_.y -= 45.f;
    survival_.health = 7.5f;
    survival_.hunger.level = 13.f;
    survival_.hunger.saturation = 4.25f;
    survival_.dehydrateTimer = 2.75f; // v15 field: must ride the file
    survival_.bleedStacks = 2;        // v16 wound pair: must ride the file
    survival_.bleedTimer = 5.25f;
    inv_.add(ItemType::Water, -1);
    inv_.selected = 3;
    toast_ = "测试 slot round-trip";
    enemies_[0].hp = 11.5f;
    days_ = 42;
    timeOfDay_ = 0.723f;
    nightWarned_ = true;  // v3 latch (the byte a load must restore)
    const float wantX = player_.x;
    const float wantY = player_.y;
    check(writeNewSlot(), "round-trip slot written");
    const std::vector<SaveMeta> rt = listSaves();
    check(!rt.empty(), "round-trip slot listed");
    const std::filesystem::path rtPath =
        rt.empty() ? std::filesystem::path{} : rt.front().slotPath;

    player_.x = -1.f; // scramble: only the file can restore these
    survival_.health = 1.f;
    survival_.dehydrateTimer = 0.f; // would pass a lazy test if not scrambled
    survival_.bleedStacks = 0;
    survival_.bleedTimer = 0.f;
    inv_ = Inventory{};
    toast_ = "scrambled";
    days_ = 7;
    timeOfDay_ = 0.111f;
    nightWarned_ = false; // scrambled opposite of the saved true

    const bool loaded = !rtPath.empty() && loadSlot(rtPath);
    check(loaded, "loadSlot() parsed the round-trip slot");
    if (loaded) {
        check(player_.x == wantX && player_.y == wantY,
              "player x/y round-trip");
        check(survival_.health == 7.5f, "health round-trip");
        check(survival_.hunger.level == 13.f &&
                  survival_.hunger.saturation == 4.25f,
              "hunger round-trip");
        check(survival_.dehydrateTimer == 2.75f,
              "dehydration accumulator round-trip (v15 field)");
        check(survival_.bleedStacks == 2 && survival_.bleedTimer == 5.25f,
              "bleed stacks + drain clock round-trip (v16 fields)");
        check(inv_.selected == 3 &&
                  inv_.slots[0].type == ItemType::Water &&
                  inv_.slots[0].count == 1,
              "inventory round-trip");
        check(toast_ == "测试 slot round-trip", "toast round-trip");
        check(!enemies_.empty() && enemies_[0].hp == 11.5f,
              "enemy hp round-trip");
        check(groundItems_.size() == groundN, "ground items round-trip");
        check(groundItems_.size() >= 2 &&
                  groundItems_.back().type == ItemType::Torch &&
                  groundItems_.back().durability == 73,
              "ground lifetime-item durability round-trip");
        check(days_ == 42 && timeOfDay_ == 0.723f,
              "days/timeOfDay round-trip");
        check(nightWarned_ == true, "nightWarned (v3 latch) round-trip");
        // Load is READ-ONLY: same slot still there, still newest.
        const std::vector<SaveMeta> after = listSaves();
        check(!after.empty() && after.front().slotPath == rtPath,
              "loadSlot did not rewrite/reorder the slot");
    }

    // ── 4. Corrupt slot: skipped + deleted, good slots intact ──
    {
        // Newest-looking key, so the skip can't hide behind ordering;
        // the companion junk .png must go with it.
        const std::filesystem::path bad = dir / "9999999999_999999.apoc";
        const std::filesystem::path badPng = dir / "9999999999_999999.png";
        {
            std::ofstream o(bad, std::ios::binary | std::ios::trunc);
            o << "not a save at all\n";
        }
        {
            std::ofstream o(badPng, std::ios::binary | std::ios::trunc);
            o << "junk";
        }
        const std::vector<SaveMeta> list = listSaves(); // [slots] removed corrupt slot …
        check(!std::filesystem::exists(bad, ec), "corrupt .apoc skipped+deleted");
        check(!std::filesystem::exists(badPng, ec),
              "corrupt slot's .png deleted too");
        check(static_cast<int>(list.size()) == SAVE_MAX_SLOTS,
              "the 8 good slots stay intact");
        check(!list.empty() && list.front().slotPath == rtPath,
              "newest good slot unchanged after corrupt skip");
    }

    // ── 5. Format upgrades: a hand-stripped v2/v1 file parses, the fields
    //       its version never had take SaveState defaults, and the NEXT write
    //       emits the current header (the free-upgrade half of save.hpp's
    //       format history). Built by peeling lines off the real v3 slot
    //       above — same bytes, older version — so the parser sees exactly
    //       what a real v2/v1 file looks like. Files live OUTSIDE the store
    //       (no listSaves() between write and read: a parse-read is what
    //       these check) and are removed before step 6. ──
    if (!rtPath.empty()) {
        std::ifstream in(rtPath, std::ios::binary);
        std::string text((std::istreambuf_iterator<char>(in)),
                         std::istreambuf_iterator<char>{});
        const auto strip = [&](int toVersion) {
            std::string out;
            std::istringstream src(text);
            std::string l;
            while (std::getline(src, l)) {
                if (l.rfind("apoc-save ", 0) == 0) {
                    out += "apoc-save " + std::to_string(toVersion) + '\n';
                    continue;
                }
                // STRUCTURAL trims for the two format GROWTHS. Stamping an
                // older version onto a current body is only faithful if the
                // body also has the older SHAPE: a v≤10 reader stops after 9
                // slot lines (the bag widened to 36 in v11) and a v≤9 reader
                // knows nothing about the chests block (added in v10). Without
                // these, every fixture failed to parse — which is exactly what
                // a real old build would do with a new file, but not what
                // these upgrade tests are about.
                if (toVersion < 11 && l.rfind("slot ", 0) == 0) {
                    std::istringstream ss(l);
                    std::string kw3;
                    int si = -1;
                    ss >> kw3 >> si;
                    if (si >= HOTBAR_SLOTS)
                        continue; // backpack rows did not exist before v11
                }
                // Containers: v≤9 has no block at all; v10/v11 had the OLD
                // shape (bare types, one item per cell) which the v12 rows
                // cannot be re-expressed as without buffering the cs lines.
                // Zeroing the block is a faithful file for those versions —
                // these fixtures test the SLOT/clock/gate ladders, not loot.
                if (toVersion < 10 && l.rfind("chests ", 0) == 0) {
                    continue; // no chests block before v10
                }
                if (toVersion < 12 && l.rfind("chests ", 0) == 0) {
                    out += "chests 0\n";
                    continue;
                }
                if (toVersion < 12 &&
                    (l.rfind("chest ", 0) == 0 || l.rfind("cs ", 0) == 0))
                    continue;
                // v12+ chest rows: `cs <idx> <type> <count> <dur>` names its
                // type under the SAME value gate as the bag (save.cpp runs
                // both through validStack), so a type the target version
                // predates must be DEMOTED, not kept — the rule the gitem
                // branch below states: positions/counts stay byte-true, only
                // the type the old build couldn't represent changes. What hit
                // this was the daily airdrop crate: its Molotov bonus (20)
                // lives in a CHEST now, and v14..v18 gates stop at 17..19,
                // so stamping those versions over a current body failed to
                // parse for a reason no upgrade test is about. Ladder
                // mirrors save.cpp's maxTypeFor; the gate itself is pinned
                // by the parse assertions BELOW, so a drifted ladder fails
                // them, not this table.
                if (toVersion >= 12 && l.rfind("cs ", 0) == 0) {
                    std::istringstream csIn(l);
                    std::string kw5;
                    int idx = -1, typ = 0, cnt = 0, dur = 0;
                    csIn >> kw5 >> idx >> typ >> cnt >> dur;
                    const int allowed =
                        toVersion <= 16
                            ? static_cast<int>(ItemType::Antiseptic)
                            : toVersion <= 17
                                  ? static_cast<int>(ItemType::BearTrap)
                            : toVersion <= 18
                                  ? static_cast<int>(ItemType::Campfire)
                            : toVersion <= 19
                                  ? static_cast<int>(ItemType::Molotov)
                            : toVersion <= 21
                                  ? static_cast<int>(ItemType::Rattle)
                                  : static_cast<int>(ItemType::Book);
                    if (typ > allowed) {
                        // Water — legal on every version — and no lifetime,
                        // which is exactly what validStack demands of it.
                        typ = static_cast<int>(ItemType::Water);
                        dur = 0;
                        char buf[64];
                        std::snprintf(buf, sizeof buf, "cs %d %d %d %d", idx,
                                      typ, cnt, dur);
                        l = buf;
                    }
                }
                // v13 added the looted-buildings line. Same rule as the other
                // format growths: an older BODY has no such line at all, so
                // stamping an older version means dropping it — otherwise the
                // old reader meets `cleared` where it expects `enemy` and the
                // fixture fails to parse for a reason that has nothing to do
                // with what it tests. (This is the fourth time a new line broke
                // the fixtures; the rule is now stated HERE, at the strip.)
                if (toVersion < 13 && l.rfind("cleared ", 0) == 0)
                    continue;
                // v21 added the partial-interior block (`bint` + `bch` +
                // `bchest` + `bs` rows) — a real v≤20 file has none of it,
                // so a stamped older body must drop them all or the reader
                // meets `bint` where it expects `enemy` (the same rule as
                // `cleared` above: structural trim, not a payload edit).
                if (toVersion < 21 &&
                    (l.rfind("bint ", 0) == 0 || l.rfind("bch ", 0) == 0 ||
                     l.rfind("bchest ", 0) == 0 || l.rfind("bs ", 0) == 0))
                    continue;
                // The interior stacks the branch above KEPT (toVersion 21)
                // run validStack, so a book the Shelter tables stocked into
                // an interior chest must lose its type here too — the `cs`
                // ladder above owns the world chests, this owns the v21
                // interior block, the floor row below owns `gitem`. Water,
                // dur 0: legal on every version. (toVersion < 21 dropped the
                // whole block; only 21 reaches this with a book, gate 21.)
                if (toVersion <= 21 && l.rfind("bs ", 0) == 0) {
                    std::istringstream bsIn(l);
                    std::string kw6;
                    int cell = 0, typ6 = 0, cnt6 = 0, dur6 = 0;
                    bsIn >> kw6 >> cell >> typ6 >> cnt6 >> dur6;
                    if (typ6 > 21) // Rattle: the newest type a v21 body names
                        l = "bs " + std::to_string(cell) + " 2 " +
                            std::to_string(cnt6) + " 0";
                }
                if (toVersion < 14 && l.rfind("gitem ", 0) == 0) {
                    std::istringstream gs(l);
                    std::string kw4;
                    int type = 0, durability = 0;
                    float x = 0.f, y = 0.f;
                    gs >> kw4 >> type >> x >> y >> durability;
                    char buf[128];
                    std::snprintf(buf, sizeof buf, "gitem %d %.6g %.6g",
                                  type, static_cast<double>(x),
                                  static_cast<double>(y));
                    l = buf;
                }
                // v16 appends the bleeding pair to the survival line; a v≤15
                // body ended at <dehydrate>. Peel the two new fields FIRST,
                // then the v15 rule below peels what is left (<dehydrate> for
                // a v≤14 body). Same structural-trim rule as every growth.
                if (toVersion < 16 && l.rfind("survival ", 0) == 0) {
                    auto sp = l.rfind(' ');
                    l = l.substr(0, sp); // bleedTimer
                    sp = l.rfind(' ');
                    l = l.substr(0, sp); // bleedStacks
                }
                // v15 appends the dehydration accumulator to the survival
                // line; a v≤14 body ended at <safe>, so peel the last field.
                // Same structural-trim rule as the other format growths.
                if (toVersion < 15 && l.rfind("survival ", 0) == 0) {
                    const auto sp = l.rfind(' ');
                    l = l.substr(0, sp);
                }
                const bool dropWarn = toVersion < 3 && l.rfind("warn ", 0) == 0;
                const bool dropClock = toVersion < 2 &&
                    (l.rfind("days ", 0) == 0 || l.rfind("tod ", 0) == 0);
                const bool dropGround = toVersion < 4; // no materials before v4
                const bool dropDur = toVersion < 5;    // `dur` is a v5 field
                const bool dropHerb = toVersion <= 7;   // content predates v8
                if (dropWarn || dropClock)
                    continue; // the lines this version predates
                if (dropDur && l.rfind("slot ", 0) == 0) {
                    const auto sp = l.rfind(' ');      // dur is always LAST
                    out += l.substr(0, sp) + '\n';      // → 3-field v4 line
                    continue;
                }
                if (dropGround) {
                    // A real v1–3 file's ground list holds ONLY legacy types —
                    // material drops didn't exist yet, and the v≤3 value gate
                    // would reject them anyway. Zero the count, drop the rows.
                    if (l.rfind("ground ", 0) == 0) { out += "ground 0\n"; continue; }
                    if (l.rfind("gitem ", 0) == 0) continue;
                }
                if (dropHerb && l.rfind("gitem ", 0) == 0) {
                    // v4..v7 predates CONTENT (Herb=13 / Poultice=14 never
                    // dropped): its gate tops out at ≤12, so a real file of
                    // that version held whatever legacy type sits at that
                    // floor — Water (2) on EVERY version. Demote, don't drop
                    // (positions + coordinates stay byte-true; only the type
                    // the old build couldn't represent changes). Mirrors
                    // save.cpp's ladder — the gate itself is pinned by the
                    // parse assertions BELOW, so a drifted ladder fails
                    // them, not this table.
                    const int allowed = toVersion <= 7 ? 12 : 14;
                    std::istringstream gs(l);
                    std::string kw2;
                    int gi2 = 0, typ = 0;
                    float gx2 = 0.f, gy2 = 0.f;
                    gs >> kw2 >> gi2 >> typ >> gx2 >> gy2;
                    if (typ > allowed) typ = 2; // Water — legal on all versions
                    char buf[96];
                    std::snprintf(buf, sizeof buf, "gitem %d %.6g %.6g",
                                  typ, static_cast<double>(gx2),
                                  static_cast<double>(gy2));
                    l = buf;
                }
                // v22 raised the gate for the Book (22): the floor of a LIVE
                // body can hold one from this build on (the Shelter tables
                // roll them), but no build ≤21 could name that type, so a
                // stamped older body must DEMOTE it — same rule as the `cs`
                // ladder above (positions stay byte-true, only the type
                // moves, Water legal everywhere). Books can only be FOUND,
                // never minted, and the only floor types that can exceed an
                // older gate are the new one (22) plus the burning patch
                // (20, fuel is its `dur` and demotion zeroes it: Water must
                // be dur 0). Row SHAPE follows what the trims above left:
                // 4 fields before v14, 5 from v14 (the `dur` field).
                if (toVersion <= 21 && l.rfind("gitem ", 0) == 0) {
                    std::istringstream gs2(l);
                    std::string kw2, durTok;
                    int typ2 = 0; // type is the FIRST field (gitem type x y …)
                    float gx2 = 0.f, gy2 = 0.f;
                    gs2 >> kw2 >> typ2 >> gx2 >> gy2 >> durTok;
                    const int allowed = toVersion <= 3   ? 3
                                        : toVersion <= 4  ? 7
                                        : toVersion <= 5  ? 10
                                        : toVersion <= 7  ? 12
                                        : toVersion <= 8  ? 14
                                        : toVersion <= 16 ? 16
                                        : toVersion <= 17 ? 18
                                        : toVersion <= 18 ? 19
                                        : toVersion <= 19 ? 20
                                                          : 21;
                    if (typ2 > allowed) {
                        typ2 = 2; // Water — legal on all versions, dur 0
                        char buf[96];
                        if (durTok.empty())
                            std::snprintf(buf, sizeof buf, "gitem %d %.6g %.6g",
                                          typ2, static_cast<double>(gx2),
                                          static_cast<double>(gy2));
                        else
                            std::snprintf(
                                buf, sizeof buf, "gitem %d %.6g %.6g %.6g",
                                typ2, static_cast<double>(gx2),
                                static_cast<double>(gy2), 0.0);
                        l = buf;
                    }
                }
                out += l + '\n';
            }
            return out;
        };
        const std::filesystem::path upgDir = dir / ".." / "apoc_upgrade_tmp";
        std::filesystem::create_directories(upgDir, ec);

        // v2 → v3: clock kept, `warn` defaulted to false ("never warned"),
        // then re-written at SAVE_VERSION.
        const std::filesystem::path v2Path = upgDir / "old_v2.apoc";
        {
            std::ofstream o(v2Path, std::ios::binary | std::ios::trunc);
            o << strip(2);
        }
        SaveState v2s;
        check(saveRead(v2Path, v2s), "v2 file parses under the current SAVE_VERSION");
        check(v2s.days == 42 && v2s.timeOfDay == 0.723f &&
                  v2s.playerX == wantX && v2s.nightWarned == false,
              "v2→current: clock+player kept, nightWarned defaults false");
        const std::filesystem::path v2Upgraded = upgDir / "old_v2_rewritten.apoc";
        check(saveWrite(v2Upgraded, v2s), "v2 state re-writes");
        {
            std::ifstream r(v2Upgraded, std::ios::binary);
            std::string header;
            std::getline(r, header);
            check(header == "apoc-save " + std::to_string(SAVE_VERSION),
                  "v2 load upgrades to the current header on next write");
        }

        // v1 → v3: no clock lines at all → days/timeOfDay/nightWarned all
        // default, everything v1 did carry stays bit-exact.
        const std::filesystem::path v1Path = upgDir / "old_v1.apoc";
        {
            std::ofstream o(v1Path, std::ios::binary | std::ios::trunc);
            o << strip(1);
        }
        SaveState v1s;
        check(saveRead(v1Path, v1s), "v1 file parses under the current SAVE_VERSION");
        check(v1s.days == 1 && v1s.timeOfDay == 0.f &&
                  v1s.nightWarned == false && v1s.playerX == wantX &&
                  v1s.toast == "测试 slot round-trip",
              "v1→current: defaults for days/tod/warn, v1 payload intact");

        // v3 → current: parses, the warn latch SURVIVES (v3 has the line),
        // ground rows stay (their types ≤3 pass the v≤3 value gate).
        const std::filesystem::path v3Path = upgDir / "old_v3.apoc";
        {
            std::ofstream o(v3Path, std::ios::binary | std::ios::trunc);
            o << strip(3);
        }
        SaveState v3s;
        check(saveRead(v3Path, v3s), "v3 file parses under the current SAVE_VERSION");
        check(v3s.nightWarned && v3s.days == 42 && v3s.playerX == wantX,
              "v3→current: warn latch + clock + payload all intact");

        // …BUT the same v3 payload naming a step-B material (Alcohol = 7)
        // must be REFUSED: v3 predates materials, and silently mapping type
        // 7 onto Bread would corrupt the run — the value gate's job.
        std::string bad = strip(3);
        const auto gl = bad.find("ground 0\n");
        check(gl != std::string::npos, "stripped v3 fixture zeroes its ground list");
        if (gl != std::string::npos) {
            bad.replace(gl + 7, 1, "1");                     // ground 0 → 1
            bad.insert(gl + 9, "gitem 7 500.5 500.5\n");     // Alcohol row
            const std::filesystem::path badPath = upgDir / "v3_with_material.apoc";
            {
                std::ofstream o(badPath, std::ios::binary | std::ios::trunc);
                o << bad;
            }
            SaveState bads;
            check(!saveRead(badPath, bads),
                  "v3 slot naming a v4-only item type (Alcohol=7) rejected");
        }

        // v4 → current: parses with 3-FIELD slot lines (dur defaults 0 —
        // a v4 value gate (≤7) makes a weapon slot impossible there, so 0
        // is the only honest default) and its warn latch survives.
        const std::filesystem::path v4Path = upgDir / "old_v4.apoc";
        {
            std::ofstream o(v4Path, std::ios::binary | std::ios::trunc);
            o << strip(4);
        }
        SaveState v4s;
        check(saveRead(v4Path, v4s), "v4 file parses under the current SAVE_VERSION");
        bool v4DurClean = v4s.nightWarned;
        for (const ItemStack& st : v4s.inv.slots)
            if (st.count > 0 && st.durability != 0) v4DurClean = false;
        check(v4DurClean, "v4→current: warn latch kept, every slot dur == 0");

        // …BUT the same v4 payload naming a WEAPON (Bat = 8) must be
        // REFUSED: v4 predates weapons, and mapping Bat onto Bread would
        // silently hand the player a free food stack.
        {
            std::istringstream is(strip(4));
            std::string rewritten, l2;
            while (std::getline(is, l2)) {
                if (l2.rfind("slot 0 ", 0) == 0) {
                    std::istringstream ls(l2);
                    std::string kw;
                    int a0 = 0, c0 = 0;
                    ls >> kw >> a0 >> c0;      // drop the 4th (dur) too
                    rewritten += "slot " + std::to_string(a0) + " 8 " +
                                 std::to_string(c0) + "\n"; // 8 = Bat
                } else {
                    rewritten += l2 + '\n';
                }
            }
            const std::filesystem::path bad4 = upgDir / "v4_with_weapon.apoc";
            {
                std::ofstream o(bad4, std::ios::binary | std::ios::trunc);
                o << rewritten;
            }
            SaveState badw;
            check(!saveRead(bad4, badw),
                  "v4 slot naming a step-C weapon (Bat=8) rejected");
        }

        // v5 → current: 4-FIELD slot lines parse (dur field is v5's), the
        // warn latch survives, and a weapon-value slot is legal HERE (the
        // v5 gate (≤Knife) names Bat — the round-trip fixture's type is
        // legacy Water, but its dur column proves the field was read).
        const std::filesystem::path v5Path = upgDir / "old_v5.apoc";
        {
            std::ofstream o(v5Path, std::ios::binary | std::ios::trunc);
            o << strip(5);
        }
        SaveState v5s;
        check(saveRead(v5Path, v5s), "v5 file parses under the current SAVE_VERSION");
        check(v5s.nightWarned && v5s.days == 42 && v5s.playerX == wantX,
              "v5→current: warn latch + clock + payload all intact");

        // …BUT a v5 file naming a CRAFTED RESULT (Bandage = 11, step D's
        // type) must be REFUSED: v5 predates crafting, and silently mapping
        // bandage onto bread would feed the player instead of healing them.
        {
            std::istringstream is(strip(5));
            std::string rewritten, l2;
            while (std::getline(is, l2)) {
                if (l2.rfind("slot 0 ", 0) == 0) {
                    std::istringstream ls(l2);
                    std::string kw;
                    int a0 = 0, c0 = 0, d0 = 0;
                    ls >> kw >> a0 >> c0 >> d0;
                    rewritten += "slot " + std::to_string(a0) + " 11 " +
                                 std::to_string(c0) + " " + std::to_string(d0) + "\n";
                } else {
                    rewritten += l2 + '\n';
                }
            }
            const std::filesystem::path bad5 = upgDir / "v5_with_bandage.apoc";
            {
                std::ofstream o(bad5, std::ios::binary | std::ios::trunc);
                o << rewritten;
            }
            SaveState badb;
            check(!saveRead(bad5, badb),
                  "v5 slot naming a crafted result (Bandage=11) rejected");
        }

        // Coordinate domain gate: a finite-but-impossible playerX was the
        // one save field that reached a float→int room conversion UB
        // (static_cast<int>(9e9/800) overflows before ANY clamp — see
        // inWorld() in save.cpp). The file must be refused like any other
        // corruption, on every legacy shape (they share the player line).
        for (int ver : {1, 2, 3}) {
            std::string bad = strip(ver);
            const auto pl = bad.find("player ");
            const auto pe = bad.find('\n', pl);
            check(pl != std::string::npos && pe != std::string::npos,
                  "stripped fixture has a player line to corrupt");
            if (pl == std::string::npos || pe == std::string::npos)
                continue;
            const auto sp1 = bad.find(' ', pl + 7);
            bad.replace(sp1 + 1, bad.find(' ', sp1 + 1) - (sp1 + 1), "9e9");
            const std::filesystem::path far = upgDir / ("v" + std::to_string(ver) + "_far.apoc");
            {
                std::ofstream o(far, std::ios::binary | std::ios::trunc);
                o << bad;
            }
            SaveState fs;
            check(!saveRead(far, fs),
                  "finite but out-of-world playerX rejected (no room-cast UB)");
        }

        // v6 → v7 (task 4): a fuel-less torch slot parses with dur 0 (the
        // v6 world had no burn fuel — exactly what strip(6) fabricates),
        // and the APPLY side is the upgrade: fresh TORCH_START_DUR fuel on
        // load. Plus the v7 rules' negatives: a live torch with dur 0 is
        // corruption, and a non-lifetime item with dur != 0 still is.
        {
            std::string s6 = strip(6);
            bool patched = false;
            std::istringstream is(s6);
            std::string out, l;
            while (std::getline(is, l)) {
                if (l.rfind("slot 0 ", 0) == 0) {
                    std::istringstream ls(l);
                    std::string kw;
                    int a0 = 0, c0 = 0;
                    ls >> kw >> a0 >> c0; // 4-field line → take first 3
                    out += "slot 0 12 2 " + std::to_string(0) + "\n"; // Torch ×2, fuel-less
                    patched = true;
                } else {
                    out += l + '\n';
                }
            }
            const std::filesystem::path v6Path = upgDir / "v6_fuelless_torch.apoc";
            {
                std::ofstream o(v6Path, std::ios::binary | std::ios::trunc);
                o << out;
            }
            SaveState sv6;
            check(patched && saveRead(v6Path, sv6),
                  "v6 fuel-less torch parses (dur 0 = pre-burn world)");
            if (saveRead(v6Path, sv6)) {
                check(sv6.inv.slots[0].type == ItemType::Torch &&
                          sv6.inv.slots[0].count == 2 &&
                          sv6.inv.slots[0].durability == 0,
                      "v6→v7: type+count kept, dur defaults to 0 (upgrade fill comes later)");
            }

            // Same file at v7: a live torch MUST carry fuel → rejected.
            // Stamped **7**, not SAVE_VERSION: `out` came from strip(6), so
            // its body is the v6/v7 shape (9 slots, no chests). Claiming the
            // current version would make the reader fail on the LINE COUNT
            // and the assertion would pass for the wrong reason — the vacuous
            // pass this file has been bitten by before.
            std::string bad = out;
            const auto hd = bad.find("apoc-save ");
            const auto he = bad.find('\n', hd);
            bad.replace(hd, he - hd, "apoc-save 7");
            const std::filesystem::path v7Path = upgDir / "v7_fuelless_torch.apoc";
            {
                std::ofstream o(v7Path, std::ios::binary | std::ios::trunc);
                o << bad;
            }
            SaveState sv7;
            check(!saveRead(v7Path, sv7),
                  "v7 live torch with dur 0 REJECTED (fuel is meaning, v7)");
        }

        // v7 → v8 (content batch): a v7 file may NOT name an Herb (=13);
        // the SAME row stamped v8 parses — the gate widened by ONE version
        // step, nothing else (v7's dur rules untouched on both sides).
        {
            // Base text = the round-trip slot stamped `v7`, then ONE extra
            // ground row: `ground N` MUST be bumped too — saveRead reads
            // exactly N gitem lines, so appending without it would fail as a
            // LINE-COUNT error and the rejection below would pass VACUOUSLY
            // (right answer, wrong reason — and the v8 half would not parse).
            auto stamped = [&](int ver) {
                // The BODY must match the CLAIMED version: strip() also trims
                // the bag to 9 slots for v<11 and drops the chests block for
                // v<10, so the current-version half of this test needs a
                // current-shaped body (it used to be strip(7) for both, which
                // was only right while every version had 9 slots).
                std::string t = strip(ver);
                const auto hd = t.find("apoc-save ");
                t.replace(hd, t.find('\n', hd) - hd,
                          "apoc-save " + std::to_string(ver));
                const auto g = t.find("ground ");
                const auto ge = t.find('\n', g);
                const int n = std::atoi(t.c_str() + g + 7);
                t.replace(g, ge - g, "ground " + std::to_string(n + 1));
                // END of the gitem run: whatever comes after it — `chests`
                // (v10+) or `enemy` — whichever is EARLIER. saveRead reads
                // exactly N gitems right after `ground`, so the extra row has
                // to land before the next block, not after it. (The chests
                // block made the old "insert before enemy" land past the
                // containers, and the parse failed on the wrong keyword.)
                auto e = t.find("\nenemy ");
                const auto eChests = t.find("\nchests ");
                if (eChests != std::string::npos &&
                    (e == std::string::npos || eChests < e))
                    e = eChests;
                t.insert(e, ver >= 14 ? "\ngitem 13 500.5 500.5 0"
                                      : "\ngitem 13 500.5 500.5"); // Herb
                return t;
            };
            const std::filesystem::path v7Path = upgDir / "v7_with_herb.apoc";
            {
                std::ofstream o(v7Path, std::ios::binary | std::ios::trunc);
                o << stamped(7);
            }
            SaveState bad7;
            check(!saveRead(v7Path, bad7),
                  "v7 file naming Herb (=13) REJECTED (gate frozen at Torch)");
            const std::filesystem::path v8Path = upgDir / "v8_with_herb.apoc";
            {
                std::ofstream o(v8Path, std::ios::binary | std::ios::trunc);
                o << stamped(SAVE_VERSION);
            }
            SaveState good8;
            // The size floor used to be > 780 — the count of a world whose
            // loot lay on the floor. Loot lives in chests now, so the ground
            // list holds only the item this harness put there plus the Herb
            // row under test. What the assertion is FOR is "the whole list,
            // including the last row, was read": saveRead reads exactly the
            // declared count, so parsing at all proves the count line and the
            // rows agree; `back()` proves the new row survived.
            check(saveRead(v8Path, good8) && !good8.groundItems.empty() &&
                      good8.groundItems.back().type == ItemType::Herb,
                  "v8 stamps through: the same Herb row parses (≤ Poultice)");
        }

        // v14 → v15: the survival line predates the dehydration accumulator.
        // The same body stamped v14 must load with the field at 0 and every
        // other survival value intact — the free-upgrade path for real v14
        // saves. (The v15 half is the round-trip check in step 3 above.)
        {
            const std::filesystem::path v14Path = upgDir / "old_v14.apoc";
            {
                std::ofstream o(v14Path, std::ios::binary | std::ios::trunc);
                o << strip(14);
            }
            SaveState v14s;
            check(saveRead(v14Path, v14s),
                  "v14 file parses under the current SAVE_VERSION");
            check(v14s.survival.dehydrateTimer == 0.f &&
                      v14s.survival.health == 7.5f &&
                      v14s.survival.hunger.level == 13.f,
                  "v14→v15: dehydration timer defaults to 0, payload intact");
        }

        // v15 → v16: the survival line predates the bleeding pair. The same
        // body stamped v15 must load with no wound and every other value —
        // including the v15 dehydration accumulator — intact. A real v15 save
        // had no bleeding to inherit, so 0/0 is the only honest default.
        {
            const std::filesystem::path v15Path = upgDir / "old_v15.apoc";
            {
                std::ofstream o(v15Path, std::ios::binary | std::ios::trunc);
                o << strip(15);
            }
            SaveState v15s;
            check(saveRead(v15Path, v15s),
                  "v15 file parses under the current SAVE_VERSION");
            check(v15s.survival.bleedStacks == 0 &&
                      v15s.survival.bleedTimer == 0.f &&
                      v15s.survival.dehydrateTimer == 2.75f &&
                      v15s.survival.health == 7.5f,
                  "v15→v16: wound defaults to none/0, v15 payload intact");
        }

        // v16 → v17: the WIRE SHAPE is unchanged (a trap is an ordinary
        // `gitem`/`slot` row); only the value gate moved. So a v16 body
        // parses as-is, and the same body naming type 18 must be REFUSED —
        // that is the entire reason the version was bumped.
        {
            std::string good = strip(16);
            const std::filesystem::path v16Path = upgDir / "old_v16.apoc";
            {
                std::ofstream o(v16Path, std::ios::binary | std::ios::trunc);
                o << good;
            }
            SaveState v16s;
            check(saveRead(v16Path, v16s),
                  "v16 file parses under the current SAVE_VERSION");
            check(v16s.groundItems.size() == 2 &&
                      v16s.groundItems[0].type == ItemType::Bread &&
                      v16s.survival.bleedStacks == 2,
                  "v16→v17: unchanged payload rides through intact");

            const auto at = good.find("gitem 0 ");
            check(at != std::string::npos,
                  "v16 fixture still carries the Bread ground row");
            if (at != std::string::npos) {
                good.replace(at + 6, 1, "18"); // Bread → BearTrap (v17-only)
                const std::filesystem::path badPath =
                    upgDir / "v16_with_trap.apoc";
                {
                    std::ofstream o(badPath,
                                    std::ios::binary | std::ios::trunc);
                    o << good;
                }
                SaveState bads;
                check(!saveRead(badPath, bads),
                      "v16 slot naming the v17-only BearTrap (18) rejected");
            }
        }

        // v17 → v18: same story, unchanged wire, raised value gate. A v17
        // body parses as-is; the SAME body naming type 19 (the campfire) is
        // refused. And the gate must NOT over-tighten on the way up: a v17
        // body naming type 18 — the trap v17 itself introduced — still has
        // to load, or every real save from the previous build would be
        // rejected by its own successor.
        {
            std::string good = strip(17);
            const std::filesystem::path v17Path = upgDir / "old_v17.apoc";
            {
                std::ofstream o(v17Path, std::ios::binary | std::ios::trunc);
                o << good;
            }
            SaveState v17s;
            check(saveRead(v17Path, v17s),
                  "v17 file parses under the current SAVE_VERSION");
            check(v17s.groundItems.size() == 2 &&
                      v17s.groundItems[0].type == ItemType::Bread &&
                      v17s.survival.bleedStacks == 2,
                  "v17→v18: unchanged payload rides through intact");

            const auto at = good.find("gitem 0 ");
            check(at != std::string::npos,
                  "v17 fixture still carries the Bread ground row");
            if (at != std::string::npos) {
                // Compat half: v17's OWN newest type must still load.
                std::string withTrap = good;
                withTrap.replace(at + 6, 1, "18"); // Bread → BearTrap
                const std::filesystem::path okPath =
                    upgDir / "v17_with_trap.apoc";
                {
                    std::ofstream o(okPath,
                                    std::ios::binary | std::ios::trunc);
                    o << withTrap;
                }
                SaveState okS;
                check(saveRead(okPath, okS),
                      "v17 slot naming the v17-only BearTrap (18) accepted");

                // Gate half: the row naming v18's type is refused. Fuel must
                // be IN RANGE too (Bread's 0 would be rejected for the wrong
                // reason — dur 0 on a fuel-bearing type — and the value gate
                // would then be untested), so this row is legal in every way
                // except its type.
                std::string bad = good;
                bad.replace(at + 6, 1, "19"); // Bread → Campfire (v18-only)
                const auto lineEnd = bad.find('\n', at);
                const auto lastSp = bad.rfind(' ', lineEnd);
                bad.replace(lastSp + 1, lineEnd - lastSp - 1,
                            std::to_string(CAMPFIRE_START_DUR)); // fuel valid
                const std::filesystem::path badPath =
                    upgDir / "v17_with_campfire.apoc";
                {
                    std::ofstream o(badPath,
                                    std::ios::binary | std::ios::trunc);
                    o << bad;
                }
                SaveState bads;
                check(!saveRead(badPath, bads),
                      "v17 slot naming the v18-only Campfire (19) rejected");
            }
        }

        // v18 → v19: the same story once more — unchanged wire (a burning
        // patch is an ordinary v14 `gitem` row whose `dur` is fuel), raised
        // value gate plus the gitem reader's new Molotov fuel case. A v18
        // body parses as-is; the SAME body naming type 20 (the molotov) is
        // refused; and v18's OWN newest type — the campfire, 19 — still has
        // to load, or every real save from the previous build would be
        // rejected by its own successor.
        {
            std::string good = strip(18);
            const std::filesystem::path v18Path = upgDir / "old_v18.apoc";
            {
                std::ofstream o(v18Path, std::ios::binary | std::ios::trunc);
                o << good;
            }
            SaveState v18s;
            check(saveRead(v18Path, v18s),
                  "v18 file parses under the current SAVE_VERSION");
            check(v18s.groundItems.size() == 2 &&
                      v18s.groundItems[0].type == ItemType::Bread &&
                      v18s.survival.bleedStacks == 2,
                  "v18→v19: unchanged payload rides through intact");

            const auto at = good.find("gitem 0 ");
            check(at != std::string::npos,
                  "v18 fixture still carries the Bread ground row");
            if (at != std::string::npos) {
                // Compat half: v18's OWN newest type must still load. Fuel
                // must be IN RANGE (Bread's 0 would be rejected for the
                // wrong reason — dur 0 on a fuel-bearing type), so the row
                // is legal in every way except being stamped v18.
                std::string withFire = good;
                withFire.replace(at + 6, 1, "19"); // Bread → Campfire
                {
                    const std::size_t lineEnd = withFire.find('\n', at);
                    const std::size_t lastSp  = withFire.rfind(' ', lineEnd);
                    withFire.replace(lastSp + 1, lineEnd - lastSp - 1,
                                      std::to_string(CAMPFIRE_START_DUR));
                }
                const std::filesystem::path okPath =
                    upgDir / "v18_with_campfire.apoc";
                {
                    std::ofstream o(okPath,
                                    std::ios::binary | std::ios::trunc);
                    o << withFire;
                }
                SaveState okS;
                check(saveRead(okPath, okS),
                      "v18 gitem naming the v18-only Campfire (19) accepted");

                // Gate half: the row naming v19's type is refused. The fuel
                // is valid for the patch (MOLOTOV_START_DUR), so the only
                // thing wrong with the row IS its type — the value gate.
                std::string bad = good;
                bad.replace(at + 6, 1, "20"); // Bread → Molotov (v19-only)
                const std::filesystem::path badPath =
                    upgDir / "v18_with_molotov.apoc";
                {
                    std::ofstream o(badPath,
                                    std::ios::binary | std::ios::trunc);
                    const std::size_t lineEnd = bad.find('\n', at);
                    const std::size_t lastSp  = bad.rfind(' ', lineEnd);
                    std::string fuelled      = bad;
                    fuelled.replace(lastSp + 1, lineEnd - lastSp - 1,
                                    std::to_string(MOLOTOV_START_DUR));
                    o << fuelled;
                }
                SaveState bads;
                check(!saveRead(badPath, bads),
                      "v18 gitem naming the v19-only Molotov (20) rejected");
            }
        }

        // v19 → v20: the rattle changes NO wire shape — an unthrown rattle
        // never rests on the floor (it is spent the instant it rings, and
        // its effect is runtime-only enemy state, never serialized), so an
        // honest v19 or v20 file cannot carry `gitem 21` at all. The version
        // exists only to move the VALUE GATE: a v19 body must be refused if
        // it names type 21, while v19's OWN newest type — the molotov, 20 —
        // still has to load, or every real save from the previous build
        // would be rejected by its own successor.
        {
            std::string good = strip(19);
            const std::filesystem::path v19Path = upgDir / "old_v19.apoc";
            {
                std::ofstream o(v19Path, std::ios::binary | std::ios::trunc);
                o << good;
            }
            SaveState v19s;
            check(saveRead(v19Path, v19s),
                  "v19 file parses under the current SAVE_VERSION");
            check(v19s.groundItems.size() == 2 &&
                      v19s.groundItems[0].type == ItemType::Bread &&
                      v19s.survival.bleedStacks == 2,
                  "v19→v20: unchanged payload rides through intact");

            const auto at = good.find("gitem 0 ");
            check(at != std::string::npos,
                  "v19 fixture still carries the Bread ground row");
            if (at != std::string::npos) {
                // Compat half: v19's OWN newest type must still load. The
                // molotov's ground row is a burning patch, so `dur` must be
                // real fuel — Bread's 0 would be rejected for the wrong
                // reason and prove nothing about the gate.
                std::string withBottle = good;
                withBottle.replace(at + 6, 1, "20"); // Bread → Molotov
                {
                    const std::size_t lineEnd = withBottle.find('\n', at);
                    const std::size_t lastSp  = withBottle.rfind(' ', lineEnd);
                    withBottle.replace(lastSp + 1, lineEnd - lastSp - 1,
                                        std::to_string(MOLOTOV_START_DUR));
                }
                const std::filesystem::path okPath =
                    upgDir / "v19_with_molotov.apoc";
                {
                    std::ofstream o(okPath,
                                    std::ios::binary | std::ios::trunc);
                    o << withBottle;
                }
                SaveState okS;
                check(saveRead(okPath, okS),
                      "v19 gitem naming the v19-only Molotov (20) accepted");

                // Gate half: the row naming v20's type is refused. Nothing
                // else about it is wrong — a rattle ground row is never
                // honest, but the VALUE GATE is what fires first, and that
                // is the entire reason the version was bumped.
                std::string bad = good;
                bad.replace(at + 6, 1, "21"); // Bread → Rattle (v20-only)
                const std::filesystem::path badPath =
                    upgDir / "v19_with_rattle.apoc";
                {
                    std::ofstream o(badPath,
                                    std::ios::binary | std::ios::trunc);
                    o << bad;
                }
                SaveState bads;
                check(!saveRead(badPath, bads),
                      "v19 gitem naming the v20-only Rattle (21) rejected");
            }
        }

        // Version above the build still fails gracefully (corrupt-contract).
        const std::filesystem::path v9Path = upgDir / "from_future.apoc";
        {
            std::ofstream o(v9Path, std::ios::binary | std::ios::trunc);
            o << strip(SAVE_VERSION + 1);
        }
        SaveState v9s;
        check(!saveRead(v9Path, v9s), "version > SAVE_VERSION rejected");

        // v21 grew the wire with the partial-interior block. The reject
        // fixtures below all run on a STAMPED v21 body (strip(21) keeps the
        // block and the header): on a v20 body the reader's own version
        // gate skips the block entirely and EVERY fixture below fails for
        // the wrong reason — a mutant would then pass them too.
        //   (a) a v20 file (no `bint` line at all — strip already drops the
        //       block, exactly what a real pre-v21 writer emitted) parses,
        //       and its interior list reads at SaveState's default (empty):
        //       the free-upgrade path every prior format growth pinned;
        //   (b) a v21 file MISSING the line it must carry is corrupt — the
        //       reader demands the block its version promises instead of
        //       silently treating a partial interior as never-entered;
        //   (c) one id claimed by BOTH the cleared list and the interior
        //       block is a hand-forged file (the writer emits either a name
        //       or chests, never both) — reject, don't let apply-order pick
        //       a winner;
        //   (d) an interior chest outside the room is rejected the same
        //       way every other coordinate is ("reject, don't reinterpret");
        //   (e) a `bs` row's stack runs the SAME validStack gate as the
        //       world `cs` rows: a type the version cannot name is corrupt —
        //       an interior must not be a value-gate-free lane into the run
        //       (count 0..STACK_MAX is legal on both, an empty cell is a
        //       cell);
        //   (f) one building named twice: the second group would silently
        //       overwrite the first in the apply loop.
        {
            const std::string body = strip(20);
            const auto put = [&](const std::string& b, const char* name) {
                const std::filesystem::path p = upgDir / name;
                std::ofstream o(p, std::ios::binary | std::ios::trunc);
                o << b;
                return p;
            };

            const std::filesystem::path v20Path = put(body, "old_v20.apoc");
            SaveState v20s;
            check(saveRead(v20Path, v20s),
                  "v20 file (no partial-interior block) parses");
            check(v20s.interiorBuildings.empty(),
                  "v20→v21: absent interior block reads at its default");

            // …and the affirmative twin: a v21 file WITH its block parses.
            // Without this the version gate is only pinned from the
            // reject side — a gate that refuses every v21 file would pass
            // every `!saveRead` above while the whole format went dead.
            {
                SaveState okS;
                check(saveRead(put(strip(21), "honest_v21.apoc"), okS),
                      "a full v21 file (with its block) parses");
            }

            std::string missing = body;
            const auto  hdAt     = missing.find('\n');
            missing.replace(0, hdAt, "apoc-save " + std::to_string(21));
            SaveState bad1;
            check(!saveRead(put(missing, "v21_missing_bint.apoc"), bad1),
                  "v21 file missing its bint line rejected");

            // v21 base for the rest: swap `cleared` to name id 0 and hand
            // the SAME id an interior group — a forged file the writer can
            // never emit (one name OR chests, never both).
            std::string both = strip(21);
            const auto  clAt = both.find("cleared ");
            if (clAt != std::string::npos &&
                both.find("bint 0\n") != std::string::npos) {
                // Replace the BLOCK FIRST (it sits later in the file): the
                // cleared line's rewrite changes the string's length, so a
                // pre-computed offset into the block would go stale and land
                // mid-word — which is exactly how the first run forged
                // "cleared 1 bint 1" instead of two clean lines.
                const auto bAt2 = both.find("bint 0\n");
                both.replace(bAt2, 7, "bint 1\nbch 0 0\n");
                const auto clEnd = both.find('\n', clAt);
                both.replace(clAt, clEnd - clAt, "cleared 1 0");
                SaveState bad2;
                check(!saveRead(put(both, "v21_both_lists.apoc"), bad2),
                      "an id in BOTH cleared and the interior block rejected");
            }

            // 900 ≥ INTERIOR_PX: the room is 800 px square, so a chest there
            // cannot belong to any interior the generator makes.
            {
                std::string outside = strip(21);
                const auto  at      = outside.find("bint 0\n");
                if (at != std::string::npos)
                    outside.replace(at, 7,
                                    "bint 1\nbch 5 1\nbchest 900 50 0\n");
                SaveState bad3;
                check(!saveRead(put(outside, "v21_outside.apoc"), bad3),
                      "an interior chest outside the room rejected");
            }
            {
                std::string badType = strip(21);
                const auto  at      = badType.find("bint 0\n");
                if (at != std::string::npos)
                    badType.replace(at, 7,
                                    "bint 1\nbch 5 1\nbchest 100 100 1\n"
                                    "bs 0 999 1 0\n");
                SaveState bad4;
                check(!saveRead(put(badType, "v21_badtype.apoc"), bad4),
                      "a bs row naming an unknown item type rejected");
            }
            // (A zero-count `bs` row is NOT rejected: validStack's own range
            // starts at 0 — an empty cell is a legal cell on the world `cs`
            // rows too, and the interior runs the same gate, no stricter.)
            {
                // The same building claimed twice: the second group would
                // silently overwrite the first in the apply loop, so the
                // file names one interior while carrying two. The second
                // group needs its own `bchest` row — nch=1 promises one.
                std::string dup = strip(21);
                const auto  at  = dup.find("bint 0\n");
                if (at != std::string::npos)
                    dup.replace(at, 7,
                                "bint 2\nbch 5 0\nbch 5 1\n"
                                "bchest 100 100 0\n");
                SaveState bad6;
                check(!saveRead(put(dup, "v21_dup.apoc"), bad6),
                      "a duplicate interior group rejected");
            }
        }

        // v22 raised the wire's value gate for the Book (ItemType 22): the
        // librarian's trade made books a world item — but only as LOOT (no
        // recipe, no shop stock), so an honest v≤21 file can never name one.
        // Three faces of ONE boundary, all on this build's LIVE body with
        // only the `gitem 0` type stamped (positions stay byte-true, so the
        // type row is the ONLY thing that can differ):
        //   (a) a v21 header naming type 22 is REJECTED — by the READER's
        //       own gate (strip(21) would demote a book for the upgrade
        //       fixtures; this face proves a pre-book build refuses 22
        //       instead of reinterpreting it);
        //   (b) v21's OWN newest type — the rattle, 21, dur 0 — still
        //       parses, so no real save from the previous build is rejected
        //       by its successor;
        //   (c) the affirmative twin: the same body under a v22 header with
        //       its book parses — the new gate admits exactly what v21
        //       refused. Payload must ride through unchanged in all three
        //       (2 ground rows, the bleeding pair, the interior block).
        {
            const auto put = [&](const std::string& b, const char* name) {
                const std::filesystem::path p = upgDir / name;
                std::ofstream o(p, std::ios::binary | std::ios::trunc);
                o << b;
                return p;
            };
            const auto stampType = [](std::string s, const std::string& hdr,
                                      int stamp) {
                const auto at = s.find("gitem 0 ");
                if (at != std::string::npos)
                    s.replace(at + 6, 1, std::to_string(stamp));
                const auto hd = s.find("apoc-save ");
                const auto he = s.find('\n', hd);
                s.replace(hd, he - hd, hdr);
                return s;
            };
            const std::string live = strip(SAVE_VERSION); // current body
            // v21 stamps must ride a v21 BODY: strip(21) is what DEMOTES a
            // book for that version (stamping strip(22) would hand the
            // reader a book its gate can't name — that fails for the wrong
            // reason, exactly what the fixtures must never do). The v22
            // face keeps `live`, where strip does NOT demote (that's the
            // point of the new gate).
            const std::string v21base = strip(21);

            SaveState v21bad;
            check(!saveRead(put(stampType(v21base, "apoc-save 21",
                                           static_cast<int>(ItemType::Book)),
                                "v21_book.apoc"),
                            v21bad),
                  "v21 file naming the v22-only Book (22) rejected");
            SaveState v21r;
            const auto rattlePath =
                put(stampType(v21base, "apoc-save 21",
                              static_cast<int>(ItemType::Rattle)),
                    "v21_rattle.apoc");
            check(saveRead(rattlePath, v21r),
                  "v21 file naming its own newest type (rattle 21) parses");
            check(v21r.groundItems.size() == 2 &&
                      v21r.groundItems[0].type == ItemType::Rattle &&
                      v21r.survival.bleedStacks == 2,
                  "v21→v22: rattle row + unchanged payload ride through");

            SaveState v22ok;
            check(saveRead(
                      put(stampType(live, "apoc-save " + std::to_string(22),
                                    static_cast<int>(ItemType::Book)),
                          "v22_book.apoc"),
                      v22ok),
                  "v22 file naming the Book parses (the new gate admits it)");
        }
        std::filesystem::remove_all(upgDir, ec);
    }
    // ── 6. clearAllSaves empties the store ──
    clearAllSaves();
    check(!anySaves(), "anySaves() false after clearAllSaves()");
    check(countExt(".apoc") == 0 && countExt(".png") == 0,
          "no .apoc/.png left in the store");
    std::filesystem::remove(dir, ec); // restore pre-test state (dir gone)

    // ── 7. The OPTIONS file: the slot store's failure-soft rules, the
    //    OPPOSITE lifetime ────────────────────────────────────────────────
    // A preference survives death, new game and load — which is exactly why
    // it must NOT live in this store (a save dies with its run, a setting
    // does not). Same contract as a slot: missing file = defaults, a
    // garbage line keeps THAT field's default instead of poisoning the
    // rest, out-of-range numbers clamp into range, an unknown key is
    // ignored so a newer file cannot reset an older build's settings.
    // Written to a scratch path beside the store, never optionsPath(): this
    // harness must not be able to rewrite a real player's settings, and
    // the artifact is removed like every other one above.
    {
        // Beside the REAL options file (same directory, different name —
        // and NOT `dir / ".."`: the store above was just removed, so that
        // path would not resolve on a filesystem that walks components).
        const std::filesystem::path opt =
            optionsPath().parent_path() / "apoc_options_probe.txt";
        std::filesystem::remove(opt, ec);

        const Options def = loadOptions(opt);
        check(def.master == 100 && def.sfx == 100 && def.amb == 100 &&
                  def.lang == Lang::ZH && def.shake && def.autoPickup &&
                  def.chestMode == CHEST_MODE_AUTO,
              "a missing options file yields every default");

        Options w;
        w.master      = 42;
        w.sfx         = 7;
        w.amb         = 63;
        w.lang        = Lang::EN;
        w.shake       = false;
        w.autoPickup  = false;
        w.chestMode   = CHEST_MODE_PANEL;
        check(saveOptions(opt, w), "saveOptions() writes the file");
        const Options r = loadOptions(opt);
        check(r.master == 42 && r.sfx == 7 && r.amb == 63 &&
                  r.lang == Lang::EN && !r.shake && !r.autoPickup &&
                  r.chestMode == CHEST_MODE_PANEL,
              "…and loadOptions() reads EVERY field back");
        check(!std::filesystem::exists(opt.string() + ".tmp", ec),
              "the write-through temp file is gone (rename, not a leftover)");

        {
            std::ofstream out(opt, std::ios::trunc);
            out << "apoc-options 1\n"
                << "master junk\n"    // unparseable → keep the default
                << "amb -5\n"         // out of range → clamp to 0, not -5
                << "lang abc\n"       // unparseable → keep the default
                << "futurekey 5\n"    // unknown → ignored, not fatal
                << "shake 0\n"
                << "chestmode 2\n";   // out of range → clamp to 1
        }
        const Options g = loadOptions(opt);
        check(g.master == 100 && g.sfx == 100 && g.amb == 0,
              "a garbage value keeps that field's default, a range one clamps");
        check(g.lang == Lang::ZH && !g.shake && g.autoPickup &&
                  g.chestMode == CHEST_MODE_PANEL,
              "in-range fields still parse beside the garbage lines");
        std::filesystem::remove(opt, ec);
    }

    if (fails == 0)
        std::printf("[slotstest] PASS (migration, rolling prune to %d, "
                    "bit-exact round-trip, corrupt skipped+deleted, "
                    "v1..v22 upgrades + item-type value gate, "
                    "clearAll emptied the store, options file "
                    "failure-soft)\n",
                    SAVE_MAX_SLOTS);
    else
        std::printf("[slotstest] FAIL (%d check(s) failed)\n", fails);
    window_.close();
    return fails == 0 ? 0 : 1;
}

