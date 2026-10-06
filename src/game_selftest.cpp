#include "game.hpp"

#include "district.hpp"
#include "save.hpp"
#include "sprite_selftest.hpp"
#include "survival.hpp"
#include "text_cache.hpp"
#include "ui.hpp"

#include <SFML/System/Err.hpp> // sf::err() — item-texture load failures

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <sstream>
#include <string>

// ── APOC_* self-test harnesses (exit 0 = pass, run before the loop) ─────────
// saveSelfTest / slotsSelfTest / audioSelfTest / collisionSelfTest /
// nightSelfTest — each one is wired to a CTest entry in CMakeLists.txt and
// skips without a display (main.cpp probes first, exits 77).

// ── APOC_SAVE_TEST=1: round-trip the whole run state through a slot ───
// Same env-var pattern as APOC_SELFTEST (sprite_selftest.cpp): run BEFORE
// the window loop and exit with 0 = pass / 1 = fail. The window itself is
// constructed as usual (main() already probed the display). The rolling
// contract itself (prune/migration/corrupt/clear) lives in slotsSelfTest.
int Game::saveSelfTest() {
    int fails = 0;
    const auto fail = [&fails](const char* what) {
        std::printf("[savetest] FAIL: %s\n", what);
        ++fails;
    };

    // 1. Fresh run — rule 1 of the save spec: startRun clears the store
    //    and checkpoints at spawn, so EXACTLY one slot exists afterwards.
    startRun();
    if (listSaves().size() != 1)
        fail("startRun() did not leave exactly the spawn checkpoint slot");

    // 2. Recognizable pattern (an empty world couldn't prove anything).
    if (enemies_.empty() || groundItems_.empty()) {
        std::printf("[savetest] FAIL: empty world (enemies=%zu groundItems=%zu)\n",
                    enemies_.size(), groundItems_.size());
        window_.close();
        return 1;
    }
    const std::size_t groundN = groundItems_.size();
    player_.x += 123.f;
    player_.y -= 45.f;
    survival_.health = 7.5f;
    survival_.hunger.level = 13.f;
    survival_.hunger.saturation = 4.25f;
    inv_.add(ItemType::Water);
    inv_.selected = 3;
    toast_ = "测试 save round-trip";
    toastTimer_ = 1.25f;
    enemies_[0].hp = 11.5f;
    days_ = 42;          // day/night clock (save format v2)
    timeOfDay_ = 0.723f;
    nightWarned_ = true; // dusk-hint latch (save format v3 — the bit a
                         // load MUST restore, or a 21:05 load re-toasts)
    const float wantX = player_.x;
    const float wantY = player_.y;

    // 3. Save — appends a NEW slot (the spawn checkpoint is not overwritten).
    if (!writeNewSlot())
        fail("writeNewSlot() returned false");
    const std::vector<SaveMeta> afterSave = listSaves();
    if (afterSave.size() != 2)
        fail("manual save did not append a second slot");
    // The NEWEST slot is what loadRun()/PAUSE_LOAD resume — read its header.
    const std::filesystem::path path =
        afterSave.empty() ? std::filesystem::path{}
                          : std::filesystem::path(afterSave.front().slotPath);
    if (!path.empty()) {
        std::ifstream in(path, std::ios::binary);
        std::string header;
        std::getline(in, header);
        if (header != "apoc-save " + std::to_string(SAVE_VERSION))
            fail("save header is not the current version");
    }

    // 4. Scramble the in-memory run so a successful load can only have come
    //    from the file. (startRun() checkpoints at spawn — rule 1 — which
    //    would clobber the very save under test in step 3, so mutate
    //    directly instead.)
    player_.x = -1.f;
    survival_.health = 1.f;
    inv_ = Inventory{};
    toast_ = "scrambled";
    days_ = 7;
    timeOfDay_ = 0.111f;
    nightWarned_ = false; // scrambled opposite of the saved true

    // 5. Load — loadRun() picks the NEWEST slot (the step-3 save).
    if (!loadRun()) {
        fail("loadRun() returned false");
    } else {
        // 6. Every mutated value must round-trip bit-exactly.
        if (player_.x != wantX)
            fail("player.x did not round-trip");
        if (player_.y != wantY)
            fail("player.y did not round-trip");
        if (survival_.health != 7.5f)
            fail("survival.health did not round-trip");
        if (survival_.hunger.level != 13.f)
            fail("hunger.level did not round-trip");
        if (survival_.hunger.saturation != 4.25f)
            fail("hunger.saturation did not round-trip");
        if (inv_.selected != 3)
            fail("inv.selected did not round-trip");
        // inv_.add(Water) is a mutation too — it must survive as well.
        if (inv_.slots[0].type != ItemType::Water || inv_.slots[0].count != 1)
            fail("hotbar slot (Water) did not round-trip");
        if (toast_ != "测试 save round-trip")
            fail("toast did not round-trip");
        if (enemies_.empty() || enemies_[0].hp != 11.5f)
            fail("enemies[0].hp did not round-trip");
        if (groundItems_.size() != groundN)
            fail("groundItems_.size() did not round-trip");
        if (days_ != 42)
            fail("days did not round-trip");
        if (timeOfDay_ != 0.723f)
            fail("timeOfDay did not round-trip");
        if (nightWarned_ != true)
            fail("nightWarned (v3 latch) did not round-trip");
    }

    // 7. Always clear the whole store when the harness is done.
    clearAllSaves();

    if (fails == 0)
        std::printf("[savetest] PASS (x/y, health, hunger, inv, toast, "
                    "enemy hp, ground items, days/timeOfDay round-tripped "
                    "through a slot; nightWarned v3 latch round-tripped; "
                    "header current version)\n");
    else
        std::printf("[savetest] FAIL (%d check(s) failed)\n", fails);
    window_.close();
    return fails == 0 ? 0 : 1;
}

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
//   5. upgrades — hand-stripped v2/v1 versions of the round-trip slot parse
//      under SAVE_VERSION 3, fields their version predates take SaveState
//      defaults (days/tod/warn), and the next write emits the current
//      header; a version from the future is still rejected;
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
    if (enemies_.empty() || groundItems_.empty()) {
        std::printf("[slotstest] FAIL: empty world (enemies=%zu groundItems=%zu)\n",
                    enemies_.size(), groundItems_.size());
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
    const std::size_t groundN = groundItems_.size();
    player_.x += 123.f;
    player_.y -= 45.f;
    survival_.health = 7.5f;
    survival_.hunger.level = 13.f;
    survival_.hunger.saturation = 4.25f;
    inv_.add(ItemType::Water);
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
    const std::string rtPath = rt.empty() ? std::string{} : rt.front().slotPath;

    player_.x = -1.f; // scramble: only the file can restore these
    survival_.health = 1.f;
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
        check(inv_.selected == 3 &&
                  inv_.slots[0].type == ItemType::Water &&
                  inv_.slots[0].count == 1,
              "inventory round-trip");
        check(toast_ == "测试 slot round-trip", "toast round-trip");
        check(!enemies_.empty() && enemies_[0].hp == 11.5f,
              "enemy hp round-trip");
        check(groundItems_.size() == groundN, "ground items round-trip");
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
                const bool dropWarn = toVersion < 3 && l.rfind("warn ", 0) == 0;
                const bool dropClock = toVersion < 2 &&
                    (l.rfind("days ", 0) == 0 || l.rfind("tod ", 0) == 0);
                if (dropWarn || dropClock)
                    continue; // the lines this version predates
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
        check(saveRead(v2Path, v2s), "v2 file parses under SAVE_VERSION 3");
        check(v2s.days == 42 && v2s.timeOfDay == 0.723f &&
                  v2s.playerX == wantX && v2s.nightWarned == false,
              "v2→v3: clock+player kept, nightWarned defaults false");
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
        check(saveRead(v1Path, v1s), "v1 file parses under SAVE_VERSION 3");
        check(v1s.days == 1 && v1s.timeOfDay == 0.f &&
                  v1s.nightWarned == false && v1s.playerX == wantX &&
                  v1s.toast == "测试 slot round-trip",
              "v1→v3: defaults for days/tod/warn, v1 payload intact");

        // Version above the build still fails gracefully (corrupt-contract).
        const std::filesystem::path v9Path = upgDir / "from_future.apoc";
        {
            std::ofstream o(v9Path, std::ios::binary | std::ios::trunc);
            o << strip(SAVE_VERSION + 1);
        }
        SaveState v9s;
        check(!saveRead(v9Path, v9s), "version > SAVE_VERSION rejected");
        std::filesystem::remove_all(upgDir, ec);
    }

    // ── 6. clearAllSaves empties the store ──
    clearAllSaves();
    check(!anySaves(), "anySaves() false after clearAllSaves()");
    check(countExt(".apoc") == 0 && countExt(".png") == 0,
          "no .apoc/.png left in the store");
    std::filesystem::remove(dir, ec); // restore pre-test state (dir gone)

    if (fails == 0)
        std::printf("[slotstest] PASS (migration, rolling prune to %d, "
                    "bit-exact round-trip, corrupt skipped+deleted, "
                    "v2→v3 + v1→v3 upgrade, clearAll emptied the store)\n",
                    SAVE_MAX_SLOTS);
    else
        std::printf("[slotstest] FAIL (%d check(s) failed)\n", fails);
    window_.close();
    return fails == 0 ? 0 : 1;
}

