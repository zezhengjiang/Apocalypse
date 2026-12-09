#pragma once

#include "config.hpp"    // Dir, Frame, combat constants
#include "items.hpp"     // GroundItem (kill drops), ItemType
#include "survival.hpp"  // (pulled in via items) — damage is returned raw

#include <vector>

// ── Enemies: shambling infected ───────────────────────────────────────
// Deterministically strewn across the world at generation time (same map
// every run). Safe districts hold none at all, normal rooms 0..1, hazard
// rooms 1..2 — so danger and loot now tell the same story.
//
// AI (updateEnemies):
//   • ROOM-ENTRY ALERT: the instant the player's room index changes (a door
//     crossing), every ALIVE zombie physically located in the newly-entered
//     room is alerted and chases. This is the ONLY attraction event — there
//     is no per-frame sight check any more;
//   • on every room change ALL alerted zombies are released first, then the
//     new room's zombies are alerted — one code path, which automatically
//     covers "leave the room" and "enter Safe district" releases (Safe
//     districts spawn no zombies, so that alert set is empty);
//   • while the player stays in the same room, nothing new is attracted
//     (standing or moving alike); an alerted zombie keeps chasing the
//     player's live position along the dominant axis, colliding with walls
//     exactly like the player does, until the next room change;
//   • RATTLE DIVERSION: while an alerted body's divertTimer > 0 (see
//     Enemy::divertTimer, stamped by Game::throwRattle) the chased
//     position is the RINGING POINT instead of the player, it stands on
//     that point once it arrives, and its contact damage is refused — a
//     body staring at a noise is not biting anyone. The timer runs down
//     every frame and the chase resumes on expiry; a heavy body
//     (enemyFallsForRattle) reads straight through the stamp and keeps
//     coming at you. Runtime-only: a load mid-ring frees every body;
//   • ROOM-LOCKED: a zombie can never enter another room — its whole
//     collision box is kept inside the room it currently occupies (anchor
//     room), so chasing AND wandering both stop flush at the threshold,
//     doorways included (zombies 无法去其他房间);
//   • NEVER steps into a Safe district (havens are literal safe havens),
//     and a player standing in a Safe district takes no contact damage —
//     the doorway is not a loophole;
//   • contact → ENEMY_DAMAGE every ENEMY_ATTACK_CD s regardless of the
//     alert state (a wandering zombie that bumps into you still bites; the
//     cooldown/mercy-window logic is unchanged), but only when no wall sits
//     between the two centres (no sniping through the door rim);
//   • PENETRATION CAP: a step may not deepen this-axis box overlap into the
//     player past ENEMY_PLAYER_MAX_OVERLAP — a zombie stops at the body's
//     edge (and keeps biting there, `touching` still fires), while a step
//     that reduces an already-larger overlap (player walked in) is always
//     allowed, so neither side can ever trap the other inside it;
//   • otherwise wanders idly (deterministic per-enemy RNG).
//
// `alerted` derives purely from player movement + room geometry — no time
// decay, no random rolls — so the bit-identical-simulation promise holds.
// It is NOT serialized: save slots stay byte-for-byte identical.
//
// NIGHT (darkness() > 0, passed as `night` to updateEnemies): the chased
// step is × NIGHT_ENEMY_SPEED_MULT and the FIRST-contact mercy window is ×
// NIGHT_FIRST_HIT_MULT (bitOnce tracks whether this zombie has bitten once,
// so the 0.6 s repeat cadence never scales). Both lerp on darkness() — the
// alert/room-lock rules above are day-night INVARIANT: entering a room still
// wakes exactly that room's zombies and nothing else, alert never decays
// while the player stays, and every box stays locked to its anchor room.
//
// BODY TYPES (see enemyVariant below): the same AI drives three bodies —
// the baseline shambler, the fast/frail runner and the slow/heavy brute.
// Their speed, health, bite damage and drawn scale all derive from the id,
// so the variant costs no serialized field and a room can be read at a
// glance without changing a single alert or room-lock rule.
//
// Animation reuses the player's 4-dir × 3-frame walk set — see
// drawEntities() (game_render.cpp) for the per-body tint that makes them read
// as infected.
struct Enemy {
    unsigned id = 0;          // deterministic seed (spawn + drops)
    float    x = 0.f, y = 0.f; // sprite anchor: box [x±halfW] × [y, y+drawH]
    float    hp = 0.f;
    bool     alive = false;

