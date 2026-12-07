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

// ── Workshop bench: target + action ─────────────────────────────────────
// Same reach square as every other interaction (player box vs station box,
// both grown by ITEM_PICKUP_TOL), recomputed every frame. Only interiors of
// kind WORKSHOP have a station; everywhere else this is a cheap no-op.
void Game::updateWorkbenchTarget() {
    workbenchNear_ = false;
    if (inBuilding_ < 0 || inBuilding_ >= static_cast<int>(buildings_.size()))
        return;
    const Building& bd = buildings_[static_cast<std::size_t>(inBuilding_)];
    float wx = 0.f, wy = 0.f;
    if (!buildingWorkbenchSpot(bd.kind, bd.layout, wx, wy))
        return;
    const float l = player_.x - sprites_.halfWidth();
    const float r = player_.x + sprites_.halfWidth();
    const float t = player_.y;
    const float b = player_.y + sprites_.drawHeight();
    const float bl = wx - WORKBENCH_HALF - ITEM_PICKUP_TOL;
    const float bt = wy - WORKBENCH_HALF - ITEM_PICKUP_TOL;
    const float br = wx + WORKBENCH_HALF + ITEM_PICKUP_TOL;
    const float bb = wy + WORKBENCH_HALF + ITEM_PICKUP_TOL;
    workbenchNear_ = l < br && r > bl && t < bb && b > bt;
}

// E at the bench. Returns true whenever the press was CONSUMED — a refusal
// still answers the verb, so the input chain never falls through to "use
// selected" and drinks a medkit while the player meant to repair.
bool Game::useWorkbench() {
    if (!workbenchNear_)
        return false;
    switch (repairSelectedWeapon(inv_)) {
        case RepairResult::Ok: {
            const ItemDef& d = itemDef(inv_.slots[inv_.selected].type);
            const char* nm = lang_ == Lang::ZH ? d.nameZh : d.nameEn;
            toast_ = (lang_ == Lang::ZH ? std::string("修理完成：") + nm
                                        : std::string("Repaired: ") + nm);
            toastTimer_ = 1.6f;
            audio_.play(Sfx::Confirm, 1.f);
            break;
        }
        case RepairResult::AlreadyFull:
            toast_ = lang_ == Lang::ZH ? "这件武器状态良好"
                                       : "That weapon is already in good shape";
            toastTimer_ = 1.4f;
            audio_.play(Sfx::Fail, 1.f);
            break;
        case RepairResult::NoParts:
            toast_ = lang_ == Lang::ZH ? "需要 1 个金属零件"
                                       : "Need 1 Metal Parts";
            toastTimer_ = 1.4f;
            audio_.play(Sfx::Fail, 1.f);
            break;
        case RepairResult::NotWeapon:
        case RepairResult::Nothing:
        default:
            toast_ = lang_ == Lang::ZH ? "先在快捷栏选中一件武器"
                                       : "Select a weapon in the hotbar first";
            toastTimer_ = 1.4f;
            audio_.play(Sfx::Fail, 1.f);
            break;
    }
    return true;
}

// ── Shop counter: target + barter action ───────────────────────────────
// Same reach square as every other interaction. Only SHOP interiors have a
// counter; everywhere else this is a cheap no-op. The offer itself is
// regenerated from the building (position hash + condition), so the counter
// never advertises a deal it cannot honour.
void Game::updateShopTarget() {
    shopNear_ = false;
    if (inBuilding_ < 0 || inBuilding_ >= static_cast<int>(buildings_.size()))
        return;
    const Building& bd = buildings_[static_cast<std::size_t>(inBuilding_)];
    float sx = 0.f, sy = 0.f;
    if (!buildingShopCounterSpot(bd.kind, bd.condition, bd.layout, sx, sy))
        return;
    const float l = player_.x - sprites_.halfWidth();
    const float r = player_.x + sprites_.halfWidth();
    const float t = player_.y;
    const float b = player_.y + sprites_.drawHeight();
    const float bl = sx - SHOP_COUNTER_HALF - ITEM_PICKUP_TOL;
    const float bt = sy - SHOP_COUNTER_HALF - ITEM_PICKUP_TOL;
    const float br = sx + SHOP_COUNTER_HALF + ITEM_PICKUP_TOL;
    const float bb = sy + SHOP_COUNTER_HALF + ITEM_PICKUP_TOL;
    shopNear_ = l < br && r > bl && t < bb && b > bt;
}