// APOC_AUDIO_TEST=1 — proves three separate things and says WHICH one broke:
//   (a) every one of the 10 wavs loads (a file problem is always a FAIL),
//   (b) with a device, a play() really reports Playing via getStatus()
//       and the mute flag really gates play(),
//   (c) without a device, Audio disables itself silently (no throw/abort)
//       and play() stays a safe no-op → the run PASSES with a note.
int Game::audioSelfTest() {
    int fails = 0;
    const auto fail = [&fails](const char* what) {
        std::printf("[audiotest] FAIL: %s\n", what);
        ++fails;
    };

    // Mute must start (and end) false — a stray flag would fake (b).
    audio_.setMuted(false);

    // (a) Buffers: independent of any playback device.
    const int want = static_cast<int>(Audio::Sfx::Count);
    if (audio_.loadedCount() != want) {
        std::printf("[audiotest] FAIL: only %d/%d buffers loaded (missing or "
                    "corrupt wav in sounds/)\n",
                    audio_.loadedCount(), want);
        return 1;
    }

    if (!audio_.available()) {
        // (c) No device is a designed-for state, not a defect: buffers are
        // all in, the flag is down, and play() below is a no-op.
        audio_.play(Audio::Sfx::Confirm); // must not throw/abort
        std::printf("[audiotest] %d/%d buffers OK — no playback device, "
                    "audio disabled as designed (PASS)\n",
                    audio_.loadedCount(), want);
        audio_.setMuted(false);
        return 0;
    }

    // (b) Real device → playback and gating must be observable.
    audio_.play(Audio::Sfx::Confirm);
    if (!audio_.isPlaying(Audio::Sfx::Confirm))
        fail("play(Confirm) but getStatus() never reported Playing");

    // Muted play() must be a no-op. Fail has NOT been played yet anywhere in
    // this harness, so "not playing" right after the call proves the muted
    // play never started it (checking a voice the smoke loop below already
    // started would be reading a leftover, not a gating failure).
    audio_.setMuted(true);
    audio_.play(Audio::Sfx::Fail);
    if (audio_.isPlaying(Audio::Sfx::Fail))
        fail("muted play() started a sound");
    audio_.setMuted(false);

    // …and unmuting restores playback for real.
    audio_.play(Audio::Sfx::Fail);
    if (!audio_.isPlaying(Audio::Sfx::Fail))
        fail("unmuted play() did not start the sound");

    if (audio_.muted())
        fail("muted() still true after setMuted(false)");

    // Smoke: touch every voice (any throw or crash would abort the harness).
    for (int i = 0; i < want; ++i)
        audio_.play(static_cast<Audio::Sfx>(i));

    std::printf("[audiotest] %d/%d buffers, device present, playback and "
                "mute gating OK\n",
                audio_.loadedCount(), want);
    audio_.setMuted(false); // leave the flag clean, whatever happened above
    return fails == 0 ? 0 : 1;
}