    // Room-entry alert (runtime-only, never written to disk): set exclusively
    // by the release-then-alert block at the top of updateEnemies().
    bool     alerted = false;

    // Has this zombie landed its first bite? (runtime-only, NOT serialized
    // — same policy as `alerted`, the erec line is untouched). Gates the
    // NIGHT first-contact mercy shrink: a load hands every zombie a fresh
    // "unbitten" flag, i.e. the next approach gets the mercy window exactly
    // like a freshly spawned one — never affects the 0.6 s repeat cadence.
    bool     bitOnce = false;

    // Did this zombie land a bite THIS frame? Cleared for every enemy at the
    // top of updateEnemies and set only when contact damage is actually
    // applied. Runtime-only like the two flags above: it is the bridge that
    // lets Game turn a brute/elite bite into a bleeding wound without
    // changing updateEnemies' float return (and every existing harness).
    bool     bitThisFrame = false;

    Dir      dir   = Dir::Down;   // same animation state model as Player
    Frame    frame = Frame::Idle;
    float    animTimer = 0.f;
    bool     stepToggle = false;
    bool     moving = false;

    float    attackCd = 0.f;  // countdown to the next hit on the player
    float    hitFlash = 0.f;   // red flash while damaged (seconds left)
    // Bear-trap hold. Runtime-only (never serialized): a load re-arms the
    // body as if freshly spawned, exactly like `alerted`/`bitOnce`. While
    // > 0 the body neither moves nor bites (see updateEnemies' stun gate).
    float    stunTimer = 0.f;
    // ── Rattle diversion (runtime-only, never serialized — same policy as
    //    `alerted`/`stunTimer`, so a load mid-ring frees every body exactly
    //    like a fresh spawn). Game::throwRattle stamps every ALIVE+ALERTED
    //    body in the thrower's room with the ringing point and
    //    RATTLE_DIVERT_SEC; updateEnemies then walks it THERE instead of to
    //    the player and refuses its contact damage for as long as the
    //    timer lasts. The stamp is a fact about the WORLD (the can is
    //    ringing over there), not about this body's intent, so a heavy may
    //    carry one — enemyFallsForRattle is checked at READ time and a
    //    brute/elite keeps chasing and biting regardless. ──
    float    divertTimer = 0.f; // seconds of ringing left (0 = not diverted)
    float    divertX = 0.f, divertY = 0.f; // where the noise IS (centre)
    float    wanderTimer = 0.f;
    int      wanderC = 0;       // idle direction held between rng rolls
    int      wanderR = 0;       //   (roll sets both, timer keeps them stable)
    unsigned rng = 1;           // xorshift state, seeded from id
};

// Fill `out` with this run's enemies (cleared first). Deterministic.
void generateEnemies(std::vector<Enemy>& out);

// ── Midnight horde ──────────────────────────────────────────────────
// A horde night is the midnight INTO days 10/20/… — day WIN_DAYS (30) is
// the victory instead, so a winning run meets exactly two. Pure, so the
// night harness pins the schedule without a window.
inline bool isHordeNight(int day) {
    return day > 0 && day < WIN_DAYS && day % HORDE_EVERY_DAYS == 0;
}

// How many rank-and-file infected arrive (the elite is always +1).
inline int hordeCount(int day) {
    const int step = day / HORDE_EVERY_DAYS - 1; // day 10 → 0
    return HORDE_BASE_COUNT + HORDE_COUNT_PER_STEP * (step < 0 ? 0 : step);
}

// The elite marker rides the enemy ID's top bit, NOT a new field: ids are
// already serialized, so an elite survives save/load with no format bump,
// and every normal id is masked to 31 bits at generation (below) so the
// bit can never appear by chance. maxHp is derived, so a wounded elite
// keeps its identity down to 1 HP.
constexpr unsigned ELITE_ID_BIT = 0x80000000u;
inline bool isEliteId(unsigned id) { return (id & ELITE_ID_BIT) != 0; }