// E at the counter. Returns true whenever the press was CONSUMED, so a
// refusal never falls through and eats the selected consumable instead.
bool Game::useShopCounter() {
    if (!shopNear_)
        return false;
    if (inBuilding_ < 0 || inBuilding_ >= static_cast<int>(buildings_.size()))
        return true;
    const Building& bd = buildings_[static_cast<std::size_t>(inBuilding_)];
    const ShopTrade t = shopTradeOffer(bd);
    shopTradeReceipt(t, tradeAtShop(inv_, t));
    return true;
}

// The dialogue's T: ONE entry point for BOTH barter NPCs — trader and
// librarian each publish a ShopTrade, and both spend it through the SAME
// atomic tradeAtShop and the SAME receipt as the counter's E (their
// promises point opposite ways, but "spend X, get Y, atomically" reads the
// same on a toast). Kept as its own entry (rather than folded into
// useShopCounter) because the TARGET differs — a building's counter vs the
// survivor standing in front of you.
bool Game::useNpcTrade() {
    if (talkNpcIdx_ < 0 || talkNpcIdx_ >= static_cast<int>(npcs_.size()))
        return false;
    const NPC& n = npcs_[static_cast<std::size_t>(talkNpcIdx_)];
    ShopTrade t = npcTradeOffer(n);
    if (!t.valid)
        t = librarianTradeOffer(n);
    if (!t.valid)
        return false; // a plain survivor: there is no deal to refuse
    shopTradeReceipt(t, tradeAtShop(inv_, t));
    return true;
}

// Toast + sound for one barter outcome. The dialogue box occupies y 520..670
// and the toast paints at y 678 (see drawToast), so a receipt read OVER an
// open dialogue never covers the offer row it confirms.
void Game::shopTradeReceipt(const ShopTrade& t, ShopTradeResult r) {
    const auto itemName = [&](ItemType it) {
        const ItemDef& d = itemDef(it);
        return lang_ == Lang::ZH ? d.nameZh : d.nameEn;
    };
    switch (r) {
        case ShopTradeResult::Ok:
            toast_ = lang_ == Lang::ZH
                         ? std::string("以物易物：") + std::to_string(t.payCount) +
                               " " + itemName(t.pay) + " → " +
                               std::to_string(t.getCount) + " " + itemName(t.get)
                         : std::string("Traded ") + std::to_string(t.payCount) +
                               " " + itemName(t.pay) + " for " +
                               std::to_string(t.getCount) + " " +
                               itemName(t.get);
            toastTimer_ = 1.8f;
            audio_.play(Sfx::Confirm, 1.f);
            break;
        case ShopTradeResult::NoMaterials:
            toast_ = lang_ == Lang::ZH
                         ? std::string("需要 ") + std::to_string(t.payCount) +
                               " 个" + itemName(t.pay)
                         : std::string("Need ") + std::to_string(t.payCount) +
                               " " + itemName(t.pay);
            toastTimer_ = 1.5f;
            audio_.play(Sfx::Fail, 1.f);
            break;
        case ShopTradeResult::NoSpace:
            toast_ = lang_ == Lang::ZH ? "背包已满" : "Inventory full";
            toastTimer_ = 1.5f;
            audio_.play(Sfx::Fail, 1.f);
            break;
        case ShopTradeResult::InvalidOffer:
        default:
            toast_ = lang_ == Lang::ZH ? "柜台不能使用"
                                       : "This counter is out of order";
            toastTimer_ = 1.5f;
            audio_.play(Sfx::Fail, 1.f);
            break;
    }
}