// ── APOC_COLLISION_TEST=1: contact-combat regression in a fixed scene ──
// Same env-var pattern as the other harnesses (exit 0 = pass): runs BEFORE
// the window loop, then exits. One scene, two reported bugs, eight checks:
//   part 1 — an ALERTED zombie walking straight down at a stationary
//            player must stop with this-axis box overlap ≤
//            ENEMY_PLAYER_MAX_OVERLAP while STILL touching, so the bites
//            keep landing (the "walks inside me and bites inescapably" half);
//   part 2 — a zombie centred in the player's body must take a hit even
//            with the player facing away (the "and I can't hit back" half);
//   gates  — facing (outside the point-blank radius), range and wall are
//            re-checked so the fix can never have *deleted* those gates.
// The scene is wall-probed at start-up, so a future map change that puts a
// wall (or a Safe district) under the lane fails loudly instead of
// silently proving nothing.
int Game::collisionSelfTest() {
    int fails = 0;
    const auto check = [&fails](bool ok, const char* what) {
        std::printf("[collision] %-4s %s\n", ok ? "OK" : "FAIL", what);
        if (!ok) ++fails;
    };

    const float halfW = sprites_.halfWidth();
    const float drawH = sprites_.drawHeight();

    // Fixed scene: player at the CENTRE of room (0,0) — player x is the
    // box CENTRE, y its TOP. The zombie starts 140 px directly above and
    // walks straight down (dx = 0 → vertical is the dominant axis every
    // frame), so penetration is measured as the boxes' y-overlap.
    constexpr float kPX = 400.f;        // room(0,0) centre = player x
    constexpr float kPY = 400.f;        // player box top
    constexpr float kEY = kPY - 140.f;  // zombie box top at t=0
    constexpr float kDt = 1.f / 60.f;
    constexpr int   kSteps = 120;       // simulated 2.0 s

    // 1. Scene verification: whole approach lane (both box edges included)
    //    wall-free, and the district must not be Safe (a Safe district
    //    zeroes contact damage and part 1 would prove nothing).
    int probes = 0, clear = 0;
    for (float y = kEY; y <= kPY + drawH; y += 16.f)
        for (const float sx : {kPX - halfW, kPX, kPX + halfW}) {
            ++probes;
            if (!isWallAt(sx, y))
                ++clear;
        }
    check(probes == clear, "scene lane is wall-free");
    const District& dist = district(0, 0);
    check(dist.tag != DistrictTag::Safe, "scene district is not Safe");

    // 2. Part 1 — approach under the cap, bites still land at contact.
    //    Alerted, mercy-windowed exactly like generateEnemies() would; the
    //    roomChange=false keeps the release-then-alert block out of it.
    Enemy foe;
    foe.id = 0xC0FFEEu;
    foe.x = kPX;
    foe.y = kEY;
    foe.hp = ENEMY_HP;
    foe.alive = true;
    foe.alerted = true;
    foe.attackCd = ENEMY_FIRST_HIT_DELAY;
    foe.rng = foe.id | 1u;
    std::vector<Enemy> foes{foe};
    std::vector<GroundItem> drops;

    float damage = 0.f, maxOv = 0.f;
    for (int i = 0; i < kSteps; ++i) {
        damage += updateEnemies(foes, kPX, kPY, halfW, drawH, kDt,
                                /*roomChanged=*/false, 0, 0);
        const float ov = std::min(kPY + drawH, foes[0].y + drawH) -
                         std::max(kPY, foes[0].y);
        maxOv = std::max(maxOv, ov);
    }
    std::printf("[collision] part1: max penetration %.1f px (cap %.1f), "
                "bites taken %.1f dmg in %d steps\n",
                static_cast<double>(maxOv),
                static_cast<double>(ENEMY_PLAYER_MAX_OVERLAP),
                static_cast<double>(damage), kSteps);
    check(maxOv <= ENEMY_PLAYER_MAX_OVERLAP + 0.01f,
          "penetration never exceeds ENEMY_PLAYER_MAX_OVERLAP");
    check(damage > 0.f, "bites still land while zombie is pressed against player");

    // 3. Part 2 — zombie centred inside the body, player facing AWAY.
    foes[0].x = kPX;
    foes[0].y = kPY;
    foes[0].hp = ENEMY_HP;
    foes[0].alive = true;
    int hits = playerAttack(foes, drops, kPX, kPY, Dir::Up, drawH);
    std::printf("[collision] part2: hits=%d (centred zombie, facing away)\n", hits);
    check(hits >= 1, "point-blank: centred zombie is hittable facing away");

    // 4a. Facing gate must still reject OUTSIDE the point-blank radius:
    //     zombie 100 px below (in ATTACK_RANGE=110, out of 28), dot < 0.
    foes[0].y = kPY + 100.f;
    foes[0].hp = ENEMY_HP;
    hits = playerAttack(foes, drops, kPX, kPY, Dir::Up, drawH);
    check(hits == 0, "facing gate intact outside point-blank radius");

    // 4b. Range gate: facing toward it, but centre distance 150 > 110.
    foes[0].y = kPY + 150.f;
    foes[0].hp = ENEMY_HP;
    hits = playerAttack(foes, drops, kPX, kPY, Dir::Down, drawH);
    check(hits == 0, "range gate intact");

    // 4c. Wall gate: room (0,0)/(0,1) wall band is x ∈ [784, 800). A player
    //     centred at 760 and a zombie centred at 810 sit 50 px apart — in
    //     range, in front — but the midpoint (785, 186) is on the wall and
    //     OFF the door slot (door y-band is [320, 480); box top 150 →
    //     centre y 186, deliberately outside it).
    foes[0].x = 810.f;
    foes[0].y = 150.f;
    foes[0].hp = ENEMY_HP;
    hits = playerAttack(foes, drops, 760.f, 150.f, Dir::Right, drawH);
    check(hits == 0, "wall gate intact");

    if (fails == 0)
        std::printf("[collision] PASS (8 checks: lane, district, cap, bites, "
                    "point-blank, facing, range, wall)\n");
    else
        std::printf("[collision] FAIL (%d check(s) failed)\n", fails);
    window_.close();
    return fails == 0 ? 0 : 1;
}