// ── Infected body types (see config.hpp for the shares and the cap) ─────
// The THREE body types are derived from the serialized id alone, exactly like
// the elite bit: no Enemy field, no save bump, and a loaded corpse keeps the
// body it died with. The mixer is a pure avalanche (two multiply-xor rounds),
// not the world hash, so the table lives in this header where the tests can
// walk it without linking enemy.cpp.
enum class EnemyVariant { Shambler, Runner, Brute };

inline unsigned enemyVariantRoll(unsigned id) {
    unsigned x = id ^ 0x9E3779B9u;
    x ^= x >> 16;
    x *= 0x7FEB352Du;
    x ^= x >> 15;
    x *= 0x846CA68Bu;
    x ^= x >> 16;
    return x % 100u;
}

// The elite is its own silhouette (bigger, crimson, ×6 HP); it reports the
// Shambler variant so callers can switch on this without special-casing it.
inline EnemyVariant enemyVariant(unsigned id) {
    if (isEliteId(id))
        return EnemyVariant::Shambler;
    const unsigned roll = enemyVariantRoll(id);
    if (roll < static_cast<unsigned>(ENEMY_RUNNER_CHANCE_PCT))
        return EnemyVariant::Runner;
    if (roll < static_cast<unsigned>(ENEMY_RUNNER_CHANCE_PCT +
                                     ENEMY_BRUTE_CHANCE_PCT))
        return EnemyVariant::Brute;
    return EnemyVariant::Shambler;
}

inline float enemySpeedMul(unsigned id) {
    switch (enemyVariant(id)) {
        case EnemyVariant::Runner: return ENEMY_RUNNER_SPEED_MULT;
        case EnemyVariant::Brute:  return ENEMY_BRUTE_SPEED_MULT;
        default:                   return 1.f;
    }
}

// Walk-cycle cadence: > 1 flips the step frames faster, < 1 slower. The
// cadence is FRAME_DURATION / enemyGaitMul(id), so 1.0 is bit-identical to
// the pre-variant cadence and the shambler keeps the old animation exactly.
// Presentation only — it never touches the chase step, the attack cadence or
// the RNG, so two runs with the same inputs still animate and simulate alike.
inline float enemyGaitMul(unsigned id) {
    if (isEliteId(id))
        return 1.f; // the boss's size is its tell, not a hurried stride
    switch (enemyVariant(id)) {
        case EnemyVariant::Runner: return ENEMY_RUNNER_GAIT_MULT;
        case EnemyVariant::Brute:  return ENEMY_BRUTE_GAIT_MULT;
        default:                   return 1.f;
    }
}

// How far one connect shoves this body, as a multiple of ENEMY_KNOCKBACK.
// The elite has its own weight class and barely moves; the shambler stays at
// exactly 1.0 so the baseline recoil is byte-identical to pre-variant play.
inline float enemyKnockbackMul(unsigned id) {
    if (isEliteId(id))
        return HORDE_ELITE_KNOCKBACK_MULT;
    switch (enemyVariant(id)) {
        case EnemyVariant::Runner: return ENEMY_RUNNER_KNOCKBACK_MULT;
        case EnemyVariant::Brute:  return ENEMY_BRUTE_KNOCKBACK_MULT;
        default:                   return 1.f;
    }
}

// How many bleeding stacks one landed bite leaves. Only the heavy bodies
// wound: a brute opens one, the elite two, the other two never do. An elite
// reports Shambler through enemyVariant(), so the elite check MUST come
// first, exactly like the stat helpers.
inline int enemyBleedStacks(unsigned id) {
    if (isEliteId(id))
        return ENEMY_ELITE_BLEED_STACKS;
    return enemyVariant(id) == EnemyVariant::Brute ? ENEMY_BRUTE_BLEED_STACKS
                                                   : 0;
}

// Does this body SHY AWAY from a burning patch? The light bodies — shamblers
// and runners — refuse to step into fire and walk around it; the HEAVY bodies
// (brute and the elite) march straight through and pay the burn, so the
// molotov's answer to "a brute is coming" is the thing you most want to stop
// keeps coming. An elite reports Shambler through enemyVariant(), so the
// elite check MUST come first — exactly like the stat helpers above.
//
// The partition itself is enemyIsHeavyBody — ONE rule, two field tricks read
// it (fire is marched through, a thrown rattle is ignored), so "the heavy
// bodies shrug off what you throw at them" can never be true for one tool
// and false for the other by accident.
inline bool enemyIsHeavyBody(unsigned id) {
    if (isEliteId(id))
        return true;
    return enemyVariant(id) == EnemyVariant::Brute;
}