// ── Warehouse salvage press: target + scrap action ────────────────────
// Same reach square as the other stations. The press exists in every
// warehouse condition (a metal press survives the fire), so this checks the
// archetype only. It scraps the SELECTED weapon; the emptied slot is the
// output's home, which is why there is no "bag full" refusal here.
void Game::updateSalvageTarget() {
    salvageNear_ = false;
    if (inBuilding_ < 0 || inBuilding_ >= static_cast<int>(buildings_.size()))
        return;
    const Building& bd = buildings_[static_cast<std::size_t>(inBuilding_)];
    float px = 0.f, py = 0.f;
    if (!buildingSalvageSpot(bd.kind, bd.layout, px, py))
        return;
    const float l = player_.x - sprites_.halfWidth();
    const float r = player_.x + sprites_.halfWidth();
    const float t = player_.y;
    const float b = player_.y + sprites_.drawHeight();
    const float bl = px - SALVAGE_PRESS_HALF - ITEM_PICKUP_TOL;
    const float bt = py - SALVAGE_PRESS_HALF - ITEM_PICKUP_TOL;
    const float br = px + SALVAGE_PRESS_HALF + ITEM_PICKUP_TOL;
    const float bb = py + SALVAGE_PRESS_HALF + ITEM_PICKUP_TOL;
    salvageNear_ = l < br && r > bl && t < bb && b > bt;
}

// E at the press. Like the bench/counter, a refusal still consumes the
// press so it can never fall through and eat the selected item.
bool Game::useSalvagePress() {
    if (!salvageNear_)
        return false;
    const auto itemName = [&](ItemType it) {
        const ItemDef& d = itemDef(it);
        return lang_ == Lang::ZH ? d.nameZh : d.nameEn;
    };
    const ItemStack sel =
        (inv_.selected >= 0 && inv_.selected < HOTBAR_SLOTS)
            ? inv_.slots[static_cast<std::size_t>(inv_.selected)]
            : ItemStack{};
    ItemType material = ItemType::MetalParts;
    int count = 0;
    switch (salvageSelectedWeapon(inv_, material, count)) {
        case SalvageResult::Ok:
            toast_ = lang_ == Lang::ZH
                         ? std::string("拆解：") + itemName(sel.type) + " → " +
                               std::to_string(count) + " " + itemName(material)
                         : std::string("Scrapped ") + itemName(sel.type) +
                               " for " + std::to_string(count) + " " +
                               itemName(material);
            toastTimer_ = 1.8f;
            audio_.play(Sfx::Confirm, 1.f);
            break;
        case SalvageResult::Nothing:
            toast_ = lang_ == Lang::ZH ? "先在快捷栏选中一件武器"
                                       : "Select a weapon in the hotbar first";
            toastTimer_ = 1.4f;
            audio_.play(Sfx::Fail, 1.f);
            break;
        case SalvageResult::NotWeapon:
        default:
            toast_ = lang_ == Lang::ZH ? "拆解台只收武器"
                                       : "The press only takes weapons";
            toastTimer_ = 1.4f;
            audio_.play(Sfx::Fail, 1.f);
            break;
    }
    return true;
}

// ── Chapel vigil: target + altar action ────────────────────────────────
// Same reach square as the other stations. The altar exists in every chapel
// condition (stone survives the fire), so only the archetype is checked.
void Game::updateVigilTarget() {
    vigilNear_ = false;
    if (inBuilding_ < 0 || inBuilding_ >= static_cast<int>(buildings_.size()))
        return;
    const Building& bd = buildings_[static_cast<std::size_t>(inBuilding_)];
    float ax = 0.f, ay = 0.f;
    if (!buildingChapelAltarSpot(bd.kind, bd.layout, ax, ay))
        return;
    const float l = player_.x - sprites_.halfWidth();
    const float r = player_.x + sprites_.halfWidth();
    const float t = player_.y;
    const float b = player_.y + sprites_.drawHeight();
    const float bl = ax - CHAPEL_ALTAR_HALF - ITEM_PICKUP_TOL;
    const float bt = ay - CHAPEL_ALTAR_HALF - ITEM_PICKUP_TOL;
    const float br = ax + CHAPEL_ALTAR_HALF + ITEM_PICKUP_TOL;
    const float bb = ay + CHAPEL_ALTAR_HALF + ITEM_PICKUP_TOL;
    vigilNear_ = l < br && r > bl && t < bb && b > bt;
}

