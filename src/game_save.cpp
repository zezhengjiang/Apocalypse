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

// ── Save/continue: the slot-store bridge (snapshot ⇄ run) ───────────────────
// Parse-only (saveRead) vs apply (applySaveState) stays split: a corrupt slot
// can never half-load. Screenshot capture is best-effort — a failed PNG never
// blocks or fails a save.


// ── Save / continue — rolling slot store in <exe dir>/saves/ ───────────

std::filesystem::path Game::savesDir() const {
    // Beside the executable, next to models/ fonts/ shaders/ sounds/ — the
    // same base dir the old save.dat lived in (a save is not an asset, so
    // it stays out of modelsRoot_ itself).
    return modelsRoot_.parent_path() / "saves";
}

std::filesystem::path Game::legacySavePath() const {
    return modelsRoot_.parent_path() / "save.dat";
}

std::filesystem::path Game::optionsPath() const {
    // Beside the executable, next to saves/ — a preference file is not an
    // asset (stays out of modelsRoot_) and not a run (stays out of the slot
    // store, so death/new game/load never touch it).
    return modelsRoot_.parent_path() / "options.txt";
}

void Game::applyOptions() {
    audio_.setVolumes(static_cast<float>(opts_.master),
                      static_cast<float>(opts_.sfx),
                      static_cast<float>(opts_.amb));
}

void Game::persistOptions() {
    if (!saveOptions(optionsPath(), opts_))
        std::cout << "[options] could not write " << optionsPath().generic_string()
                  << " (read-only install?) — settings stay in memory"
                  << std::endl;
}

bool Game::anySaves() const {
    return slots::any(savesDir()); // run() migrated any legacy save.dat already
}

void Game::clearAllSaves() {
    slots::clearAll(savesDir());
}

SaveState Game::makeSaveState() const {
    SaveState s;
    // Player — FLAT: SaveState has no `moving` (recomputed from input).
    s.playerX = player_.x;
    s.playerY = player_.y;
    s.lastDirC = player_.lastDirC;
    s.lastDirR = player_.lastDirR;
    s.dir = static_cast<int>(player_.dir);
    s.frame = static_cast<int>(player_.frame);
    s.animTimer = player_.animTimer;
    s.stepToggle = player_.stepToggle;

    s.survival = survival_;
    s.inv = inv_;

    s.attackCd = attackCd_;
    s.attackFlash = attackFlash_;
    s.hurtFlash = hurtFlash_;
    s.pickupTimer = pickupTimer_;
    s.toastTimer = toastTimer_;
    s.bannerTimer = bannerTimer_;
    s.lastBlockR = lastBlockR_;
    s.lastBlockC = lastBlockC_;
    s.hudAlpha = hudAlpha_;
    s.toast = toast_;

    s.groundItems = groundItems_; // full vector — never a world-gen diff
    s.chests = chests_;           // containers: position + remaining items
    // Buildings are regenerated on load; only "already looted" is stored, so
    // save/reload cannot refill an interior.
    s.clearedBuildings.clear();
    for (int i = 0; i < static_cast<int>(buildings_.size()); ++i)
        if (buildings_[static_cast<std::size_t>(i)].cleared)
            s.clearedBuildings.push_back(i);
    // v21: the OTHER half of an interior's state — every building whose
    // chests exist and still hold something, saved verbatim. A cleared
    // building already travelled as a NAME above; one whose interior has
    // never been generated has nothing to record (the lazy generator owns
    // it until first entry). Without this list a save made mid-raid came
    // back with the stripped shelf RESTORED: chests.empty() && !cleared
    // refires generateBuildingInterior and loots refarm from the file.
    s.interiorBuildings.clear();
    for (int i = 0; i < static_cast<int>(buildings_.size()); ++i) {
        const Building& b = buildings_[static_cast<std::size_t>(i)];
        if (b.cleared || b.chests.empty())
            continue; // emptied (name only) or never entered (regenerate)
        SaveState::Interior g;
        g.id     = i;
        g.chests = b.chests;
        s.interiorBuildings.push_back(std::move(g));
    }
    // Saving from indoors writes the standing position OUTSIDE the door: an
    // interior's coordinates are its own screen, meaningless in the world map.
    if (inBuilding_ >= 0) {
        s.playerX = outX_;
        s.playerY = outY_;
    }
    s.enemies = enemies_;         // full vector, every zombie field
    s.lang = lang_;
    s.days = days_;               // day/night clock (save format v2)
    s.timeOfDay = timeOfDay_;
    s.nightWarned = nightWarned_; // dusk-hint latch (save format v3)
    return s;
}

