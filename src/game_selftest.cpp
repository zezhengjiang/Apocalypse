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
#include <string>

// No burning patches: this harness pins contact/penetration with nothing
// alight (fire avoidance lives in APOC_NIGHT_TEST).
static const std::vector<GroundItem> kNoFire;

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
    // World loot lives in CHESTS now, so "the world has something to
    // round-trip" means containers, not floor items (the floor is empty by
    // design until something is dropped).
    if (enemies_.empty() || chests_.empty()) {
        std::printf("[savetest] FAIL: empty world (enemies=%zu chests=%zu)\n",
                    enemies_.size(), chests_.size());
        window_.close();
        return 1;
    }
    // The floor starts EMPTY now (world loot lives in chests), so put one
    // item down before capturing the baseline — otherwise the ground-list
    // round-trip below would compare 0 with 0 and prove nothing.
    groundItems_.push_back({ItemType::Bread, 123.f, 456.f});
    const std::size_t groundN = groundItems_.size();
    player_.x += 123.f;
    player_.y -= 45.f;
    survival_.health = 7.5f;
    survival_.hunger.level = 13.f;
    survival_.hunger.saturation = 4.25f;
    // v16 wound fields: a real, mid-drain wound so a lost pair cannot pass.
    survival_.bleedStacks = 2;
    survival_.bleedTimer = 3.5f;
    inv_.add(ItemType::Water, -1);
    inv_.selected = 3;
    held_ = {ItemType::Plank, 5, 0}; // session UI: NOT in any slot (the
                                     // omission list), so a load must
                                     // land empty-handed — pinned below
    toast_ = "测试 save round-trip";
    toastTimer_ = 1.25f;
    enemies_[0].hp = 11.5f;
    // Loading clamps saved HP into the body's CURRENT range (the variant is
    // derived from the id, so an older save can carry a different max). Pin
    // that here with an out-of-range value on a second, rank-and-file body.
    const std::size_t clampIdx = 1;
    enemies_[clampIdx].id &= ~ELITE_ID_BIT;
    enemies_[clampIdx].hp = enemyMaxHp(enemies_[clampIdx].id) + 5.f;
    const unsigned clampId = enemies_[clampIdx].id;
    // The horde elite's identity is the id's top bit, not a new field, so
    // the existing `erec` line must carry it. Pin that here: a 31-bit
    // parser (or a signed intermediate) would silently demote the elite.
    enemies_.back().id |= ELITE_ID_BIT;
    enemies_.back().hp = 73.5f;
    days_ = 29;          // day/night clock (save format v2) — the LAST day
                         // of a WIN_DAYS run, so the crate finder below
                         // (d <= WIN_DAYS + 1) can still reach this spot
    timeOfDay_ = 0.723f;
    nightWarned_ = true; // dusk-hint latch (save format v3 — the bit a
                         // load MUST restore, or a 21:05 load re-toasts)
    // The airdrop crate must travel with the day the save CLAIMS: startRun
    // left day 1's box on the ground, so re-seat it on day 29 (the day this
    // step saves) and LOOT it. Step 6 then proves both halves of the crate's
    // contract through a real file: exactly one crate after the load, still
    // empty. That is what lets the crate ride the existing v10 chest wire
    // with no field of its own — looting is just the chest's own slots.
    airdropDay_ = 0;
    syncAirdrop(false);
    {
        const sf::Vector2f ap = airdropPos(29);
        for (Chest& c : chests_) {
            if (c.x != ap.x || c.y != ap.y)
                continue;
            for (ItemStack& st : c.slots)
                st = ItemStack{};
        }
    }

    // v21: a PARTIALLY looted interior must ride the same file. Pick the
    // first ENTERED interior (chests exist), strip ONE whole chest, and
    // snapshot what is left — that is the state a v13-only save silently
    // threw away: applySaveState saw `!cleared` and let the lazy generator
    // rebuild the room FULL, so a save made mid-raid came back with the
    // shelf you had already stripped. The wire contract pinned below: the
    // surviving chests return BYTE-identical, and the building stays
    // uncleared (a partial interior is by definition not done).
    int              partialIdx = -1;
    std::vector<int> wantChests; // per chest: count of non-empty slots
    std::vector<int> wantTypes;  // …and a flat (chest,slot,type,count,dur)
    std::vector<int> wantSlotIdx; //    digest of everything still inside
    std::vector<int> wantCounts;
    std::vector<int> wantDurs;
    for (int i = 0; i < static_cast<int>(buildings_.size()); ++i) {
        Building& b = buildings_[static_cast<std::size_t>(i)];
        if (b.cleared)
            continue; // partial = entered AND not fully cleared
        if (b.chests.empty())
            generateBuildingInterior(b,
                b.kind * 7 + i); // the enterBuilding first-visit seed, so
                                  // this IS what a real entry generates
        partialIdx = i;
        for (ItemStack& st : b.chests[0].slots)
            st = ItemStack{}; // the shelf you walked out of, half taken
        for (int ci = 0; ci < static_cast<int>(b.chests.size()); ++ci) {
            int alive = 0;
            for (int si = 0; si < CHEST_SLOTS; ++si) {
                const ItemStack& st =
                    b.chests[static_cast<std::size_t>(ci)]
                        .slots[static_cast<std::size_t>(si)];
                if (st.count <= 0)
                    continue;
                ++alive;
                wantChests.push_back(ci);
                wantTypes.push_back(static_cast<int>(st.type));
                wantSlotIdx.push_back(si);
                wantCounts.push_back(st.count);
                wantDurs.push_back(st.durability);
            }
            (void)alive;
        }
        break;
    }
    if (partialIdx < 0)
        fail("no entered interior available to partial-loot (v21 setup)");
    else if (wantCounts.empty())
        fail("stripping chest 0 left nothing — partial setup proves nothing");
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
        afterSave.empty() ? std::filesystem::path{} : afterSave.front().slotPath;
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
    survival_.bleedStacks = 0;   // scrambled opposite of the saved wound
    survival_.bleedTimer = 0.f;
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
        if (survival_.bleedStacks != 2)
            fail("survival.bleedStacks did not round-trip");
        if (survival_.bleedTimer != 3.5f)
            fail("survival.bleedTimer did not round-trip");
        if (inv_.selected != 3)
            fail("inv.selected did not round-trip");
        // inv_.add(Water) is a mutation too — it must survive as well.
        if (inv_.slots[0].type != ItemType::Water || inv_.slots[0].count != 1)
            fail("hotbar slot (Water) did not round-trip");
        // held_ is NOT in the save: the hand starts empty after a load, no
        // matter what the previous session was dragging (applySaveState's
        // contract — the omission list only holds if the boundary resets).
        if (held_.count != 0)
            fail("held_ (cursor stack) survived a load — session UI leaked");
        if (toast_ != "测试 save round-trip")
            fail("toast did not round-trip");
        if (enemies_.empty() || enemies_[0].hp != 11.5f)
            fail("enemies[0].hp did not round-trip");
        if (enemies_.size() <= clampIdx || enemies_[clampIdx].id != clampId ||
            enemies_[clampIdx].hp != enemyMaxHp(clampId))
            fail("a load did not clamp saved HP to the body's max");
        if (enemies_.empty() || !isEliteId(enemies_.back().id) ||
            enemies_.back().hp != 73.5f)
            fail("elite id bit / hp did not round-trip");
        if (groundItems_.size() != groundN)
            fail("groundItems_.size() did not round-trip");
        if (days_ != 29)
            fail("days did not round-trip");
        if (timeOfDay_ != 0.723f)
            fail("timeOfDay did not round-trip");
        if (nightWarned_ != true)
            fail("nightWarned (v3 latch) did not round-trip");

        // The airdrop crate, through the same file: exactly ONE box (the
        // load pruned nothing and invented nothing), on day 29's pure spot,
        // still EMPTY — a looted crate never refills from a save.
        const sf::Vector2f ap = airdropPos(29);
        int         crates    = 0;
        const Chest* found    = nullptr;
        for (const Chest& c : chests_) {
            for (int d = 1; d <= WIN_DAYS + 1; ++d) {
                const sf::Vector2f p = airdropPos(d);
                if (c.x == p.x && c.y == p.y) {
                    ++crates;
                    found = &c;
                    break;
                }
            }
        }
        if (crates != 1)
            fail("the airdrop crate did not round-trip as exactly one box");
        if (!found || found->x != ap.x || found->y != ap.y)
            fail("the crate sits on the day-29 spot after the load");
        if (found && !found->empty())
            fail("a LOOTED airdrop crate refilled from the save");

        // v21: the PARTIALLY looted interior — the shelf that a v13-only
        // save silently regenerated FULL. Every surviving slot must come
        // back byte-identical (type, count, durability) and the building
        // must stay uncleared; if the interior block ever stops being
        // written or restored, the lazy generator refills chest 0 and this
        // digest no longer matches.
        if (partialIdx >= 0) {
            const Building& b =
                buildings_[static_cast<std::size_t>(partialIdx)];
            if (b.cleared)
                fail("a partial interior came back CLEARED (state lost)");
            std::vector<int> gotChests, gotTypes, gotSlotIdx, gotCounts,
                gotDurs;
            for (int ci = 0; ci < static_cast<int>(b.chests.size()); ++ci)
                for (int si = 0; si < CHEST_SLOTS; ++si) {
                    const ItemStack& st =
                        b.chests[static_cast<std::size_t>(ci)]
                            .slots[static_cast<std::size_t>(si)];
                    if (st.count <= 0)
                        continue;
                    gotChests.push_back(ci);
                    gotTypes.push_back(static_cast<int>(st.type));
                    gotSlotIdx.push_back(si);
                    gotCounts.push_back(st.count);
                    gotDurs.push_back(st.durability);
                }
            const bool same = wantChests == gotChests &&
                              wantTypes == gotTypes &&
                              wantSlotIdx == gotSlotIdx &&
                              wantCounts == gotCounts && wantDurs == gotDurs;
            if (!same)
                fail("a PARTIALLY looted interior refilled (v21 wire broken)");
        }
    }

    // 7. Always clear the whole store when the harness is done.
    clearAllSaves();

    if (fails == 0)
        std::printf("[savetest] PASS (x/y, health, hunger, inv, toast, "
                    "enemy hp, ground items, days/timeOfDay round-tripped "
                    "through a slot; nightWarned v3 latch round-tripped; "
                    "held_ omitted (load lands empty-handed); "
                    "airdrop crate single + still looted; "
                    "header current version)\n");
    else
        std::printf("[savetest] FAIL (%d check(s) failed)\n", fails);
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

    // (a) Buffers: independent of any playback device. Sfx + the two
    //     ambience beds (Sfx::Count + Amb::Count) — a missing bed is as
    //     much an asset-tree defect as a missing one-shot.
    const int want = static_cast<int>(Audio::Sfx::Count) +
                     static_cast<int>(Audio::Amb::Count);
    if (audio_.loadedCount() != want) {
        std::printf("[audiotest] FAIL: only %d/%d buffers loaded (missing or "
                    "corrupt wav in sounds/)\n",
                    audio_.loadedCount(), want);
        return 1;
    }

    if (!audio_.available()) {
        // (c) No device is a designed-for state, not a defect: buffers are
        // all in, the flag is down, and play() below is a no-op.
        audio_.play(Audio::Sfx::Confirm, 1.f); // must not throw/abort
        std::printf("[audiotest] %d/%d buffers OK — no playback device, "
                    "audio disabled as designed (PASS)\n",
                    audio_.loadedCount(), want);
        audio_.setMuted(false);
        return 0;
    }

    // (b) Real device → playback and gating must be observable.
    audio_.play(Audio::Sfx::Confirm, 1.f);
    if (!audio_.isPlaying(Audio::Sfx::Confirm))
        fail("play(Confirm) but getStatus() never reported Playing");

    // Muted play() must be a no-op. Fail has NOT been played yet anywhere in
    // this harness, so "not playing" right after the call proves the muted
    // play never started it (checking a voice the smoke loop below already
    // started would be reading a leftover, not a gating failure).
    audio_.setMuted(true);
    audio_.play(Audio::Sfx::Fail, 1.f);
    if (audio_.isPlaying(Audio::Sfx::Fail))
        fail("muted play() started a sound");
    audio_.setMuted(false);

    // …and unmuting restores playback for real.
    audio_.play(Audio::Sfx::Fail, 1.f);
    if (!audio_.isPlaying(Audio::Sfx::Fail))
        fail("unmuted play() did not start the sound");

    if (audio_.muted())
        fail("muted() still true after setMuted(false)");

    // Smoke: touch every SFX voice (any throw or crash would abort the
    // harness). The beds get their own smoke below — the Sfx enum is the
    // only thing these voices are indexed by.
    const int sfxCount = static_cast<int>(Audio::Sfx::Count);
    for (int i = 0; i < sfxCount; ++i)
        audio_.play(static_cast<Audio::Sfx>(i), 1.f);

    // Ambience contract: start Day, it is the bed; switch to Night, Day
    // stops and Night loops; Amb::Count stops everything. The same-bed
    // call is a no-op (a restart every frame would click forever).
    audio_.ambience(Audio::Amb::Day);
    if (!audio_.isAmbience(Audio::Amb::Day))
        fail("ambience(Day) did not start the day bed");
    audio_.ambience(Audio::Amb::Day);
    if (!audio_.isAmbience(Audio::Amb::Day))
        fail("a repeated ambience(Day) call restarted/stopped the bed");
    audio_.ambience(Audio::Amb::Night);
    if (audio_.isAmbience(Audio::Amb::Day))
        fail("switching beds left the day bed playing");
    if (!audio_.isAmbience(Audio::Amb::Night))
        fail("ambience(Night) did not start the night bed");
    audio_.setMuted(true);
    audio_.ambience(Audio::Amb::Day);
    if (audio_.isAmbience(Audio::Amb::Day))
        fail("muted ambience() started a bed");
    audio_.setMuted(false);
    audio_.ambience(Audio::Amb::Count);
    if (audio_.isAmbience(Audio::Amb::Night) ||
        audio_.isAmbience(Audio::Amb::Day))
        fail("ambience(Count) did not stop the beds");
    // Start-count contract: Day(start) → Day again (no-op) → Night(start)
    // → muted Day (refused) → Count(stop) = exactly TWO real starts. The
    // same-bed call MUST NOT restart the loop (the run drives ambience()
    // every frame; a restart per call would click the bed into stutters).
    if (audio_.ambienceStarts() != 2)
        fail("bed starts counted wrong (a same-bed call restarted a loop)");

    // ── Volume faders (the settings screen's three sliders) ─────────────
    // setVolumes MULTIPLIES the authored per-sound levels, so at 100/100/100
    // a play() is the authored volume and dropping a bus scales exactly the
    // sounds on it. The bed case is the interesting one: ambience() only
    // sets a volume when it STARTS a bed, so a fader moved during a playing
    // loop would be unheard without setVolumes re-voluming in place — that
    // is the whole reason the setter exists beyond the boot call.
    audio_.setVolumes(100.f, 100.f, 100.f);
    audio_.ambience(Audio::Amb::Day);
    audio_.play(Audio::Sfx::Confirm, 1.f);
    const float sfxFull = audio_.voiceVolume(Audio::Sfx::Confirm);
    const float bedFull = audio_.bedVolume(Audio::Amb::Day);
    audio_.setVolumes(100.f, 50.f, 25.f);
    audio_.play(Audio::Sfx::Confirm, 1.f);
    const float sfxHalf = audio_.voiceVolume(Audio::Sfx::Confirm);
    const float bedQuarter = audio_.bedVolume(Audio::Amb::Day);
    if (!(sfxHalf > 0.f && sfxHalf < sfxFull))
        fail("the sfx fader did not scale the next play()");
    if (!(bedQuarter > 0.f && bedQuarter <= bedFull * 0.25f + 0.01f))
        fail("the ambience fader did not re-volume the PLAYING bed in place");
    audio_.setVolumes(100.f, 100.f, 100.f);
    if (!(audio_.bedVolume(Audio::Amb::Day) >= bedFull - 0.01f))
        fail("restoring the faders did not restore the bed volume");
    // master scales BOTH buses: it is a multiplier over sfx and amb, not a
    // fourth independent level.
    audio_.setVolumes(50.f, 100.f, 100.f);
    audio_.play(Audio::Sfx::Confirm, 1.f);
    if (!(audio_.voiceVolume(Audio::Sfx::Confirm) <= sfxFull * 0.5f + 0.01f))
        fail("the master fader is not a multiplier over the sfx bus");
    audio_.setVolumes(100.f, 100.f, 100.f);
    audio_.ambience(Audio::Amb::Count);

    std::printf("[audiotest] PASS %d/%d buffers, device present, playback, "
                "mute gating, ambience bed switching and the three volume "
                "faders OK\n",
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

    // ── Solid world entities (chests + survivors) ──
    // Four rules, and the last two are the ones that bite in practice: a
    // player must not be able to walk THROUGH a container, and must never be
    // wedged if one ends up underneath them (a save loaded on top of a chest,
    // or an entity placed after the fact).
    {
        std::vector<Chest> cs(1);
        cs[0].x = 100.f;
        cs[0].y = 100.f;
        std::vector<NPC> ns;
        check(blockedByWorldEntities(cs, ns, 70.f, 80.f, 110.f, 152.f,
                                     70.f, 80.f, 100.f, 152.f),
              "a step INTO a chest is refused");
        check(!blockedByWorldEntities(cs, ns, 60.f, 80.f, 100.f, 152.f,
                                      60.f, 80.f, 90.f, 152.f),
              "touching the edge is not an overlap");
        check(!blockedByWorldEntities(cs, ns, 110.f, 110.f, 154.f, 182.f,
                                      104.f, 110.f, 148.f, 182.f),
              "already overlapping -> leaving is allowed (never wedged)");
        ns.emplace_back();
        ns.back().x = 300.f;
        ns.back().y = 300.f;
        check(blockedByWorldEntities({}, ns, 280.f, 280.f, 320.f, 352.f,
                                     260.f, 280.f, 300.f, 352.f),
              "a step INTO a survivor is refused");
        check(!blockedByWorldEntities({}, {}, 0.f, 0.f, 40.f, 72.f,
                                      0.f, 0.f, 40.f, 72.f),
              "nothing there -> free movement");

        // …and through the real step function: walk right for 2 s into the
        // chest and stop at its edge.
        Player probe;
        probe.x = 40.f;
        probe.y = 100.f;
        const auto blocked = [&](float l, float t, float r, float b) {
            return blockedByWorldEntities(cs, ns, l, t, r, b,
                                          probe.x - halfW, probe.y,
                                          probe.x + halfW, probe.y + drawH);
        };
        for (int i = 0; i < 120; ++i)
            updateMovement(probe, 1, 0, 1.f / 60.f, halfW, drawH, 1.f, blocked,
                        true);
        check(probe.x + halfW <= cs[0].x + 0.001f,
              "a 2 s walk into the chest stops at its edge");
        check(probe.x > 60.f, "…and it actually moved (not stuck)");
    }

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
    // INTEGER steps, float derived: a float loop counter accumulates error
    // over 2 s of 16-px hops (0.1 is not representable) and the last probe
    // would silently land off-grid — the count must be exact to prove the
    // lane was walked completely.
    constexpr float kProbePitch = 16.f;
    const int ySteps = static_cast<int>(
        (kPY + drawH - kEY) / kProbePitch);
    for (int iy = 0; iy <= ySteps; ++iy) {
        const float y = kEY + static_cast<float>(iy) * kProbePitch;
        for (const float sx : {kPX - halfW, kPX, kPX + halfW}) {
            ++probes;
            if (!isWallAt(sx, y))
                ++clear;
        }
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
        // Daylight baseline, stated explicitly now that the parameters have
        // no defaults: this harness pins contact/penetration, not the night
        // curve or the days escalation (those live in APOC_NIGHT_TEST).
        damage += updateEnemies(foes, kPX, kPY, halfW, drawH, kDt,
                                /*roomChanged=*/false, 0, 0, 0.f, 1.f, false, kNoFire);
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
    int hits = playerAttack(foes, drops, kPX, kPY, Dir::Up, drawH, 0.f,
                             PLAYER_ATTACK_DMG, ATTACK_RANGE);
    std::printf("[collision] part2: hits=%d (centred zombie, facing away)\n", hits);
    check(hits >= 1, "point-blank: centred zombie is hittable facing away");

    // 4a. Facing gate must still reject OUTSIDE the point-blank radius:
    //     zombie 100 px below (in ATTACK_RANGE=110, out of 28), dot < 0.
    foes[0].y = kPY + 100.f;
    foes[0].hp = ENEMY_HP;
    hits = playerAttack(foes, drops, kPX, kPY, Dir::Up, drawH, 0.f,
                              PLAYER_ATTACK_DMG, ATTACK_RANGE);
    check(hits == 0, "facing gate intact outside point-blank radius");

    // 4b. Range gate: facing toward it, but centre distance 150 > 110.
    foes[0].y = kPY + 150.f;
    foes[0].hp = ENEMY_HP;
    hits = playerAttack(foes, drops, kPX, kPY, Dir::Down, drawH, 0.f,
                              PLAYER_ATTACK_DMG, ATTACK_RANGE);
    check(hits == 0, "range gate intact");

    // 4c. Wall gate: room (0,0)/(0,1) wall band is x ∈ [784, 800). A player
    //     centred at 760 and a zombie centred at 810 sit 50 px apart — in
    //     range, in front — but the midpoint (785, 186) is on the wall and
    //     OFF the door slot (door y-band is [320, 480); box top 150 →
    //     centre y 186, deliberately outside it).
    foes[0].x = 810.f;
    foes[0].y = 150.f;
    foes[0].hp = ENEMY_HP;
    hits = playerAttack(foes, drops, 760.f, 150.f, Dir::Right, drawH, 0.f,
                              PLAYER_ATTACK_DMG, ATTACK_RANGE);
    check(hits == 0, "wall gate intact");

    // 4d. Knockback: a connect shoves the victim AWAY from the player. The
    //     zombie sits 60 px above (in front when facing Up) and survives the
    //     hit, so its y must fall by roughly ENEMY_KNOCKBACK and its x must
    //     stay put (the shove is radial, not a teleport).
    foes[0].x = kPX;
    foes[0].y = kPY - 60.f;
    foes[0].hp = ENEMY_HP * 4.f; // survive, so only the nudge moves it
    foes[0].alive = true;
    const float beforeY = foes[0].y;
    const float beforeX = foes[0].x;
    hits = playerAttack(foes, drops, kPX, kPY, Dir::Up, drawH, 0.f,
                        PLAYER_ATTACK_DMG, ATTACK_RANGE);
    check(hits == 1 && foes[0].y < beforeY - ENEMY_KNOCKBACK * 0.5f &&
              std::fabs(foes[0].x - beforeX) < 1.f,
          "a connect knocks the zombie away from the player");

    // 5. Combat-feel requests: hit-stop only ever extends, and a stronger
    //    shake wins while a weaker one cannot cancel it. Pure state, no
    //    rendering — the decay path lives in updateCamera().
    hitStop_ = 0.f;
    addHitStop(HIT_STOP_HIT);
    const bool stopSeeded = hitStop_ == HIT_STOP_HIT;
    addHitStop(HIT_STOP_KILL); // longer request wins
    check(stopSeeded && hitStop_ == HIT_STOP_KILL,
          "hit-stop takes the longer freeze, never the shorter");
    hitStop_ = 0.f;

    shakeMag_ = shakeDur_ = shakeTime_ = 0.f;
    addShake(SHAKE_HIT_MAG, SHAKE_HIT_TIME);
    const bool shakeSeeded =
        shakeMag_ == SHAKE_HIT_MAG && shakeTime_ == SHAKE_HIT_TIME;
    addShake(SHAKE_HIT_MAG * 0.5f, SHAKE_HIT_TIME); // weaker: must not win
    const bool weakIgnored = shakeMag_ == SHAKE_HIT_MAG;
    addShake(SHAKE_HURT_MAG, SHAKE_HURT_TIME);      // stronger: must win
    check(shakeSeeded && weakIgnored && shakeMag_ == SHAKE_HURT_MAG &&
              shakeTime_ == SHAKE_HURT_TIME,
          "shake: stronger request wins, weaker cannot cancel it");
    shakeMag_ = shakeDur_ = shakeTime_ = 0.f;

    if (fails == 0)
        std::printf("[collision] PASS (logic checks: lane, district, cap, "
                    "bites, point-blank, facing, range, wall, knockback, "
                    "combat feel)\n");
    else
        std::printf("[collision] FAIL (%d check(s) failed)\n", fails);
    window_.close();
    return fails == 0 ? 0 : 1;
}

// ── The APOC_* harness dispatch (moved verbatim from run(); game.cpp's
//    ceiling). ONE private member so it can call the private harnesses;
//    -1 = no env var matched, run() keeps booting. Original chain order
//    preserved: sprite first (renders offscreen), APOC_LOAD_TEST last
//    (it writes a slot out). Validation-only family, established pattern.
int Game::harnessDispatch() {
    // FACTORY SETTINGS for every gate: run() has already read options.txt,
    // and a file an interactive session left behind must never steer what a
    // harness pins (walk-over pickup, screen shake, chest looting and the
    // menu language all have default behaviour under test — an English
    // options file would re-render every asserted string). Defaults only,
    // nothing written back. (APOC_LANG is parsed AFTER this dispatch in
    // run(), i.e. never for a gate — the gates assert the ZH defaults.)
    opts_ = Options{};
    lang_ = opts_.lang;
    applyOptions();

    // Offscreen pixel assertions (APOC_SELFTEST=1): render each frame into a
    // RenderTexture with the game's own code path and check aspect/anchors.
    int exitCode = 0;
    if (runSpriteSelfTest(window_, sprites_, playerDir_, exitCode))
        return exitCode;

    // Save round-trip (APOC_SAVE_TEST=1): mutate → save → scramble → load
    // → assert, then exit — the window loop never runs.
    if (const char* st = std::getenv("APOC_SAVE_TEST"); st && *st && *st != '0')
        return saveSelfTest();

    // Sound effects (APOC_AUDIO_TEST=1): buffers, device, playback and mute
    // gating — then exit without entering the main loop.
    if (const char* at = std::getenv("APOC_AUDIO_TEST"); at && *at && *at != '0')
        return audioSelfTest();

    // Contact/penetration regression (APOC_COLLISION_TEST=1): a fixed
    // mini-scene drives updateEnemies/playerAttack directly — the zombie
    // must stop at the penetration cap yet keep biting, and a zombie
    // centred in the player's body must be hittable from any facing.
    if (const char* ct = std::getenv("APOC_COLLISION_TEST"); ct && *ct && *ct != '0')
        return collisionSelfTest();

    // Night gameplay couplings (APOC_NIGHT_TEST=1): chase speed, first-contact
    // mercy (and its non-scaling repeat cadence) and the Safe-zone rest
    // interval, each asserted at noon / dusk / midnight by driving the free
    // functions with an explicit darkness() — no gameplay frame runs.
    if (const char* nt = std::getenv("APOC_NIGHT_TEST"); nt && *nt && *nt != '0')
        return nightSelfTest();

    // Torch pool (task 3e, APOC_TORCH_TEST=1): the two pure radius helpers
    // + the selector — runs BEFORE the window loop like every APOC_* harness.
    if (const char* tt = std::getenv("APOC_TORCH_TEST"); tt && *tt && *tt != '0')
        return torchSelfTest();

    // Debug panel (APOC_DEBUG_TEST=1): the menu row / F1 wiring, its actions'
    // effects and the wrapped-window rules — no window loop needed.
    if (const char* dtt = std::getenv("APOC_DEBUG_TEST"); dtt && *dtt && *dtt != '0')
        return debugSelfTest();

    // Text sharpness contracts (APOC_RENDER_TEST=1): density 1 must stay an
    // exact no-op (the A/B byte-identity gate), denser settings must really
    // rasterize more texels, bounds must stay logical, and density must clamp.
    // The one harness that IS about pixels, so it needs a real font — with no
    // font it returns 77 (SKIP) rather than a fake pass.
    if (const char* rt = std::getenv("APOC_RENDER_TEST"); rt && *rt && *rt != '0')
        return renderSelfTest();

    // Item/loot contracts (APOC_ITEMS_TEST=1): material drop placement by
    // district flavour (determinism + legacy Safe/General rules), the
    // non-consumable E gate, and a save-format-v4 round-trip.
    if (const char* it = std::getenv("APOC_ITEMS_TEST"); it && *it && *it != '0') {
        // Two halves under ONE env var (contentSelfTest split off when the
        // content batch pushed part 1 past 600 lines): sum the results so
        // either half failing fails the test (both are 0/1) — an assertion
        // counts wherever it runs, the split moved text, not coverage.
        // The halves SHARE the window, so the order is written out instead
        // of left to `a + b` (operand order is unspecified): items runs
        // first and leaves the window OPEN — only the content half closes
        // it, on its way out.
        const int items   = itemsSelfTest();
        const int content = contentSelfTest();
        return items + content;
    }

    // Rolling slot store (APOC_SLOTS_TEST=1): legacy migration, the
    // 8-slot prune, full round-trip, corrupt-slot removal and clearAll —
    // then exit without entering the main loop.
    if (const char* sT = std::getenv("APOC_SLOTS_TEST"); sT && *sT && *sT != '0')
        return slotsSelfTest();

    // ── Cross-build save round-trip (APOC_LOAD_TEST=<slot.apoc>): parse the
    //    given slot (parse-only half), apply it to the run, re-snapshot and
    //    write a NEW slot, print its path and exit. Two builds fed the SAME
    //    input file must produce byte-equal payloads — the READ half of save
    //    compatibility across a refactor (the WRITE half is the deterministic
    //    spawn checkpoint: two runs of the same binary yield byte-equal
    //    payloads too, filenames aside). Isolated harness: uses the normal
    //    slot store beside the executable, one slot in → exactly one out.
    //    Validation only, established APOC_* pattern; without the env var
    //    not one line of this runs.
    if (const char* lt = std::getenv("APOC_LOAD_TEST"); lt && *lt) {
        if (!loadSlot(lt)) {
            std::printf("[loadtest] FAIL: could not load %s\n", lt);
            return 1;
        }
        clearAllSaves();
        const std::filesystem::path out = slots::write(savesDir(), makeSaveState());
        if (out.empty()) {
            std::printf("[loadtest] FAIL: could not re-write slot\n");
            return 1;
        }
        std::printf("[loadtest] OK %s\n", out.generic_string().c_str());
        return 0;
    }

    return -1; // nothing matched: boot the real game
}