// E at the altar. The night rate comes from the SAME darkness() the world
// renders, so the hint and the charge can never advertise different rates.
// A refusal still consumes the keypress, like the other stations.
bool Game::useChapelVigil() {
    if (!vigilNear_)
        return false;
    const bool night = darkness() > 0.f;
    const int cost = static_cast<int>(night ? VIGIL_NIGHT_COST
                                            : VIGIL_DAY_COST);
    const int heal = static_cast<int>(night ? VIGIL_NIGHT_HEAL
                                            : VIGIL_DAY_HEAL);
    switch (keepVigil(survival_, night)) {
        case VigilResult::Ok:
            toast_ = lang_ == Lang::ZH
                         ? std::string("守夜祈祷：恢复 ") + std::to_string(heal) +
                               " 生命（饥饿 -" + std::to_string(cost) +
                               " / 口渴 -" + std::to_string(cost) + "）"
                         : std::string("Vigil: +") + std::to_string(heal) +
                               " HP (hunger -" + std::to_string(cost) +
                               ", thirst -" + std::to_string(cost) + ")";
            toastTimer_ = 2.0f;
            audio_.play(Sfx::Confirm, 1.f);
            break;
        case VigilResult::TooHealthy:
            toast_ = lang_ == Lang::ZH
                         ? std::string("伤得太轻，守夜会浪费（至少损失 ") +
                               std::to_string(heal) + " 生命）"
                         : std::string("Not hurt enough — the vigil needs at "
                                       "least ") + std::to_string(heal) +
                               " missing HP";
            toastTimer_ = 1.6f;
            audio_.play(Sfx::Fail, 1.f);
            break;
        case VigilResult::TooHungry:
            toast_ = lang_ == Lang::ZH
                         ? std::string("太饿了，无法守夜（需要 ") +
                               std::to_string(cost) + " 饥饿）"
                         : std::string("Too hungry to keep vigil (need ") +
                               std::to_string(cost) + " hunger)";
            toastTimer_ = 1.6f;
            audio_.play(Sfx::Fail, 1.f);
            break;
        case VigilResult::TooThirsty:
            toast_ = lang_ == Lang::ZH
                         ? std::string("太渴了，无法守夜（需要 ") +
                               std::to_string(cost) + " 口渴）"
                         : std::string("Too thirsty to keep vigil (need ") +
                               std::to_string(cost) + " thirst)";
            toastTimer_ = 1.6f;
            audio_.play(Sfx::Fail, 1.f);
            break;
    }
    return true;
}

// ── Clinic triage: target + cot action ─────────────────────────────────
// The same reach square as every other station. Only a clinic has a cot;
// condition never removes it (the cot is furniture, not stock).
void Game::updateTriageTarget() {
    triageNear_ = false;
    if (inBuilding_ < 0 || inBuilding_ >= static_cast<int>(buildings_.size()))
        return;
    const Building& bd = buildings_[static_cast<std::size_t>(inBuilding_)];
    float cx = 0.f, cy = 0.f;
    if (!buildingClinicTriageSpot(bd.kind, bd.layout, cx, cy))
        return;
    const float l = player_.x - sprites_.halfWidth();
    const float r = player_.x + sprites_.halfWidth();
    const float t = player_.y;
    const float b = player_.y + sprites_.drawHeight();
    const float bl = cx - TRIAGE_COT_HALF - ITEM_PICKUP_TOL;
    const float bt = cy - TRIAGE_COT_HALF - ITEM_PICKUP_TOL;
    const float br = cx + TRIAGE_COT_HALF + ITEM_PICKUP_TOL;
    const float bb = cy + TRIAGE_COT_HALF + ITEM_PICKUP_TOL;
    triageNear_ = l < br && r > bl && t < bb && b > bt;
}