// ── Screenshot: WORLD view only (no HUD, no pause overlay, no menus) ──
// Preferred: the postfx scene RT — it holds exactly world + loot + sprites
// from the last rendered frame (≤1 frame stale: saves fire during update/
// events, the RT still shows the frame before — fine for a browser card).
// Fallback: postfx off / no frame rendered yet (fresh boot, spawn
// checkpoint) → render the world ONCE into a temp RT right here.
// Failure ⇒ return false: the caller writes the slot WITHOUT a png, the
// browser shows a placeholder. A screenshot NEVER blocks or fails a save.
bool Game::captureSlotShot(const std::filesystem::path& png) {
    std::error_code ec;
    if (sceneRendered_ && sceneRTSize_.x > 0 &&
        sceneRT_.getTexture().copyToImage().saveToFile(png))
        return true;

    try {
        sf::RenderTexture tmp;
        if (!tmp.resize(sf::Vector2u{static_cast<unsigned>(WIN_W),
                                     static_cast<unsigned>(WIN_H)}))
            return false;
        tmp.setView(sceneView_); // logical 800×800 — same view as the RT path
        tmp.clear(sf::Color(20, 20, 30));
        drawWorld(tmp);
        if (inBuilding_ < 0) {
            drawBuildings(tmp);   // structures stand on the ground
            drawDivertPulse(tmp); // rattle's ringing point on the floor
            drawGroundItems(tmp); // world loot under the player sprite
            drawNPCs(tmp);        // survivors stand on the ground like loot
        }
        drawChests(tmp);          // containers hold the world loot (active list)
        const float psx = (player_.x - camera_.cx) + WIN_W * 0.5f;
        const float psy = (player_.y - camera_.cy) + WIN_H * 0.5f;
        drawEntities(tmp, psx, psy);
        tmp.display();
        return tmp.getTexture().copyToImage().saveToFile(png);
    } catch (const std::exception&) {
        return false;
    }
}

bool Game::writeNewSlot() {
    const std::filesystem::path apoc = slots::write(savesDir(), makeSaveState());
    if (apoc.empty())
        return false; // I/O failure: old slots untouched, prune never ran
    std::filesystem::path png = apoc;
    png.replace_extension(".png");
    const bool shot = captureSlotShot(png);
    std::cout << "[slots] wrote " << apoc.filename().generic_string()
              << (shot ? " +shot" : " (no shot)") << std::endl;
    return true; // screenshot is best-effort — see captureSlotShot
}

bool Game::loadSlot(const std::filesystem::path& slotPath) {
    SaveState s;
    // Parse-only first: saveRead validates everything with ZERO game
    // mutation, so a corrupt/hand-edited slot bails out right here with
    // the run exactly as it was.
    if (!saveRead(slotPath, s))
        return false;
    applySaveState(std::move(s)); // the ONLY snapshot → run path
    return true;
}

bool Game::loadRun() {
    const std::vector<SaveMeta> list = listSaves(); // newest first (read-only)
    if (list.empty())
        return false; // no save / every slot corrupt → Game untouched
    return loadSlot(list.front().slotPath);
}

std::vector<SaveMeta> Game::listSaves() const {
    return slots::list(savesDir());
}

void Game::autoSaveIfInRun() {
    if (state_ == GameState::Game || state_ == GameState::Pause)
        writeNewSlot();
}