inline bool enemyFearsFire(unsigned id) { return !enemyIsHeavyBody(id); }

// Does this body FALL FOR a thrown rattle? The mirror of enemyFearsFire on
// the same partition: shamblers and runners turn and walk to the ringing
// point, while a brute or an elite keeps coming at YOU — the outdoor kit's
// second tool that the heavy bodies simply refuse to be fooled by.
inline bool enemyFallsForRattle(unsigned id) { return !enemyIsHeavyBody(id); }

// Sum the wounds opened this frame. The enemy step marks `bitThisFrame` on
// every body that actually applied contact damage; this is the one place
// that turns those marks into Survival input, so the product path and the
// harness read the same rule.
inline int bleedStacksFromBites(const std::vector<Enemy>& enemies) {
    int n = 0;
    for (const Enemy& e : enemies)
        if (e.alive && e.bitThisFrame)
            n += enemyBleedStacks(e.id);
    return n;
}

// ── Bear traps ──────────────────────────────────────────────────────────
// A placed trap is a GroundItem (so the existing save `gitem` line carries it
// unchanged); only the trigger test is new. Returns true when `trap` catches
// `e`, and in that case applies TRAP_DAMAGE + TRAP_STUN_SEC to the body. The
// caller owns the consequences: the trap is consumed, and a body driven to
// 0 HP is killed/dropped through spawnCorpseLoot. Pure geometry, no RNG, so
// the harness can pin it without a window.
bool trapSnaps(const GroundItem& trap, Enemy& e, float halfW, float drawH);

// The ONE corpse-loot rule. playerAttack and a lethal bear trap both call
// this, so the night material table, the body-type column and the elite
// bundle can never diverge between "killed by you" and "killed by a trap".
// `night` is darkness() at the moment of death; `drawH` centres the drops.
void spawnCorpseLoot(const Enemy& e, std::vector<GroundItem>& drops,
                     float night, float drawH);

inline float enemyDamageMul(unsigned id) {
    return enemyVariant(id) == EnemyVariant::Brute
               ? ENEMY_BRUTE_DAMAGE_MULT
               : 1.f;
}

// One scale for both drawing and the health-bar/cull offsets, so the brute
// reads larger without a second special case in the renderer. The elite
// keeps its 1.4 from the horde block.
inline float enemyDrawScale(unsigned id) {
    if (isEliteId(id))
        return HORDE_ELITE_SCALE;
    return enemyVariant(id) == EnemyVariant::Brute ? ENEMY_BRUTE_SCALE : 1.f;
}

inline float enemyMaxHp(unsigned id) {
    if (isEliteId(id))
        return ENEMY_HP * HORDE_ELITE_HP_MULT;
    switch (enemyVariant(id)) {
        case EnemyVariant::Runner: return ENEMY_HP * ENEMY_RUNNER_HP_MULT;
        case EnemyVariant::Brute:  return ENEMY_HP * ENEMY_BRUTE_HP_MULT;
        default:                   return ENEMY_HP;
    }
}

// Spawn the horde for `day` around the player: rank-and-file on a ring in
// the player's room (clamped into its walkable interior) plus one elite,
// ALL alerted from birth so the pack converges instead of waiting for a
// room change. Deterministic in (day, room, player position in that room)
// — the ring depends only on the former, the elite's bearing on the
// latter — so the same horde night at the same spot is the same fight on
// every run. Appends; caller passes the live enemy list.
// Not called in Safe districts or indoors: those two states DENY the
// event (the caller says so).
void spawnHorde(std::vector<Enemy>& out, float playerX, float playerY,
                int day);