// E at the cot. The cost is printed in exact meter points, so the charge is
// the same number the hint advertises. A refusal still consumes the keypress
// (same rule as the other stations) and spends nothing.
bool Game::useClinicTriage() {
    if (!triageNear_)
        return false;
    const int costH = static_cast<int>(TRIAGE_HUNGER_COST);
    const int costT = static_cast<int>(TRIAGE_THIRST_COST);
    switch (treatBleeding(survival_)) {
        case TriageResult::Ok:
            toast_ = lang_ == Lang::ZH
                         ? std::string("诊所处理伤口：止血 +") +
                               std::to_string(static_cast<int>(TRIAGE_HEAL)) +
                               " 生命（饥饿 -" + std::to_string(costH) +
                               " / 口渴 -" + std::to_string(costT) + "）"
                         : std::string("Triage: wound closed, +") +
                               std::to_string(static_cast<int>(TRIAGE_HEAL)) +
                               " HP (hunger -" + std::to_string(costH) +
                               ", thirst -" + std::to_string(costT) + ")";
            toastTimer_ = 2.0f;
            audio_.play(Sfx::Confirm, 1.f);
            break;
        case TriageResult::NotBleeding:
            toast_ = lang_ == Lang::ZH
                         ? "没有流血的伤口"
                         : "No open wound to treat";
            toastTimer_ = 1.6f;
            audio_.play(Sfx::Fail, 1.f);
            break;
        case TriageResult::TooHungry:
            toast_ = lang_ == Lang::ZH
                         ? std::string("太饿了，无法处理伤口（需要 ") +
                               std::to_string(costH) + " 饥饿）"
                         : std::string("Too hungry for triage (need ") +
                               std::to_string(costH) + " hunger)";
            toastTimer_ = 1.6f;
            audio_.play(Sfx::Fail, 1.f);
            break;
        case TriageResult::TooThirsty:
            toast_ = lang_ == Lang::ZH
                         ? std::string("太渴了，无法处理伤口（需要 ") +
                               std::to_string(costT) + " 口渴）"
                         : std::string("Too thirsty for triage (need ") +
                               std::to_string(costT) + " thirst)";
            toastTimer_ = 1.6f;
            audio_.play(Sfx::Fail, 1.f);
            break;
    }
    return true;
}

