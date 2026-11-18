#pragma once

#include "config.hpp" // MC_* survival constants

// ── Survival stats — Minecraft Java model, 1:1 ───────────────────────
//
// No per-second decay exists. Actions accumulate EXHAUSTION; every 4.0
// exhaustion consumes 1 saturation (hidden buffer) and then 1 hunger
// point. Only sprinting (0.1/m), attacks, jumps… add exhaustion —
// standing and walking are free, exactly like vanilla.
//
// `thirst` mirrors the hunger mechanics as a second meter (design choice:
// MC has no thirst, but the user picked "same rules as hunger"). It is
// drained by the same sprint exhaustion and its EMPTY end has the same
// consequence as hunger's: dehydration grinds HP toward the 1-HP floor.
// The effects that are MC-specific stay tied to hunger only — the sprint
// gate, natural regeneration and Normal-difficulty starvation.
struct McMeter {
    float level      = MC_FOOD_MAX;
    float saturation = MC_SATURATION0; // hidden; ≤ level, spent first
    float exhaustion = 0.f;            // 0 .. <4 within a tick
};

struct Survival {
    float   health     = MC_HP_MAX;
    McMeter hunger;
    McMeter thirst;

    // Periodic action timers (seconds accumulated since last tick).
    float regenTimer  = 0.f; // natural regeneration, shared by BOTH vanilla
                             // paths (fast 0.5 s at hunger 20 + saturation,
                             // slow 4 s at hunger ≥ 18) — one path per tick,
                             // counter carries across the switch, like
                             // Minecraft's FoodData.tick
    float starveTimer = 0.f; // starvation damage (4 s, food = 0)
    float dehydrateTimer = 0.f; // dehydration damage (4 s, thirst = 0)
    float safeTimer   = 0.f; // safe-zone rest heal (2 s, ×NIGHT_SAFE_HEAL_MULT when dark)
    // Bleeding (brute / elite bites): a stack counter and the drain clock.
    // Unlike the three timers above this state PERSISTS until treated — it is
    // the one wound a save must remember (v16 fields). It ticks toward
    // MC_BLEED_FLOOR_HP, never below, so it can cripple but never kill.
    int     bleedStacks = 0;   // 0..MC_BLEED_MAX_STACKS
    float   bleedTimer  = 0.f; // seconds since the last drain tick

    bool dead() const { return health <= 0.f; }

    // MC: sprint is impossible at hunger ≤ 6 (i.e. needs ≥ 7).
    bool canSprint() const { return hunger.level >= MC_SPRINT_FOOD_MIN; }

    void reset() { *this = Survival{}; }
};

// Advance one frame of the MC survival loop.
// `sprintMeters` = distance actually covered while sprinting this frame
// (0 when walking/idle → zero decay, per vanilla). Call AFTER movement so
// wall-blocked steps don't count, and BEFORE the death check.
void updateSurvival(Survival& s, float sprintMeters, float dt);

// Add exhaustion to a meter and spend every completed 4.0 tick on
// saturation first, then hunger. Exposed for future attack/jump hooks
// and for tests.
void addExhaustion(McMeter& m, float amount);

// Safe-zone rest: +1 internal HP (= 5 display units) per SAFE_HEAL_INTERVAL
// seconds, max MC_HP_MAX, fully independent of the MC hunger rules (you can
// rest back up even while starving or dehydrated — that is what makes a
// shelter a shelter).
// Caller gates it on actually standing in a Safe district and must zero
// safeTimer on exit so no half-charged heal banks across the border.
// `night` = Game::darkness() ∈ [0,1] shortens the interval by
// NIGHT_SAFE_HEAL_MULT at midnight (1 + dark × (mult − 1): the night=0 path
// is bit-identical to the old daylight-only timer).
//
// **NO DEFAULT ON PURPOSE.** It used to default to 0, and the only product
// call site (updateEnemiesStep) simply never passed it — so the whole
// "shelter heals faster after dark" mechanic was dead in the shipped game
// while APOC_NIGHT_TEST drove the free function explicitly and stayed green.
// This is exactly the updateEnemies(night) defect documented in the README's
// maintenance rules: a missing argument must be a compile error, never a
// silent behaviour change. A genuine daylight-only caller (there is none in
// the product) has to say `0.f` and mean it.
void applySafeHeal(Survival& s, float dt, float night);

// ── Chapel vigil: both meters pay for a burst of healing ────────────────
// The altar's one action (see buildingChapelAltarSpot). All-or-nothing:
// the service is refused when the player is too healthy to receive the full
// heal, or when either meter cannot pay the full cost, so a press never
// spends half an offering. `night` selects the cheap/strong candlelit rate
// (true = Game::darkness() > 0). No item and no save field: the price is
// exactly the meters that sprint and natural regeneration also consume.
enum class VigilResult {
    Ok,         // meters paid, health restored
    TooHealthy, // missing HP < the full heal: the offering would be wasted
    TooHungry,
    TooThirsty
};
VigilResult keepVigil(Survival& s, bool night);

// ── Bleeding: a heavy bite leaves a wound that keeps costing HP ────────
// addBleed() is the only way a wound enters the game (Game calls it with
// bleedStacksFromBites after the enemy step). It is idempotent at the cap: a
// fourth brute bite cannot make the wound worse, and the drain clock keeps
// its phase instead of restarting (so the wound cannot be stalled by adding
// more stacks). stopBleeding() is the cure and reports whether it changed
// anything, so a bandage at full HP with no wound is not silently eaten.
void addBleed(Survival& s, int stacks);
bool stopBleeding(Survival& s);

// Clinic triage: both survival meters pay to close the wound without an
// item. All-or-nothing BEFORE any meter moves — no bleeding, too hungry or
// too thirsty all leave Survival untouched. On success the wound is closed
// and TRIAGE_HEAL HP come back (capped at max). This is the clinic's second
// verb and the only reason a player with no dressings can stop the drain.
enum class TriageResult {
    Ok,
    NotBleeding,
    TooHungry,
    TooThirsty
};
TriageResult treatBleeding(Survival& s);
