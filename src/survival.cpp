#include "survival.hpp"

#include <algorithm>

void applySafeHeal(Survival& s, float dt, float night) {
    if (s.dead() || s.health >= MC_HP_MAX)
        return;
    // Night shortens the rest interval (× NIGHT_SAFE_HEAL_MULT at midnight,
    // smooth on darkness() like every other night gameplay knob). night = 0
    // evaluates to SAFE_HEAL_INTERVAL exactly (×1.0), so the daylight tick is
    // the same float as before; safeTimer keeps accumulating across dusk, so
    // the speed-up slides in instead of popping at 21:00.
    const float interval =
        SAFE_HEAL_INTERVAL * (1.f + night * (NIGHT_SAFE_HEAL_MULT - 1.f));
    s.safeTimer += dt;
    while (s.safeTimer >= interval) {
        s.safeTimer -= interval;
        if (s.health < MC_HP_MAX)
            s.health = std::min(MC_HP_MAX, s.health + 1.f); // 5 display units
    }
}

void addExhaustion(McMeter& m, float amount) {
    m.exhaustion += amount;
    // MC: exhaustion ≥ 4.0 → subtract 4, consume 1 saturation (never below
    // 0), else 1 hunger point. Loop because one frame can cross several
    // ticks (e.g. a 6.0 regen cost).
    while (m.exhaustion >= MC_EXHAUST_TICK) {
        m.exhaustion -= MC_EXHAUST_TICK;
        if (m.saturation > 0.f)
            m.saturation = std::max(0.f, m.saturation - 1.f);
        else
            m.level = std::max(0.f, m.level - 1.f);
    }
    // Saturation never exceeds the (possibly just-lowered) food level.
    m.saturation = std::min(m.saturation, m.level);
}

void updateSurvival(Survival& s, float sprintMeters, float dt) {
    if (s.dead())
        return; // frozen at 0; the caller transitions to GameState::Dead

    // ── Exhaustion from movement: sprint only (walking is free) ──
    if (sprintMeters > 0.f) {
        const float e = MC_EXHAUST_SPRINT * sprintMeters;
        addExhaustion(s.hunger, e);
        addExhaustion(s.thirst, e); // thirst mirrors the same rule set
    }

    // ── Natural regeneration: vanilla FoodData.tick runs an if/else-if
    //    chain on ONE shared counter, so exactly one path is active:
    //    • fast "saturation boost": hunger == 20 && saturation > 0 →
    //      1 HP / 0.5 s, cost min(saturation, 6) exhaustion
    //      (6.0/HP → 1.5 saturation/HP in steady state);
    //    • slow natural regen: hunger ≥ 18 → 1 HP / 4 s, 6.0 exhaustion.
    //    The two must never stack — running both at full hunger healed
    //    twice and double-drained the meters. The shared timer carries
    //    across a fast→slow switch (vanilla quirk included) and, like
    //    vanilla, never banks while at full health. ──
    const bool fastRegen =
        s.hunger.level >= MC_FOOD_MAX && s.hunger.saturation > 0.f;
    if (s.health >= MC_HP_MAX) {
        s.regenTimer = 0.f; // vanilla resets its counter at full health
    } else if (fastRegen) {
        s.regenTimer += dt;
        while (s.regenTimer >= MC_BOOST_INTERVAL) {
            s.regenTimer = 0.f; // vanilla: tick fires → heal → counter = 0
            const float heal = std::min(s.hunger.saturation, 6.f) / 6.f;
            s.health = std::min(MC_HP_MAX, s.health + heal);
            addExhaustion(s.hunger, heal * MC_REGEN_EXHAUST); // 6.0/HP
        }
    } else if (s.hunger.level >= MC_REGEN_FOOD_MIN) {
        s.regenTimer += dt;
        while (s.regenTimer >= MC_REGEN_INTERVAL) {
            s.regenTimer = 0.f;
            s.health = std::min(MC_HP_MAX, s.health + 1.f);
            addExhaustion(s.hunger, MC_REGEN_EXHAUST);
            addExhaustion(s.thirst, MC_REGEN_EXHAUST);
        }
    } else {
        s.regenTimer = 0.f; // hunger < 18: no path active → counter resets
    }

    // ── Starvation (Normal difficulty): food = 0 → 1 HP / 4 s,
    //    stopping at 1 HP — starving alone never kills ──
    if (s.hunger.level <= 0.f) {
        s.starveTimer += dt;
        while (s.starveTimer >= MC_STARVE_INTERVAL) {
            s.starveTimer -= MC_STARVE_INTERVAL;
            if (s.health > MC_STARVE_FLOOR_HP)
                s.health = std::max(MC_STARVE_FLOOR_HP, s.health - 1.f);
        }
    } else {
        s.starveTimer = 0.f;
    }

    // ── Dehydration: the thirst meter's empty end must COST something, or
    //    the blue bar is decoration and every Water item is a pure gain.
    //    Same Normal-difficulty rule as starvation, on the thirst meter:
    //    1 HP per interval down to the floor — dehydration alone never
    //    kills either. Both meters empty → both timers tick independently. ──
    if (s.thirst.level <= 0.f) {
        s.dehydrateTimer += dt;
        while (s.dehydrateTimer >= MC_DEHYDRATE_INTERVAL) {
            s.dehydrateTimer -= MC_DEHYDRATE_INTERVAL;
            if (s.health > MC_DEHYDRATE_FLOOR_HP)
                s.health = std::max(MC_DEHYDRATE_FLOOR_HP, s.health - 1.f);
        }
    } else {
        s.dehydrateTimer = 0.f;
    }
}

VigilResult keepVigil(Survival& s, bool night) {
    const float cost = night ? VIGIL_NIGHT_COST : VIGIL_DAY_COST;
    const float heal = night ? VIGIL_NIGHT_HEAL : VIGIL_DAY_HEAL;

    // All-or-nothing checks BEFORE any meter moves: a refusal leaves the
    // whole Survival struct untouched.
    if (s.health > MC_HP_MAX - heal)
        return VigilResult::TooHealthy;
    if (s.hunger.level < cost)
        return VigilResult::TooHungry;
    if (s.thirst.level < cost)
        return VigilResult::TooThirsty;

    // Direct meter spend (not addExhaustion): the vigil's price is stated in
    // hunger/thirst POINTS on screen, so it must take exactly that many.
    // Lowering the level can invalidate the hidden saturation buffer, which
    // is clamped back under the new ceiling like every other spend path.
    s.hunger.level = std::max(0.f, s.hunger.level - cost);
    s.hunger.saturation = std::min(s.hunger.saturation, s.hunger.level);
    s.thirst.level = std::max(0.f, s.thirst.level - cost);
    s.thirst.saturation = std::min(s.thirst.saturation, s.thirst.level);

    s.health = std::min(MC_HP_MAX, s.health + heal);
    return VigilResult::Ok;
}