// ── Interior walls: BK_LAYOUTS authored plans per archetype ────────────────
// Every room keeps the same perimeter and bottom-centre exit, so the controls
// never change between buildings; what changes is the furniture inside. Each
// archetype now authors three arrangements, so even familiar kinds keep opening
// rooms. All plans leave the entry/exit corridor (x≈340..460 at the bottom)
// clear — you can always walk straight back out.
void buildInteriorWalls(int kind, int layout, std::vector<sf::FloatRect>& out) {
    out.clear();
    constexpr float T = WALL_THICK;   // 16
    const float W = INTERIOR_PX;
    const float gapL = (W - INTERIOR_DOOR_W) * 0.5f;
    const float gapR = gapL + INTERIOR_DOOR_W;
    const auto wall = [&](float x, float y, float w, float h) {
        out.emplace_back(sf::Vector2f{x, y}, sf::Vector2f{w, h});
    };

    // Perimeter with the exit gap in the bottom wall.
    wall(0.f, 0.f, W, T);                        // top
    wall(0.f, 0.f, T, W);                        // left
    wall(W - T, 0.f, T, W);                      // right
    wall(0.f, W - T, gapL, T);                   // floor L
    wall(gapR, W - T, W - gapR, T);              // floor R

    const int plan = (layout >= 0 && layout < BK_LAYOUTS) ? layout : 0;
    switch (kind) {
        case BK_HOME:
            if (plan == 0) {
                // The original L: a bedroom behind a spine, entered from
                // the top.
                wall(470.f, 140.f, T, 330.f);
                wall(470.f, 454.f, W - 470.f - T, T);
            } else if (plan == 1) {
                // A hall wall with a doorway, and a bedroom nook below it.
                wall(16.f, 330.f, 300.f, T);
                wall(430.f, 330.f, 354.f, T);
                wall(470.f, 330.f, T, 200.f);
            } else {
                // Studio: one partition across the top with an entry gap in
                // the middle, and a corner nook on the right.
                wall(16.f, 260.f, 300.f, T);
                wall(420.f, 260.f, 364.f, T);
                wall(600.f, 360.f, T, 200.f);
            }
            break;
        case BK_SHOP:
            if (plan == 0) {
                // Two shelf aisles, plus a back stockroom in the top-right
                // with a doorway gap in its left wall (y 120..200).
                wall(120.f, 260.f, 380.f, T);
                wall(120.f, 400.f, 380.f, T);
                wall(590.f, 16.f, T, 104.f);
                wall(590.f, 200.f, T, 100.f);
                wall(590.f, 300.f, 194.f, T);
            } else if (plan == 1) {
                // Three vertical shelf runs and a counter split around the
                // entry, so the shop reads as aisles instead of rows.
                wall(200.f, 120.f, T, 340.f);
                wall(400.f, 120.f, T, 340.f);
                wall(600.f, 120.f, T, 340.f);
                wall(100.f, 520.f, 220.f, T);
                wall(460.f, 520.f, 240.f, T);
            } else {
                // A central island counter with wall shelves on both sides:
                // the shop reads as a floor you can circle, not rows to cross.
                wall(280.f, 300.f, 240.f, 80.f);
                wall(120.f, 120.f, 160.f, T);
                wall(560.f, 120.f, 160.f, T);
                wall(120.f, 480.f, 180.f, T);
            }
            break;
        case BK_CLINIC:
            if (plan == 0) {
                // Three exam bays along the top, two supply counters below.
                wall(240.f, 16.f, T, 190.f);
                wall(560.f, 16.f, T, 190.f);
                wall(100.f, 360.f, 220.f, T);
                wall(480.f, 360.f, 220.f, T);
            } else if (plan == 1) {
                // Four curtained side bays around a central treatment spine.
                wall(16.f, 240.f, 200.f, T);
                wall(584.f, 240.f, 200.f, T);
                wall(16.f, 440.f, 200.f, T);
                wall(584.f, 440.f, 200.f, T);
                wall(390.f, 80.f, T, 240.f);
            } else {
                // Ward: two consultation rooms on the left, an open row of
                // beds on the right behind a short divider.
                wall(16.f, 200.f, 260.f, T);
                wall(16.f, 380.f, 260.f, T);
                wall(420.f, 300.f, T, 160.f);
                wall(600.f, 180.f, 184.f, T);
            }
            break;
        case BK_WAREHOUSE:
            if (plan == 0) {
                // Crate stacks form a loose maze; nothing touches the exit
                // lane.
                wall(140.f, 180.f, 90.f, 70.f);
                wall(560.f, 170.f, 100.f, 60.f);
                wall(160.f, 430.f, 70.f, 80.f);
                wall(580.f, 450.f, 90.f, 90.f);
            } else if (plan == 1) {
                // Two broken crate canyons with a central pallet island.
                wall(120.f, 220.f, 240.f, 60.f);
                wall(440.f, 220.f, 240.f, 60.f);
                wall(120.f, 400.f, 180.f, 60.f);
                wall(500.f, 400.f, 240.f, 60.f);
                wall(340.f, 300.f, 120.f, 40.f);
            } else {
                // Long shelf runs: a central aisle between two pairs of rows,
                // and a back stack that forces a turn instead of a straight
                // line.
                wall(100.f, 160.f, 240.f, 40.f);
                wall(460.f, 160.f, 240.f, 40.f);
                wall(100.f, 340.f, 240.f, 40.f);
                wall(460.f, 340.f, 240.f, 40.f);
                wall(340.f, 80.f, 120.f, 40.f);
            }
            break;
        case BK_WORKSHOP:
            if (plan == 0) {
                // Side shelves and a freestanding central bench.
                wall(80.f, 180.f, 140.f, T);
                wall(580.f, 180.f, 140.f, T);
                wall(250.f, 300.f, 180.f, 60.f);
            } else if (plan == 1) {
                // A U of benches and racks around a top workbench.
                wall(120.f, 200.f, T, 240.f);
                wall(664.f, 200.f, T, 240.f);
                wall(120.f, 440.f, 200.f, T);
                wall(480.f, 440.f, 200.f, T);
                wall(300.f, 120.f, 200.f, 56.f);
            } else {
                // An L of benches in the top-left corner, a parts rack on the
                // right and a low assembly bench across the middle.
                wall(120.f, 120.f, 200.f, T);
                wall(120.f, 120.f, T, 260.f);
                wall(560.f, 120.f, 160.f, T);
                wall(300.f, 420.f, 220.f, 60.f);
            }
            break;
        case BK_CHAPEL:
            if (plan == 0) {
                // Altar block up top, three rows of split pews with a centre
                // aisle.
                wall(340.f, 80.f, 120.f, 40.f);
                for (float y : {300.f, 390.f, 480.f}) {
                    wall(200.f, y, 120.f, T);
                    wall(480.f, y, 120.f, T);
                }
            } else if (plan == 1) {
                // A side altar and three full-width pew rows with side
                // aisles instead of a centre one.
                wall(16.f, 80.f, 180.f, 40.f);
                for (float y : {260.f, 360.f, 460.f})
                    wall(240.f, y, 300.f, T);
            } else {
                // Transept: altar centred at the top, two rows of side
                // chapels, and a clear crossing for the back pews.
                wall(320.f, 80.f, 160.f, 40.f);
                for (float y : {220.f, 340.f}) {
                    wall(120.f, y, 160.f, T);
                    wall(520.f, y, 160.f, T);
                }
            }
            break;
        default:
            break; // perimeter-only fallback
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

    // The archetype/layout owns the partition arrangement (see
    // buildInteriorWalls): the simulation and the renderer read the same
    // rectangles.
    buildInteriorWalls(bd.kind, bd.layout, interiorWalls_);

    // Stand just inside the door, facing up into the room.
    // Stand a step ABOVE the exit mat, so entering never immediately reads as
    // "standing on the door" (E would leave the moment you arrive).
    player_.x = INTERIOR_PX * 0.5f;
    player_.y = INTERIOR_PX - 220.f;
    player_.lastDirC = 0;
    player_.lastDirR = -1;
    player_.moving = false;
    camera_.cx = camera_.tx = INTERIOR_PX * 0.5f;
    camera_.cy = camera_.ty = INTERIOR_PX * 0.5f;
    shakeTime_ = shakeDur_ = shakeMag_ = 0.f; // a new room, a clean camera
    shakeOffX_ = shakeOffY_ = 0.f;

    chestIdx_ = -1;
    talkNpcIdx_ = -1;
    pickupIdx_ = -1;
    workbenchNear_ = false;
    shopNear_ = false;
    salvageNear_ = false;
    vigilNear_ = false;
    triageNear_ = false;
    audio_.play(Sfx::Confirm, 1.f);
    const std::string name = lang_ == Lang::ZH
                                 ? buildingNameZh(bd.kind)
                                 : buildingNameEn(bd.kind);
    // Both sides of the door name the building ("进入 X" / "Entered X"), so a
    // toast read a beat later still says which building the action was
    // about. The condition is dropped from the line: the map and the
    // facade already show stocked/ransacked/burnt in colour and shape.
    toast_ = (lang_ == Lang::ZH ? "进入 " : "Entered ") + name;
    toastTimer_ = 1.2f;
}

void Game::exitBuilding() {
    if (inBuilding_ < 0)
        return;
    const Building& bd = buildings_[static_cast<std::size_t>(inBuilding_)];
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
    shakeTime_ = shakeDur_ = shakeMag_ = 0.f; // snap cleanly, no shake carry-over
    shakeOffX_ = shakeOffY_ = 0.f;
    chestIdx_ = -1;
    talkNpcIdx_ = -1;
    pickupIdx_ = -1;
    workbenchNear_ = false;
    shopNear_ = false;
    salvageNear_ = false;
    vigilNear_ = false;
    triageNear_ = false;
    audio_.play(Sfx::MenuMove, 1.f);
    // The mirror of enterBuilding's line: the toast names the building
    // being left, not just the fact of being outside again.
    const std::string name = lang_ == Lang::ZH
                                 ? buildingNameZh(bd.kind)
                                 : buildingNameEn(bd.kind);
    toast_ = (lang_ == Lang::ZH ? "离开 " : "Exited ") + name;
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