// The APPLY half of loading (the parse half is saveRead, called by
// loadSlot above): the snapshot already passed strict validation with zero
// mutation, so everything here is a straight copy — Game-local state the
// format omits is re-derived exactly like the old single-slot loadRun.
void Game::applySaveState(SaveState&& s) {
    // Player (dir/frame already range-checked by saveRead).
    player_.x = s.playerX;
    player_.y = s.playerY;
    // A stack on the cursor is session UI (save.hpp's omission list): a
    // load lands in Game with an empty hand, never with the LOADED run's
    // player suddenly carrying the PREVIOUS session's drag.
    held_ = ItemStack{};
    dblClickCell_ = -1; // same contract as every other screen change
    player_.lastDirC = s.lastDirC;
    player_.lastDirR = s.lastDirR;
    player_.dir = static_cast<Dir>(s.dir);
    player_.frame = static_cast<Frame>(s.frame);
    player_.animTimer = s.animTimer;
    player_.stepToggle = s.stepToggle;
    player_.moving = false; // recomputed from input on the next frame

    survival_ = s.survival;
    inv_ = s.inv;
    // ── Task 4 free upgrade v6 → v7 fuel fill: a PRE-BURN save carries the
    //    torch's `dur 0` (v6 parsed that column but had no fuel semantics).
    //    Detection is STATE-based, not version-based (SaveState doesn't
    //    carry the version): count>0 && dur==0 && the ItemDef has a real
    //    lifetime. A v7 file can NEVER produce that state — saveRead rejects
    //    it — and weapons are unreachable here (their count==1 + dur∈1..max
    //    rule applies on every version since v5, so a parsed weapon stack is
    //    always already fuel-valid). Result: old save loads, torch arrives
    //    FULL (exactly the endless torch those builds shipped), next write
    //    stamps it a v7 file — the upgrade completes, no format change.
    for (ItemStack& st : inv_.slots)
        if (st.count > 0 && st.durability == 0 &&
            itemDef(st.type).durability > 0)
            st.durability = itemDef(st.type).durability; // = TORCH_START_DUR

    attackCd_ = s.attackCd;
    attackFlash_ = s.attackFlash;
    hurtFlash_ = s.hurtFlash;
    hitStop_ = 0.f; // presentation state is never carried across a load
    shakeTime_ = shakeDur_ = shakeMag_ = 0.f;
    shakeOffX_ = shakeOffY_ = shakePhase_ = 0.f;
    pickupTimer_ = s.pickupTimer;
    toastTimer_ = s.toastTimer;
    bannerTimer_ = s.bannerTimer;
    lastBlockR_ = s.lastBlockR;
    lastBlockC_ = s.lastBlockC;
    hudAlpha_ = s.hudAlpha;
    toast_ = std::move(s.toast);
    groundItems_ = std::move(s.groundItems);
    // v10 carries chests; a v≤9 file predates them, so regenerate the
    // deterministic container layout instead of leaving the world empty of
    // loot (the same generator startRun uses, so the map matches).
    //
    // CRITICAL: a v≤9 save carried its loot on the FLOOR (groundItems_,
    // just restored above). The v10+ convention moved all room loot into
    // CHESTS, so if we keep those floor items AND regenerate a full chest
    // set, the upgraded world has ~double loot and the floor clutter the
    // change was meant to remove. Drop the old floor items — they are the
    // very loot the chests now hold — before regenerating containers.
    if (s.version >= 10) {
        chests_ = std::move(s.chests);
    } else {
        groundItems_.clear();
        generateChests(chests_); // v≤9 predates containers: rebuild the map
    }
    // Buildings: regenerate deterministically (same world), then restore the
    // looted flags. We always come back OUTSIDE — a saved interior position has
    // no meaning in the world map (see saveRun's note).
    //
    // NPCs MUST be regenerated BEFORE the buildings: Continue from the MAIN
    // MENU runs in a process whose npcs_ is still empty (only startRun ever
    // filled it), so a load made every survivor disappear for the rest of the
    // session — and generateBuildings() was then fed an empty NPC list, which
    // is the wrong collision input for the deterministic layout. The vector is
    // not serialized (positions are deterministic); rebuilding it restores the
    // same world startRun would have made.
    generateNPCs(npcs_);
    generateBuildings(buildings_, chests_, npcs_);
    inBuilding_  = -1;
    buildingIdx_ = -1;
    talkNpcIdx_  = -1; // recomputed on the first Game frame at the new position
    chestIdx_    = -1; // …ditto; a stale index could name a different container
    interiorWalls_.clear();
    for (int id : s.clearedBuildings) {
        if (id < 0 || id >= static_cast<int>(buildings_.size()))
            continue; // a save from a different world: ignore, do not crash
        buildings_[static_cast<std::size_t>(id)].chests.clear();
        buildings_[static_cast<std::size_t>(id)].cleared = true;
    }
    // v21: PARTIALLY looted interiors come back verbatim (their chests are
    // the loot the file was written with). Applied AFTER the cleared list
    // and gated on `!cleared`: the two are mutually exclusive by the
    // writer's construction, and a corrupt file naming an id in both loses
    // to the list — the emptied building stays emptied, never refilled.
    // A v≤20 file has no groups: the empty-chests building above is the one
    // the lazy generator refills on first entry, exactly as those builds did.
    for (const SaveState::Interior& g : s.interiorBuildings) {
        if (g.id < 0 || g.id >= static_cast<int>(buildings_.size()))
            continue; // a save from a different world: ignore, do not crash
        Building& b = buildings_[static_cast<std::size_t>(g.id)];
        if (b.cleared)
            continue;
        b.chests  = g.chests;
        b.cleared = false; // a partial interior is by definition not done
    }
    enemies_ = std::move(s.enemies);
    lang_ = s.lang;
    days_ = s.days;           // v1 saves keep SaveState's defaults (1 / 0 /
    timeOfDay_ = s.timeOfDay; // — see the version branch in saveRead
    // The airdrop crate travels INSIDE chests_ (v10 container wire), so the
    // only thing a load must rebuild is which day it belongs to. Re-seeding
    // airdropDay_ to 0 makes syncAirdrop re-place the crate the clock asks
    // for: a v≤9 file regenerated it above, an older v10+ file simply has
    // none yet, and a file whose crate is still there keeps its contents —
    // a looted box stays looted (sync only fills a MISSING crate).
    airdropDay_ = 0;
    syncAirdrop(false);
    // A horde request is a within-frame hand-off, never run state: a save
    // is written before or after the midnight wrap, so a load must not
    // inherit a pending request from the session it replaced.
    hordePending_ = false;
    nightWarned_ = s.nightWarned; // v3 latch, restored as written — see below
    // WHY THE LATCH IS RESTORED VERBATIM, not re-derived from the clock:
    // it answers "has THIS night already been hinted?", and the clock always
    // travels with it, so a load lands on the very same night the save did
    // (minutes apart at most). Re-deriving from the clock would break that on
    // the 21:00..24:00 stretch of a night whose hint fired early: latch=false
    // plus a clock past MC_DUSK_WARN_END_T would read as "hint still owed" and
    // re-pop the toast for a night the player already saw. The window bound in
    // updateClock already keeps a load outside 20:30..21:00 quiet, which is
    // the only case a restored latch could otherwise have lied about.
    // (APOC_SAVE_TEST pins the round trip: tod 0.723, latch true.)

    // Not saved → back to their startup values:
    pickupIdx_ = -1;      // SEED only — recomputed below at the RESTORED
                          // position, like the alert mirror: events run
                          // BEFORE the first update, so leaving -1 would let
                          // a frame-0 E press BOTH burn an item (pickupIdx_
                          // fresh) and eat from the ground pile (updatePickup
                          // recomputing under the cursor) in one press.
    attackNow_ = false;   // no phantom swing on resume: Space is a single-press
                          // flag, never serialized (save.hpp's omission list),
                          // so a load can't restore a half-queued swing. This
                          // line is the loader's contract, not a repair.
    // Room-entry alert: no phantom alert on Continue — seed the mirror at
    // the RESTORED position (updateGame would otherwise see -1 ≠ current
    // room and fire on the first frame), and drop stale alert flags (the
    // enemies vector survives a load; slots never carry `alerted`).
    lastRoomR_ = std::clamp(static_cast<int>(player_.y / ROOM_PX), 0, ROOMS_N - 1);
    lastRoomC_ = std::clamp(static_cast<int>(player_.x / ROOM_PX), 0, ROOMS_N - 1);
    // Pickup cursor seeded the same way (coords now world-gated by saveRead,
    // so this conversion is defined): standing on loot after Continue shows
    // the highlight AND routes E through the pickup branch — never through
    // useSelected as well, in either event order.
    for (int i = 0; i < static_cast<int>(groundItems_.size()); ++i)
        if (pickupOverlap(player_.x, player_.y, sprites_.halfWidth(),
                          sprites_.drawHeight(), groundItems_[i])) {
            pickupIdx_ = i;
            break;
        }
    for (Enemy& e : enemies_) {
        e.alerted = false;
        // The body type is derived from the id, so a save written before the
        // variant table can map an id to a body with a different max HP (and
        // a future rebalance can do the same). Clamp the stored current HP
        // into the body's range: a load must never leave hp > maxHP.
        e.hp = std::min(e.hp, enemyMaxHp(e.id));
    }
    // Audio mirror of the restored walk cycle — no phantom footstep on the
    // first frame after Continue (Game-local only, nothing serialized).
    lastStepToggle_ = player_.stepToggle;
    // Camera snaps to the player exactly like startRun does (no sweep-in).
    updateCameraTarget(camera_, player_);
    camera_.cx = camera_.tx;
    camera_.cy = camera_.ty;

    state_ = GameState::Game;
}