// ── Airdrop guards ────────────────────────────────────────────────────────
// The daily crate is not left unattended: every drop OUTSIDE a Safe district
// is watched by AIRDROP_GUARD_COUNT sentries. Three pieces, all pure, all
// derived — nothing here is a new field and nothing here is a new save row:
//
//   airdropGuarded(day)    FALSE when the crate lands inside a Safe district.
//                          Havens hold NO bodies at all (generateEnemies'
//                          own rule, and a promise the world already makes
//                          to the player), so a crate landing there must not
//                          break it. Those days are the free drops — that is
//                          what a haven MEANS.
//   airdropGuardId(day, i) the i-th sentry's id: a hash of (day, i) re-rolled
//                          until enemyVariant() reads Brute. The id IS the
//                          body — every stat derives from it — so the heavy
//                          identity costs no field, exactly like the elite
//                          bit. No marker bit is used on purpose: generated
//                          ids fill all 31 available bits, so ANY spare bit
//                          would also flip ordinary zombies (and every old
//                          save carrying one) into sentries. Identity is the
//                          EXACT id instead, which is also why a killed
//                          sentry — a corpse that keeps this id — can never
//                          be posted twice.
//   spawnAirdropGuards     appends the posts that are missing from `out`
//                          (never duplicates a body already there), stands
//                          them on an arc opened into the room from the
//                          crate's corner, and appends NOTHING on a haven
//                          day. Positions come from the day's hash alone, so
//                          the same day posts the same pack everywhere.
//   airdropGuardsLeft      how many of today's sentries are still ALIVE, as
//                          counted from the enemy list alone: 0 before the
//                          pack is revealed (the lazy spawn has not run),
//                          the full pack while they stand, counting down to
//                          0 as they die. Both surfaces that say "guarded"
//                          read THIS number — the compass suffix and the
//                          map's red ring — so they can never disagree, and
//                          a cleared crate stops advertising its own fight.
//                          Same exact-id identity as the spawn: corpses keep
//                          their ids, so "killed" can never read as "posted
//                          again", and a haven day reads 0 even if some
//                          other body somehow carried the day's id.
//
// They are born ALERTED — a sentry that must be woken up is not guarding —
// and from that frame on they are ordinary bodies: room-locked, released and
// re-alerted by the room-entry rule, struck by the same combat, dropping the
// same corpse loot. No enemy rule is special-cased for them.
bool airdropGuarded(int day);
unsigned airdropGuardId(int day, int i);
void spawnAirdropGuards(std::vector<Enemy>& out, int day);
int airdropGuardsLeft(const std::vector<Enemy>& enemies, int day);

// One frame of AI for every enemy within SIM_RANGE of the player (far ones
// freeze — they cost a distance check and nothing else). `roomChanged` is
// true on the frame the player's room index changed; `roomR`/`roomC` is the
// room entered (clamped room indices, same convention as districtAtPx).
// The room-change block runs BEFORE the range skip, so a release reaches
// every zombie. Returns the TOTAL damage the player took this frame; the
// caller subtracts it from Survival and drives the hurt flash.
// Safe-district players always yield 0.
// `night` = Game::darkness() ∈ [0,1]: scales the step by
// NIGHT_ENEMY_SPEED_MULT and the unbitten first-contact mercy by
// NIGHT_FIRST_HIT_MULT (1 + dark × (mult − 1) — day path bit-identical).
// There is NO default: a daylight caller passes `0.f` and says so.
// `danger` = nightDangerMul(days survived): a bounded, days-driven multiplier
// on the same chased step.
// `lit` = the lantern is UP this frame — the same burnGate(darkness,
// torchHeld) predicate the light pool and the fuel bar read, so the three can
// never disagree about "is it lit". While it is up EVERY moving zombie is
// faster (TORCH_NIGHT_SPEED_MULT), chasers and wanderers alike: the light
// used to be pure upside — a wider view for a fuel bar that cost nothing to hold — so this is the reason you
// sometimes shut it. Scaled by `night`, so dusk's edge is free and midnight
// costs the whole 1.10; at night = 0 the factor is exactly 1.0 like every
// other knob here, and no product frame can light a torch in daylight
// (burnGate already requires darkness past the floor).
//
// `firePatches` = the LIVE burning molotov patches this frame (Game filters
// groundItems_ through firePatchCircle). A fire-FEARING body (enemyFearsFire
// — the light bodies) refuses a step whose result would ENTER a patch it is
// not already in, so fire actually changes the AI instead of only ticking
// HP: chasers walk the boundary and round the corner, wanderers stand until
// their roll rerolls. A body ALREADY in a patch moves freely (fire never
// traps its own victim — same rule as the player-body gate), and the heavy
// bodies ignore the list entirely and pay the burn. Geometry comes from the
// ONE shared boxTouchesCircle, so the avoided circle is the drawn circle.
//
// `divert*` fields (no parameter — they ride on the bodies themselves): an
// alerted body carrying divertTimer > 0 walks to (divertX, divertY) instead
// of to the player, stands on it once within RATTLE_ARRIVE_PX, and applies
// NO contact damage until the timer runs out. The countdown is decremented
// here, before the movement decision, exactly like stunTimer, so the frame
// that hits 0 already resumes the chase (deterministic, not dt-dependent).
// enemyFallsForRattle gates the whole thing at read time: a heavy body with
// a stamp still chases and still bites, so the immunity does not depend on
// the one caller that writes the field. Fire avoidance above applies to the
// diverted step unchanged — a fire-shy body walks the noise AROUND a patch.
//
// NONE OF THE FOUR HAS A DEFAULT, ON PURPOSE. The first two used to, and the
// only PRODUCT call site simply never passed `night` — so the whole night buff
// (speed ×1.3, first-hit mercy ×0.5) was dead in the shipped game while every
// harness passed it explicitly and stayed green. A default turned a missing
// argument into a silent behaviour change. Now forgetting one is a compile
// error: a daylight caller must write `0.f, 1.f, false` and mean it.
float updateEnemies(std::vector<Enemy>& enemies,
                    float playerX, float playerY,
                    float halfW, float drawH, float dt,
                    bool roomChanged, int roomR, int roomC,
                    float night, float danger, bool lit,
                    const std::vector<GroundItem>& firePatches);

