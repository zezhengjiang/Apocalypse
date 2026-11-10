#include "game.hpp"

#include "audio.hpp"

using Sfx = Audio::Sfx; // same shorthand the other game_*.cpp files use

#include <algorithm>
#include <cmath>

// ── Buildings: entering, the interior, leaving ─────────────────────────────
// The camera is room-snapped, so an interior is exactly one screen. Entering
// swaps the player's coordinates into that screen's space (0..INTERIOR_PX),
// builds the interior's wall rectangles once, and points the chest code at the
// building's own containers. Leaving restores the door position outside.

std::vector<Chest>& Game::activeChests() {
    if (inBuilding_ >= 0 && inBuilding_ < static_cast<int>(buildings_.size()))
        return buildings_[static_cast<std::size_t>(inBuilding_)].chests;
    return chests_;
}

void Game::updateBuildingTarget() {
    buildingIdx_ = -1;
    if (inBuilding_ >= 0)
        return; // inside: the exit is the interaction, not another door

    // Same reach square as loot / survivors / chests: the player's own box,
    // grown by ITEM_PICKUP_TOL around the building's footprint.
    const float l = player_.x - sprites_.halfWidth();
    const float r = player_.x + sprites_.halfWidth();
    const float t = player_.y;
    const float b = player_.y + sprites_.drawHeight();
    for (int i = 0; i < static_cast<int>(buildings_.size()); ++i) {
        const Building& bd = buildings_[static_cast<std::size_t>(i)];
        const float bl = bd.x - ITEM_PICKUP_TOL;
        const float bt = bd.y - ITEM_PICKUP_TOL;
        const float br = bd.x + BUILDING_W + ITEM_PICKUP_TOL;
        const float bb = bd.y + BUILDING_H + ITEM_PICKUP_TOL;
        if (l < br && r > bl && t < bb && b > bt) {
            buildingIdx_ = i;
            return;
        }
    }
}

void Game::enterBuilding(int idx) {
    if (idx < 0 || idx >= static_cast<int>(buildings_.size()))
        return;
    Building& bd = buildings_[static_cast<std::size_t>(idx)];
    if (bd.chests.empty() && !bd.cleared)
        generateBuildingInterior(bd, bd.kind * 7 + idx); // first visit

    outX_ = player_.x;
    outY_ = player_.y;
    inBuilding_  = idx;
    buildingIdx_ = -1;

    // ── Interior layout, one screen ─────────────────────────────────────
    // Perimeter walls with the exit gap at the bottom centre, plus an L-shaped
    // partition that makes two rooms. Fixed (not random): a house interior
    // reads the same every visit, which is what makes it a place.
    constexpr float T = WALL_THICK;               // 16
    const float W = INTERIOR_PX;
    const float gapL = (W - INTERIOR_DOOR_W) * 0.5f;
    const float gapR = gapL + INTERIOR_DOOR_W;
    interiorWalls_.clear();
    interiorWalls_.emplace_back(sf::Vector2f{0.f, 0.f}, sf::Vector2f{W, T});            // top
    interiorWalls_.emplace_back(sf::Vector2f{0.f, 0.f}, sf::Vector2f{T, W});            // left
    interiorWalls_.emplace_back(sf::Vector2f{W - T, 0.f}, sf::Vector2f{T, W});          // right
    interiorWalls_.emplace_back(sf::Vector2f{0.f, W - T}, sf::Vector2f{gapL, T});       // floor L
    interiorWalls_.emplace_back(sf::Vector2f{gapR, W - T},
                                sf::Vector2f{W - gapR, T});                            // floor R
    // Partition: a vertical spine that stops short of the ceiling, then a
    // cross wall — the corridor along the bottom stays open.
    interiorWalls_.emplace_back(sf::Vector2f{470.f, 140.f}, sf::Vector2f{T, 330.f});
    interiorWalls_.emplace_back(sf::Vector2f{470.f, 454.f},
                                sf::Vector2f{W - 470.f - T, T});

    // Stand just inside the door, facing up into the room.
    // Stand a step ABOVE the exit mat, so entering never immediately reads as
    // "standing on the door" (E would leave the moment you arrive).
    player_.x = W * 0.5f;
    player_.y = W - 220.f;
    player_.lastDirC = 0;
    player_.lastDirR = -1;
    player_.moving = false;
    camera_.cx = camera_.tx = W * 0.5f;
    camera_.cy = camera_.ty = W * 0.5f;

    chestIdx_ = -1;
    talkNpcIdx_ = -1;
    pickupIdx_ = -1;
    audio_.play(Sfx::Confirm, 1.f);
    toast_ = lang_ == Lang::ZH ? "进屋了" : "Inside";
    toastTimer_ = 1.2f;
}

void Game::exitBuilding() {
    if (inBuilding_ < 0)
        return;
    inBuilding_ = -1;
    interiorWalls_.clear();

    // Back out through the door, one step below it, clear of the footprint so
    // the solid building cannot trap us on re-entry.
    player_.x = outX_;
    player_.y = outY_ + 4.f;
    player_.moving = false;
    updateCameraTarget(camera_, player_);
    camera_.cx = camera_.tx;
    camera_.cy = camera_.ty;
    chestIdx_ = -1;
    talkNpcIdx_ = -1;
    pickupIdx_ = -1;
    audio_.play(Sfx::MenuMove, 1.f);
    toast_ = lang_ == Lang::ZH ? "出来了" : "Back outside";
    toastTimer_ = 1.2f;
}

// ── Interior collision: the wall rects plus the containers inside ─────────
bool Game::interiorBlocked(float l, float t, float r, float b,
                           float cl, float ct, float cr, float cb) const {
    const auto hits = [&](float ex, float ey, float ew, float eh) {
        if (!(l < ex + ew && r > ex && t < ey + eh && b > ey))
            return false;
        return !(cl < ex + ew && cr > ex && ct < ey + eh && cb > ey);
    };
    for (const sf::FloatRect& w : interiorWalls_)
        if (hits(w.position.x, w.position.y, w.size.x, w.size.y))
            return true;
    if (inBuilding_ >= 0 && inBuilding_ < static_cast<int>(buildings_.size()))
        for (const Chest& c : buildings_[static_cast<std::size_t>(inBuilding_)].chests)
            if (hits(c.x, c.y, ITEM_BOX, ITEM_BOX))
                return true;
    return false;
}

// After a transfer: a building whose interior holds nothing is CLEARED, which
// is what the save persists (so re-entering cannot refill it).
void Game::refreshBuildingCleared() {
    if (inBuilding_ < 0 || inBuilding_ >= static_cast<int>(buildings_.size()))
        return;
    Building& b = buildings_[static_cast<std::size_t>(inBuilding_)];
    bool any = false;
    for (const Chest& c : b.chests)
        if (!c.empty())
            any = true;
    b.cleared = !any;
}

// Standing on the exit mat (the gap in the bottom wall).
bool Game::onExitMat() const {
    const float gapL = (INTERIOR_PX - INTERIOR_DOOR_W) * 0.5f;
    const float y0 = INTERIOR_PX - 110.f;
    return player_.x + sprites_.halfWidth() > gapL &&
           player_.x - sprites_.halfWidth() < gapL + INTERIOR_DOOR_W &&
           player_.y + sprites_.drawHeight() > y0;
}
