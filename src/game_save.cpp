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
        sceneRT_.getTexture().copyToImage().saveToFile(png.string()))
        return true;

    try {
        sf::RenderTexture tmp;
        if (!tmp.resize(sf::Vector2u{static_cast<unsigned>(WIN_W),
                                     static_cast<unsigned>(WIN_H)}))
            return false;
        tmp.setView(sceneView_); // logical 800×800 — same view as the RT path
        tmp.clear(sf::Color(20, 20, 30));
        drawWorld(tmp);
        drawGroundItems(tmp);
        const float psx = (player_.x - camera_.cx) + WIN_W * 0.5f;
        const float psy = (player_.y - camera_.cy) + WIN_H * 0.5f;
        drawEntities(tmp, psx, psy);
        tmp.display();
        return tmp.getTexture().copyToImage().saveToFile(png.string());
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

bool Game::loadSlot(const std::string& slotPath) {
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
    if (s.version >= 10)
        chests_ = std::move(s.chests);
    else
        generateChests(chests_); // v≤9 predates containers: rebuild the map
    // Buildings: regenerate deterministically (same world), then restore the
    // looted flags. We always come back OUTSIDE — a saved interior position has
    // no meaning in the world map (see saveRun's note).
    generateBuildings(buildings_, chests_, npcs_);
    inBuilding_  = -1;
    buildingIdx_ = -1;
    interiorWalls_.clear();
    for (int id : s.clearedBuildings) {
        if (id < 0 || id >= static_cast<int>(buildings_.size()))
            continue; // a save from a different world: ignore, do not crash
        buildings_[static_cast<std::size_t>(id)].chests.clear();
        buildings_[static_cast<std::size_t>(id)].cleared = true;
    }
    enemies_ = std::move(s.enemies);
    lang_ = s.lang;
    days_ = s.days;           // v1 saves keep SaveState's defaults (1 / 0 /
    timeOfDay_ = s.timeOfDay; // — see the version branch in saveRead
    nightWarned_ = s.nightWarned; // v3 latch; v1/v2 keep false = "never warned"

    // Not saved → back to their startup values:
    pickupIdx_ = -1;      // SEED only — recomputed below at the RESTORED
                          // position, like the alert mirror: events run
                          // BEFORE the first update, so leaving -1 would let
                          // a frame-0 E press BOTH burn an item (pickupIdx_
                          // fresh) and eat from the ground pile (updatePickup
                          // recomputing under the cursor) in one press.
    attackNow_ = false;   // no phantom swing on resume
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
    for (Enemy& e : enemies_)
        e.alerted = false;
    // Audio mirror of the restored walk cycle — no phantom footstep on the
    // first frame after Continue (Game-local only, nothing serialized).
    lastStepToggle_ = player_.stepToggle;
    // Camera snaps to the player exactly like startRun does (no sweep-in).
    updateCameraTarget(camera_, player_);
    camera_.cx = camera_.tx;
    camera_.cy = camera_.ty;

    state_ = GameState::Game;
}