// ── Danger escalation (pure, bounded) ───────────────────────────────────
// How much harder the chase gets for a run that has SURVIVED `days` days.
// Day 1..DANGER_GRACE_DAYS returns exactly 1.0 (the early game is untouched,
// bit-for-bit); after that it climbs DANGER_STEP_PER_DAY per day, capped at
// DANGER_MAX so a long run stays hard instead of becoming impossible.
//
// The cap keeps ENEMY_SPEED × NIGHT_ENEMY_SPEED_MULT × DANGER_MAX below the
// player's sprint, i.e. breaking off a chase always works (enemy.cpp holds
// the static_assert). Pure, so nightSelfTest pins the curve without a window.
inline float nightDangerMul(int days) {
    if (days <= DANGER_GRACE_DAYS)
        return 1.f;
    const float m = 1.f + DANGER_STEP_PER_DAY *
                              static_cast<float>(days - DANGER_GRACE_DAYS);
    return m > DANGER_MAX ? DANGER_MAX : m;
}

// Player melee (Space, cooldown owned by Game): enemies within
// ATTACK_RANGE in the facing half-plane take PLAYER_ATTACK_DMG — except at
// POINT BLANK (centre distance ≤ PLAYER_ATTACK_POINT_BLANK, i.e. the
// zombie is inside the player's body), where the facing gate is skipped:
// the boxes coincide so deeply that any facing counts as "in front".
// Kills (hp ≤ 0) become corpses and may drop loot at their position
// (deterministic per enemy id). Returns the number of enemies hit this swing.
// Step C: `dmg`/`range` are the EQUIPPED weapon's stats (the hotbar slot the
// cursor is on when it holds a Weapon) — pass PLAYER_ATTACK_DMG /
// ATTACK_RANGE for the empty hand.
//
// `night` = Game::darkness() ∈ [0,1]: the corpse table is the ONE thing in
// this game that pays differently after dark. By day a corpse drops food 3
// times in 4; at night it ALWAYS drops, and what it drops is a CRAFTING
// material (the five that feed every recipe), so "fight at night" is the way
// to stock the bandage/torch/spear lines and "loot by day" stays the way to
// eat. **NO DEFAULT ON PURPOSE** — a defaulted night hid behind the same
// exact defect as updateEnemies'(now deleted) default: the product call site
// omitted it, every harness passed it explicitly, eleven gates stayed green,
// and the shipped game never saw it. Here omission fails to compile.
int playerAttack(std::vector<Enemy>& enemies, std::vector<GroundItem>& drops,
                 float playerX, float playerY, Dir facing,
                 float drawH, float night,
                 float dmg, float range);
