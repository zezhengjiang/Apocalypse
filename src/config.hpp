#pragma once

// ── Constants ──────────────────────────────────────────────────────
// Solid rectangular world of 25×25 rooms; one room = one screen view.
// Only room-border walls exist (plus midpoint doors to neighbours).
constexpr int   ROOMS_N  = 25;                                  // rooms / axis
constexpr float WORLD_PX = static_cast<float>(ROOMS_N) * 800.f; // 20000 px

constexpr unsigned WIN_W   = 800u;
constexpr unsigned WIN_H   = 800u;
constexpr float    ROOM_PX   = 800.f;   // room size = one screen
constexpr float    WALL_THICK = 16.f;
constexpr float    DOOR_WIDTH = 160.f;  // midpoint door opening

constexpr float MOVE_SPEED = 240.f;
constexpr float SPRITE_PX  = 72.f;      // max drawn size of the player sprite;
                                        // art content is scaled UNIFORMLY to fit

// ── Animation ──────────────────────────────────────────────────────
constexpr float FRAME_DURATION = 0.18f; // seconds per animation frame

// ── District banner ────────────────────────────────────────────────
constexpr float BANNER_SHOW  = 3.0f; // visible seconds after entering an area
constexpr float BANNER_FADE  = 0.8f; // fade-out seconds at the end

// ── Autosave ─────────────────────────────────────────────────────────
constexpr float AUTO_SAVE_SEC = 30.f; // periodic autosave while playing

// ── Survival: Minecraft Java, 1:1 ───────────────────────────────────
// Decay is EXHAUSTION-driven (not per-second): standing and normal
// walking cost NOTHING. Sprinting adds 0.1 exhaustion per meter; every
// 4.0 accumulated exhaustion consumes 1 saturation point (hidden buffer,
// starts at 5), then 1 hunger point. Wiki: 1 hunger point (= ½ icon)
// per 40 m of sprint ≈ 7.1 s at 5.612 m/s.
constexpr float MC_HP_MAX         = 20.f;   // 10 hearts
constexpr float MC_FOOD_MAX       = 20.f;   // 10 hunger icons
constexpr float MC_SATURATION0    = 5.f;    // saturation on respawn/create
constexpr float MC_EXHAUST_TICK   = 4.0f;   // exhaustion consumed per point
constexpr float MC_EXHAUST_SPRINT = 0.1f;   // per meter, sprint only (walk = 0)
constexpr float MC_WALK_MPS       = 4.317f; // m/s → converts our px to meters
constexpr float MC_SPRINT_FACTOR  = 1.3f;   // 5.612/4.317 ≈ 1.30009 (err <0.01%)
constexpr float MC_REGEN_INTERVAL = 4.f;    // food ≥ 18: 1 HP per 4 s
constexpr float MC_REGEN_FOOD_MIN = 18.f;
constexpr float MC_REGEN_EXHAUST  = 6.f;    // exhaustion per 1 HP healed
constexpr float MC_STARVE_INTERVAL = 4.f;   // food = 0: 1 HP per 4 s
constexpr float MC_STARVE_FLOOR_HP = 1.f;   // Normal difficulty: stops at 1 HP
// Thirst is our own second meter (MC has none), so its EMPTY end mirrors the
// starvation rule instead of being a decorative bar: 1 HP per interval down to
// the same floor. Both empty → both rules tick. Neither alone can kill.
constexpr float MC_DEHYDRATE_INTERVAL = 4.f;
constexpr float MC_DEHYDRATE_FLOOR_HP = 1.f;
// ── Bleeding (the first persistent wound) ────────────────────────────────
// A brute's bite leaves one bleeding stack, an elite's two (cap 3). Each
// stack drains 1 HP every MC_BLEED_TICK_SEC, stopping at MC_BLEED_FLOOR_HP
// exactly like starvation and dehydration: a wound never kills on its own,
// but it out-runs natural regeneration and leaves you one bite from death.
// Bandage / Antiseptic / Medkit close it in the field; the clinic cot is the
// no-supply fallback and the clinic's second verb (see treatBleeding).
constexpr int   MC_BLEED_MAX_STACKS  = 3;
constexpr float MC_BLEED_TICK_SEC    = 8.f;
constexpr float MC_BLEED_HP_PER_TICK = 1.f;
constexpr float MC_BLEED_FLOOR_HP    = 1.f;
// Clinic triage: both survival meters pay for closing the wound without
// spending a dressing item. Atomic like the vigil: a refusal costs nothing.
constexpr float TRIAGE_HUNGER_COST = 4.f;
constexpr float TRIAGE_THIRST_COST = 4.f;
constexpr float TRIAGE_HEAL        = 2.f;
constexpr float MC_SPRINT_FOOD_MIN = 7.f;   // sprint needs food > 6
// ── Sleep (R in a Safe district at night) ────────────────────────────────
// Skips the rest of the night to 06:00: the dangerous hours pass without
// you, at a price. You must be fed to fall asleep (the same 7-point floor
// sprint uses — a starving body cannot rest), the skipped hours drain BOTH
// meters, and every night drop you did not fight for is gone. The heal is
// slow (1 HP per skipped game-hour) and capped at MC_HP_MAX: a shelter is
// recovery, not a medkit. The trade is the point — skipping nights is how a
// long run stays playable, but crafting materials only come from corpses.
constexpr float MC_SLEEP_FOOD_MIN = 7.f;    // need hunger AND thirst ≥ this
constexpr float MC_SLEEP_EXHAUST_PER_HOUR = 2.f; // exhaustion per game-hour
constexpr float MC_SLEEP_HEAL_PER_HOUR    = 1.f; // HP per game-hour
// ── Chapel vigil (E at the altar) ────────────────────────────────────────
// The chapel's verb is the only DIRECT meter→health conversion in the game:
// keep a vigil and both meters pay for a burst of healing. It is daytime-
// expensive and night-cheap (a candlelit vigil), so timing the visit is a
// real choice; the heal is refused unless you are hurt enough to receive all
// of it, so the offering is never wasted. No item, no save field: the cost is
// the same hunger/thirst that sprinting and natural regeneration need.
constexpr float VIGIL_DAY_COST   = 8.f; // hunger AND thirst points spent
constexpr float VIGIL_DAY_HEAL   = 5.f; // HP restored (all-or-nothing)
constexpr float VIGIL_NIGHT_COST = 6.f;
constexpr float VIGIL_NIGHT_HEAL = 8.f;
constexpr float MC_BOOST_INTERVAL = 0.5f;   // Java saturation boost (full food)
// Fast-path cost is 6.0 exhaustion/HP (= MC_REGEN_EXHAUST) routed through
// addExhaustion → 1.5 saturation/HP in steady state, like vanilla.
// Meters per pixel, anchored on walking speed so real-time decay matches
// Minecraft exactly (sprint = 240 × 1.3 = 312 px/s ↔ 5.612 m/s).
constexpr float METERS_PER_PX = MC_WALK_MPS / MOVE_SPEED;

// ── Day / night cycle ────────────────────────────────────────────────────
// Real→game time: 1 real second = 3 game minutes, so one full 24-game-hour
// cycle takes MC_DAY_CYCLE_SEC = 480 real seconds (8 real minutes: a 5-minute
// day, a 3-minute night). The pace is a PLAYTIME decision: the run is 50
// in-game days, and the original 24-minute cycle made that a 20-hour vigil.
// 8 minutes keeps night a frequent, meaningful threat while the whole arc
// fits one evening.
// timeOfDay t = 0.0 is MIDNIGHT (00:00) and wraps at 1.0 (= the next
// midnight, which is where the day counter ticks). Day runs 06:00 → 21:00,
// night 21:00 → 06:00. Each boundary eases over MC_TRANSITION_HOURS of
// GAME time (0.5 h = 30 game minutes = 10 real seconds) — smoothstepped
// inside Game::darkness(), so light arrives/leaves on an S-curve instead of
// a hard corner where the ramp meets full day / full night.
// The night itself is not flat either: it sits on the NIGHT FLOOR
// (1 − MC_NIGHT_DEPTH) at both edges and swells to full darkness AT
// MIDNIGHT (wrap-aware cosine, see midnightSwell() in game_render.cpp), and
// MC_NIGHT_ALPHA is the overlay's peak opacity there. Tuning surface for
// look only.
// Gameplay IS wired to darkness() now — see the "Night gameplay" block
// below: enemy speed, first-hit mercy, safe-zone rest and the lantern pool
// all lerp on the SAME darkness() value the overlay uses, so there is no
// 21:00 discontinuity anywhere. (Spawns remain time-independent: world
// generation never reads the clock — determinism rule 1.)
constexpr float MC_DAY_CYCLE_SEC    = 480.f; // real seconds per full cycle
constexpr float MC_DAY_START_HOUR   = 6.f;    // daylight starts   (06:00)
constexpr float MC_NIGHT_START_HOUR = 21.f;   // night starts      (21:00)
constexpr float MC_TRANSITION_HOURS = 0.5f;   // ramp width, game-hours (both edges)
constexpr float MC_NIGHT_DEPTH      = 0.14f;  // night edge → midnight extra dim
constexpr float MC_NIGHT_ALPHA      = 170.f;  // overlay opacity at full darkness

// ── Survivor-guard patrol ─────────────────────────────────────────────────
// The guard's line "I walk the perimeter every day" is an ad, so the world
// pays it: each guard PACES a horizontal lane of ±NPC_PATROL_PX around his
// home, NPC_PATROL_CYCLES out-and-backs per full clock, and only guards
// move (no other survivor's dialogue promises a patrol). The lane is
// arithmetic, not taste: homes sit at room-local x ∈ [100, 699], so the
// lane [60, 739] + ITEM_BOX(26) ≤ 765 stays inside the walkable interior
// [16, 784] — no wall, no door gap — and y never changes, so the airdrop
// crate's proof (its band is y ≤ 66, survivors live at y ≥ 100) keeps
// holding without a new number.
constexpr float NPC_PATROL_PX     = 40.f; // lane half-width, world px
constexpr int   NPC_PATROL_CYCLES = 24;   // out-and-backs per 24h clock

// ── Scene post-processing (GLSL, shaders/postfx.frag) ────────────────────
// Strength of the room-edge ambient darkening the composite pass applies:
// the floor shades toward every wall and clears again ~74 logical px in
// (the band starts just inside the 16 px wall). 0 disables it. Everything
// else in the pass (grade, night, lantern, vignette, hurt, grain) is tuned
// in the shader itself — it is read from disk at startup, so re-tuning the
// look never needs a rebuild.
constexpr float POST_AMBIENT = 0.16f;

// Derived cycle fractions (t = 0 is midnight; 24 game hours = 1.0) — the
// single readable source the ramps, the midnight swell and the HUD clock
// all read, so "06:00" is written once and can never drift apart.
constexpr float MC_DAY_START_T   = MC_DAY_START_HOUR   / 24.f; // 0.25000 → 06:00
constexpr float MC_NIGHT_START_T = MC_NIGHT_START_HOUR / 24.f; // 0.87500 → 21:00
constexpr float MC_RAMP_T        = MC_TRANSITION_HOURS / 24.f; // 0.02083 → 30 min
// 20:30..21:00 = the dusk ramp's leading edge to its end — one HUD toast
// "night is coming", at most once per night (latch in Game::nightWarned_,
// serialized so a load can't re-pop it). The END bound is deliberate: after
// 21:00 the night HAS begun and "夜幕将至" would be a lie, so a load at
// 22:00 (or a v1/v2 upgrade whose clock sits deep in the night) stays
// silent and the hint can never appear outside its window. Both bounds are
// derived from the same two numbers as the ramp, so moving the ramp moves
// the hint window with it; the window (30 game minutes = 10 real seconds)
// always fits the 2.5 s toast even when it fires on the last frame.
constexpr float MC_DUSK_WARN_T     = MC_NIGHT_START_T - MC_RAMP_T; // 0.85417 → 20:30
constexpr float MC_DUSK_WARN_END_T = MC_NIGHT_START_T;             // 0.87500 → 21:00
constexpr float DUSK_TOAST_SEC     = 2.5f;  // seconds the dusk hint stays on screen
// The dawn airdrop announcement: longer than the dusk hint because it names
// a KEY and a destination ("Tab for the map"), not just a mood. The sentries'
// arrival reuses the same lane and the same 3 s (see syncAirdropGuards).
constexpr float AIRDROP_TOAST_SEC  = 3.0f;

// ── Airdrop guards ────────────────────────────────────────────────────────
// How many sentries watch a crate that landed OUTSIDE a Safe district. The
// trip was already the price of the box; this is the price of the box itself
// — you fight for the loot instead of collecting it (rule 2: no free
// benefits, and the daily airdrop is the biggest free benefit there was).
// Two HEAVY bodies (the ids are re-rolled to the Brute table, see
// airdropGuardId) means fists alone will not clear them while they bite, yet
// at 120 px/s they are half your walk: breaking off, leaving the room and
// coming back with a spear is always an option. A sentry you could not
// disengage from would be a wall, not a price.
constexpr int   AIRDROP_GUARD_COUNT = 2;

// ── Night gameplay (all lerp on Game::darkness() ∈ [0,1]) ─────────────────
// The pacing rules behind "scavenge by day, hide by night". Every multiplier
// applies as `1 + dark × (mult − 1)`: EXACTLY the daytime value at dark=0
// (the ×1.0 path is bit-identical — these are IEEE multiplies by 1.0), full
// effect at midnight, smooth in between because darkness() itself is the
// eased ramp (no 21:00 cliff). Callers pass darkness(), never a raw clock.
//
// Speed: 150 → 195 px/s at midnight — still under the sprint's 312 px/s, so
// breaking off a chase always works; a plain walk (240) still outpaces it,
// but the tailgating gap halves (90 → 45 px/s), so a night escape needs real
// distance instead of a lazy stroll.
constexpr float NIGHT_ENEMY_SPEED_MULT = 1.3f; // zombie step ×  (150→195 px/s)
// First-contact mercy window (the ONLY thing it scales — the 0.6 s repeat
// bite cadence is deliberately untouched): 0.35 s → 0.175 s at midnight.
constexpr float NIGHT_FIRST_HIT_MULT   = 0.5f; // ENEMY_FIRST_HIT_DELAY × …
// Safe-zone rest: the reward for sleeping in the shelter overnight —
// 1 HP per 2.0 s by day → per 1.4 s at midnight.
constexpr float NIGHT_SAFE_HEAL_MULT   = 0.7f; // SAFE_HEAL_INTERVAL × …
// ── The torch's PRICE (why you sometimes put it out) ────────────────────────
// A lit torch was pure upside: a wider pool (postfx) for a fuel bar nobody
// needed to survive, so at night you held it because there was no reason not
// to. Now the light MARKS you: while it is up, every moving zombie steps
// faster (chaser and wanderer alike — the whole point is that the light is
// seen across the room), same
// `1 + dark × (mult − 1)` shape as every other night knob, so it is exactly
// no faster at dusk's edge and fully so at midnight.
//   1.10: midnight chase 195 → 214 px/s (day-1); at DANGER_MAX 273 → 300,
//   still under the 312 sprint — see the static_assert in enemy.cpp, which
//   now carries this constant, so retuning it can never make a lit night
//   unwinnable. Shutter it (hold a cold hand) and you get the old 195 back.
constexpr float TORCH_NIGHT_SPEED_MULT  = 1.10f; // zombie step ×… while the light is up
// ── Danger escalation: DAYS SURVIVED raises the night pressure ─────────
// The day counter used to be decoration — every night was the same fight,
// so surviving had no cost and no arc. This is a small, CAPPED multiplier on
// the chased step that grows with days; the counterplay is sprinting, which
// costs hunger, which pulls the player back to loot/craft. Survival itself
// becomes the thing that makes tomorrow harder.
//
// The cap is NOT arbitrary: ENEMY_SPEED × NIGHT_ENEMY_SPEED_MULT × DANGER_MAX
// must stay under the player's sprint (MOVE_SPEED × MC_SPRINT_FACTOR = 312),
// or a chase could never be broken off and a long run would become
// unwinnable rather than hard. Pinned by a static_assert in enemy.cpp.
//   day 1..2 → ×1.00 (the early game stays exactly as shipped)
//   +0.06 per day beyond 2, capped
constexpr float DANGER_STEP_PER_DAY = 0.06f;
constexpr int   DANGER_GRACE_DAYS   = 2;      // first two nights: baseline
constexpr float DANGER_MAX          = 1.4f;   // 150×1.3×1.4 = 273 < 312

// ── Victory ──────────────────────────────────────────────────────────
// Survive WIN_DAYS days and the run ends in victory instead of death.
// 30 nights still shows every district and the whole danger escalation
// (two hordes at day 10/20, the airdrop arc, every biome), but it is a
// session a player actually finishes — the 50-day goal asked for 6.7 real
// hours and nobody got there. Hard-coded here (days are transient run
// state, never serialized) so the goal cannot drift with the save format.
//
// The overlay's copy lives in ui_hud.cpp's drawWinOverlay (the three lines
// the player actually reads); this file only owns the countdown.
constexpr int WIN_DAYS = 30;

// ── Lantern (the player's always-on basic light pool) ────────────────────
// NOT an item (per the batch spec): a pool around the player that the
// postfx night pass keeps clear. Radius in VIEW-FRACTION units (0..1 of the
// 800×800 view — the same units as uLight/uv), lerped DAY→NIGHT on
// darkness(): generous at dusk so the transition reads as the world closing
// in, tightest at midnight so night travel is a lit island. Daylight draws
// nothing extra (the night overlay itself is off at dark=0), so the DAY value
// only shapes the dusk ramp's first half. Shader: pool radius in
// postfx.frag's smoothstep(uLightR, uLightR/18, …). APOC_NO_SHADER keeps the
// original full-window VertexArray overlay untouched — no radius there.
constexpr float LANTERN_RADIUS_DAY  = 0.45f; // pool radius at dusk (view frac)
constexpr float LANTERN_RADIUS_NIGHT = 0.22f; // …at midnight (≈176 px)
// ── Torch in hand (task 3e): night pool radius while the SELECTED hotbar ──
// slot holds a torch. Same view-fraction units as uLightR. 0.38 = night
// radius × 1.727 → +73% (inside the spec's 60–80% band, pinned by the
// static_assert below). The torch ONLY scales the NIGHT stop — daylight is
// untouched because lanternTargetRadius() multiplies it by darkness():
// at dark = 0 both torch and bare hands read LANTERN_RADIUS_DAY exactly.
// Category stays Material, E still refuses it (the hand-off lives in the
// craft panel, task 4). The burn fuel below DOES touch the save: the slot's
// existing `dur` field, versioned at SAVE_VERSION 7.
constexpr float LIGHT_RADIUS_TORCH_NIGHT = 0.38f; // ≈1.73× LANTERN_RADIUS_NIGHT (+73%)
static_assert(LIGHT_RADIUS_TORCH_NIGHT >= LANTERN_RADIUS_NIGHT * 1.60f &&
                  LIGHT_RADIUS_TORCH_NIGHT <= LANTERN_RADIUS_NIGHT * 1.80f,
              "torch pool must sit inside the spec's +60..80% band");
// ── Slot-switch smoothing (pure visual, NEVER serialized) ──────────────
// The eased radius moves at most this much PER FRAME (fixed 1/60 frame —
// the same determinism policy as fxTime_: a wall-clock dt would make the
// shader path frame-index-dependent AGAIN). The largest switch (day 0.45 →
// torch-night 0.38, Δ=0.07) settles in ⌈0.07/0.012⌉ ≈ 6 frames ≈ 0.1 s:
// fast enough to read as instant, slow enough that flipping 1..9 never
// pops the pool.
constexpr float LIGHT_R_SMOOTH_STEP = 0.012f; // view-frac per 1/60 s frame

// ── Torch burning (task 4) ─────────────────────────────────────────────
// Fuel lives on the stack's `dur` field (save v7; weapons already use it),
// so "the torch" in hand depletes and the loop closes: loot → craft → night
// light → burn out → loot again. The tick accumulator is runtime-only state
// (torchBurnCd_ in Game — ONE counter, no second ghost timer): dur itself
// is the truth and IS saved — a save mid-burn resumes mid-burn.
//
// TOTAL LIFETIME ≈ 3m20s of *burning* per stick: TORCH_START_DUR points ×
// TORCH_BURN_TICK_SEC, paid ONLY in the night hours (darkness > DARK_MIN)
// while the torch is the SELECTED slot — across one real night (≈ 8.6 min
// of darkness inside 21:00–05:30 after the ramps) that's ≈ 2 burn-outs:
// the spec's 3–4 minute window read as "how long can I hold it straight",
// two-to-three trips per crafted stack. TUNABLE (hand feel): dur up for
// lazier nights, TICK down for urgency.
constexpr float TORCH_BURN_TICK_SEC = 0.5f; // one dur point per half-second
constexpr float TORCH_BURN_DARK_MIN = 0.05f; // darkness() above this = night
                                             // (0 exactly between 06:00–20:30)
                                             // THE "is it night yet" line, and
                                             // it has two readers: the torch
                                             // burn gate (whose block this is
                                             // named for) and the corpse table,
                                             // which switches to the always-drop
                                             // material column past it. Both
                                             // want "past dusk's floor", so
                                             // both read ONE threshold — two
                                             // copies would drift and the two
                                             // night features would disagree
                                             // about when night starts.
constexpr int   TORCH_START_DUR     = 240;   // = 120 s of fuel per fresh torch
constexpr float TORCH_BURN_TOAST_SEC = 2.0f; // 火把烧尽了 / The torch burned out
// Task 5: one "get to the next craft" ping per stick when fuel crosses this
// (= 25% of a fresh torch) — fires on the EXACT crossing inside burnDur
// (dur == threshold), so it needs no latch state and nothing serialized;
// without it the next event after a green bar is the slot vanishing.
constexpr int   TORCH_LOW_FUEL_WARN = 60;   // = TORCH_START_DUR / 4 ticks
static_assert(TORCH_BURN_TICK_SEC > 0.f && TORCH_BURN_DARK_MIN >= 0.f &&
                  TORCH_BURN_DARK_MIN < 1.f && TORCH_START_DUR > 0 &&
                  TORCH_LOW_FUEL_WARN > 0 && TORCH_LOW_FUEL_WARN < TORCH_START_DUR,
              "burn constants must describe a real, finite lifetime");

// ── HUD display scale ───────────────────────────────────────────────
// The three bars read 0..100 on screen while the MC model above keeps its
// native 0..20: one internal point = 5 display units, so every tick,
// threshold and interval above is untouched (sprint gate 6/20 shows as
// 30/100; the death floor 1/20 shows as 5/100).
constexpr float STAT_DISPLAY_SCALE = 5.f;   // 100 / MC_HP_MAX
constexpr float STAT_DISPLAY_MAX   = MC_HP_MAX * STAT_DISPLAY_SCALE;

// ── District effects ────────────────────────────────────────────────
// Safe zone: 1 internal HP (= 5 display) every 2 s while you stand there,
// × NIGHT_SAFE_HEAL_MULT while it is dark (applied in applySafeHeal via the
// night parameter — see the Night gameplay block above): the shelter is the
// nighttime answer to "hide", so rest pays back with interest after dusk.
constexpr float SAFE_HEAL_INTERVAL  = 2.f;
// Hazard zone: sprint exhaustion ×2 (walking stays free — MC has no
// walking cost to multiply, so a hazard only punishes the impatient).
constexpr float HAZARD_EXHAUST_MULT = 2.f;

// ── Combat ───────────────────────────────────────────────────────────
constexpr float ENEMY_HP             = 20.f; // MC zombie
constexpr float ENEMY_SPEED          = 150.f; // px/s (walk 240, sprint 312)
constexpr float ENEMY_DAMAGE         = 2.f;   // internal HP per hit (HUD: 10 = 1 heart)
constexpr float ENEMY_ATTACK_CD      = 0.6f;  // seconds between hits
constexpr float ENEMY_FIRST_HIT_DELAY = 0.35f; // mercy window on first contact
                                                // (× NIGHT_FIRST_HIT_MULT when dark,
                                                //  and ONLY until the first bite —
                                                //  the 0.6 s repeat cadence never scales:
                                                //  see the Night gameplay block)
constexpr float PLAYER_ATTACK_CD     = 0.6f;  // MC-ish melee cooldown
constexpr float PLAYER_ATTACK_DMG    = 7.f;   // 3 swings drop a zombie
constexpr float ATTACK_RANGE         = 110.f; // px, facing-half-plane only

// ── Infected body types ──────────────────────────────────────────────
// The wandering infected are not one stat block in three colours: the room
// hash's id decides which body the player meets, and each body asks for a
// different answer. The SHAMBLER is the baseline; the RUNNER trades 30% of
// its health for a chase that is 15% faster in daylight; the BRUTE trades
// speed for more than twice the health, half again the bite and a visibly
// larger silhouette. The shares are percentages rolled from the enemy id, so
// a corpse's body type is as deterministic as its loot.
//
// SPEED CAP: a runner at midnight + capped danger + lit torch would exceed
// the player's sprint (150 × 1.3 × 1.4 × 1.1 × 1.15 ≈ 345 px/s), which
// would make a chase impossible to break off. The world therefore caps every
// step at ENEMY_CHASE_SPEED_CAP — below the sprint, and above the worst
// case a SHAMBLER can build, so the established baseline is untouched.
constexpr int   ENEMY_RUNNER_CHANCE_PCT = 22; // % of rank-and-file
constexpr int   ENEMY_BRUTE_CHANCE_PCT  = 10; // % of rank-and-file
constexpr float ENEMY_RUNNER_SPEED_MULT = 1.15f;
constexpr float ENEMY_RUNNER_HP_MULT    = 0.70f; // 14 HP: two fist swings
constexpr float ENEMY_BRUTE_SPEED_MULT  = 0.80f;
constexpr float ENEMY_BRUTE_HP_MULT     = 2.20f; // 44 HP: a real commitment
constexpr float ENEMY_BRUTE_DAMAGE_MULT = 1.50f;
constexpr float ENEMY_BRUTE_SCALE       = 1.15f; // bulky, below the elite 1.4
// A heavy bite opens a wound: the brute leaves one bleeding stack, the elite
// two. Shamblers and runners never do. See MC_BLEED_* in the survival block.
constexpr int   ENEMY_BRUTE_BLEED_STACKS = 1;
constexpr int   ENEMY_ELITE_BLEED_STACKS = 2;
constexpr float ENEMY_CHASE_SPEED_CAP   = MOVE_SPEED * MC_SPRINT_FACTOR * 0.98f;
// Identity is more than a stat block: each body also owns a GAIT and a
// WEIGHT. The gait multiplies the walk-cycle CADENCE only (never the chase
// step — that is enemySpeedMul), so a runner visibly scuttles and a brute
// lumbers at the same speed it always had. The knockback multiplier is how
// far one connect shoves that body: a runner is light, a brute barely
// budges. Both are pure, id-derived and never serialized, so a loaded
// corpse lunges and recoils exactly like a freshly spawned one.
constexpr float ENEMY_RUNNER_GAIT_MULT       = 1.45f; // quick, short stride
constexpr float ENEMY_BRUTE_GAIT_MULT        = 0.75f; // heavy, slow stride
constexpr float ENEMY_RUNNER_KNOCKBACK_MULT  = 1.25f;
constexpr float ENEMY_BRUTE_KNOCKBACK_MULT   = 0.45f;

// ── Midnight horde ──────────────────────────────────────────────────
// Every HORDE_EVERY_DAYS days the clock's midnight (the darkest point of
// the cycle) tears a pack of infected into the player's room plus one
// ELITE — a tank with a glowing red silhouette that is worth fighting
// because its corpse is the only source of a guaranteed bundle. This is
// the arc's pulse: two events in a 30-day winning run (days 10/20; day 30
// is the victory instead), each telegraphed at dusk so the player can plan
// to be indoors or in a Safe district (both deny the spawn). Sizes
// escalate so the 2nd is not the 1st with better gear.
constexpr int   HORDE_EVERY_DAYS      = 10;
constexpr int   HORDE_BASE_COUNT      = 4;  // day 10
constexpr int   HORDE_COUNT_PER_STEP  = 2;  // +2 per later horde
constexpr float HORDE_SPAWN_RADIUS    = 250.f; // px around the room centre
constexpr float HORDE_ELITE_HP_MULT   = 6.f;   // 120 HP = many swings
constexpr float HORDE_ELITE_SCALE     = 1.40f; // drawn bigger, unmistakable
// The elite is the heaviest body in the game: a connect moves it about a
// third as far as the shambler baseline, less even than a brute. Size is
// weight, and the boss should feel planted.
constexpr float HORDE_ELITE_KNOCKBACK_MULT = 0.30f;
constexpr float HORDE_TOAST_SEC       = 3.5f;  // the announcement lingers
// Penetration cap: how deep (px, along the axis being moved) an alerted
// zombie's box may sink into the player's box — 30% of the ~72 px body
// height. Small enough that the zombie visibly never stands inside you;
// large enough that the AABB `touching` test still fires at the capped
// distance, so a zombie pressed against you keeps biting every
// ENEMY_ATTACK_CD (contact combat must not become harmless).
constexpr float ENEMY_PLAYER_MAX_OVERLAP = 21.6f;
// Weapon durability (step C): hits a weapon LOSES per enemy it lands on —
// every swing that connects pays WEAPON_DURABILITY_PER_HIT × (enemies hit),
// so a crowd chews a blade faster than a duel (the spec's "每次命中 -1").
// 0 would make weapons unbreakable; keep it an int so the stack's remaining
// hits stay a whole number of "uses". Per-weapon starting values live in
// the kItemDefs table (items.cpp), beside the consumable effects.
constexpr int   WEAPON_DURABILITY_PER_HIT = 1;
// Point-blank melee: within ~39% of the body height centre-to-centre, the
// two same-sized boxes coincide by ≥60% — the zombie IS inside your body,
// so the facing half-plane is skipped (its dot product reads ~0 ≤ 0 and
// rejected EVERY swing: the closer it got, the less hittable — the
// reported "can't hit back" half of the bug). Range and wall gates still
// apply inside the radius; beyond it nothing changes.
constexpr float PLAYER_ATTACK_POINT_BLANK = 28.f;
constexpr float ENEMY_HIT_FLASH      = 0.15f;
constexpr float PLAYER_ATTACK_FLASH  = 0.15f;
constexpr float PLAYER_HURT_FLASH    = 0.25f;

// ── Combat feel (hit-stop / shake / knockback) ──────────────────────────
// These are presentation-only: they never change damage, reach or the RNG.
// Hit-stop freezes the SIMULATION for a few milliseconds so a connect reads
// as a connect; shake is a render offset that is removed before the camera's
// next lerp; knockback nudges the zombie's anchor away from the player, with
// the same wall/room gates movement already uses.
constexpr float HIT_STOP_HIT          = 0.035f; // one connect
constexpr float HIT_STOP_KILL         = 0.075f; // killing blow (a thump)
constexpr float SHAKE_HURT_MAG        = 5.0f;   // px
constexpr float SHAKE_HURT_TIME       = 0.20f;
constexpr float SHAKE_HIT_MAG         = 2.0f;
constexpr float SHAKE_HIT_TIME        = 0.08f;
constexpr float SHAKE_KILL_MAG        = 3.0f;
constexpr float SHAKE_KILL_TIME       = 0.12f;
constexpr float SHAKE_HORDE_MAG       = 8.0f;
constexpr float SHAKE_HORDE_TIME      = 0.45f;
constexpr float ENEMY_KNOCKBACK       = 14.f;   // px pushed away per connect

// ── Bear traps (a placed, disposable control tool) ──────────────────────
// Crafted from night materials (Metal Parts ×2 + Plank ×1), placed at the
// player's feet OUTDOORS with E, and armed immediately. A trap snaps on the
// first infected body that overlaps it: it wounds the body, pins it for
// TRAP_STUN_SEC (no chase, no bite) and is consumed. The damage is deliberately
// non-lethal against a full shambler (20 HP) so the trap is CONTROL, not a
// free kill; a wounded body can still die on the jaws. Traps are not loot:
// walking over an armed trap never picks it up.
constexpr float TRAP_DAMAGE   = 18.f;  // runner (14 HP) dies; shambler lives at 2
constexpr float TRAP_STUN_SEC = 2.5f;  // pinned long enough to finish or flee
static_assert(TRAP_DAMAGE > 0.f && TRAP_STUN_SEC > 0.f,
              "a bear trap must actually damage and hold");

// ── Campfires (the second placed tool: light without the mark) ─────────────
// Crafted from Plank ×1 + Cloth ×1, set outdoors with E like the trap, and
// never recovered. While a lit fire burns within CAMPFIRE_LIGHT_RADIUS of
// you at night, your lantern pool takes the TORCH-sized radius — you see
// further — but the torch's PRICE (the `lit` mark that makes every zombie
// step × TORCH_NIGHT_SPEED_MULT) stays attached to a HELD torch alone: the
// flame standing on the ground is not in your hands, so a fire is light you
// pay for, not a signal you carry. The economy is two-way on purpose: the
// fire burns fuel only past the dusk floor (burnGate — daylight is free),
// one fuel point per half-second, whether or not you are standing beside
// it; it is stationary, outdoor-only, one-place, and competes with the bear
// trap and the Iron Pipe for the same planks.
constexpr float CAMPFIRE_BURN_TICK_SEC = 0.5f; // one fuel point per half-second
constexpr int   CAMPFIRE_START_DUR     = 480;  // 240 s of night ≈ a whole night
constexpr float CAMPFIRE_LIGHT_RADIUS  = 120.f; // px from the fire's box
constexpr float CAMPFIRE_OUT_TOAST_SEC = 2.0f;  // 篝火熄灭了 / The campfire burned out
static_assert(CAMPFIRE_BURN_TICK_SEC > 0.f && CAMPFIRE_START_DUR > 0 &&
                  CAMPFIRE_LIGHT_RADIUS > 0.f &&
                  CAMPFIRE_OUT_TOAST_SEC > 0.f,
              "a campfire must burn for a real time and light a real area");

// ── Molotovs (the outdoor kit's third leg: offense) ──────────────────────
// Crafted from Alcohol ×1 + Cloth ×1 (the bandage's own inputs — the same
// still), thrown outdoors with E toward the way you FACE: the bottle lands
// at MOLOTOV_THROW_RANGE px ahead and bursts into a burning patch of
// MOLOTOV_PATCH_RADIUS. The circle you SEE is the circle that burns: the
// patch is drawn as that exact radius, and anything standing inside it —
// zombies AND you — takes MOLOTOV_DPS for every second it stays there. The
// two-way economy: the fuel burns continuously (day and night, unlike the
// campfire — a fire is a fire), one tick per CAMPFIRE_BURN_TICK_SEC, so the
// whole patch lasts MOLOTOV_START_DUR - 1 ticks ≈ 10 seconds; it is spent
// the moment you throw it (never recovered, never re-thrown), and standing
// in your own fire is exactly as fatal as standing in anyone else's.
// THROW_RANGE lands the patch clear of your own box: the far edge of the
// circle sits THROW − PATCH = 70 px from your centre while your box is ~13 px
// half-width, so you can never self-ignite by throwing — only by walking back
// in. (+40 covers ITEM_BOX's 26 with margin; items.hpp owns that symbol and
// config.hpp never includes it.)
constexpr float MOLOTOV_THROW_RANGE    = 130.f; // px from your centre (facing)
constexpr float MOLOTOV_PATCH_RADIUS   = 60.f;  // px — drawn AND damaging
constexpr int   MOLOTOV_START_DUR      = 21;    // dur on the ground: 1..21
constexpr float MOLOTOV_DPS            = 8.f;   // shambler 20 HP = 2.5 s in it
static_assert(MOLOTOV_THROW_RANGE > MOLOTOV_PATCH_RADIUS + 40.f &&
                  MOLOTOV_PATCH_RADIUS > 0.f && MOLOTOV_START_DUR > 1 &&
                  MOLOTOV_DPS > 0.f,
              "a thrown patch must land clear of the thrower and actually burn");

// ── Rattles (the outdoor kit's fourth leg: diversion) ──────────────────────
// Crafted from Metal Parts ×1 + Cloth ×1 and thrown outdoors with E toward
// the way you FACE: the can lands RATTLE_THROW_RANGE px ahead and RINGS for
// RATTLE_DIVERT_SEC. Every infected ALREADY hunting you in this room turns
// and walks to the landing point, and while the ringing lasts it neither
// chases you nor bites — so the sound buys you a CROSSING, not a kill: the
// countdown is runtime-only (no save field, like stunTimer), it runs out
// wherever they got to and they resume exactly as before.
// The two-way half: it costs a crafted tool per ring, it only works on
// bodies that are already alerted (the wake rule is still room-entry only,
// so a quiet room cannot be pre-cleared this way), the throw is refused —
// nothing spent — when nobody in the room would fall for it, and the HEAVY
// bodies (brute + elite, the same partition as fire) do not fall for it at
// all. Range is longer than the molotov's on purpose: the whole point is
// that they walk somewhere ELSE, and MIN_RANGE keeps "somewhere else" off
// your own feet so converging bodies cannot box you in.
constexpr float RATTLE_THROW_RANGE  = 240.f; // px from your centre (facing)
constexpr float RATTLE_MIN_RANGE    = 120.f; // never lands closer than this
constexpr float RATTLE_DIVERT_SEC   = 5.f;   // seconds of ringing (5 → 300 frames)
constexpr float RATTLE_ARRIVE_PX    = 12.f;  // stand once this close to the point
constexpr float RATTLE_PULSE_RADIUS = 46.f;  // drawn ring at the landing point
static_assert(RATTLE_THROW_RANGE > RATTLE_MIN_RANGE && RATTLE_MIN_RANGE > 0.f &&
                  RATTLE_DIVERT_SEC > 0.f && RATTLE_ARRIVE_PX > 0.f &&
                  RATTLE_PULSE_RADIUS > 0.f,
              "a rattle must land at a real distance, ring for a real time "
              "and draw a real ring");

// ── Attack VFX (tools/generate_effects.py → models/effects/*.png) ──────────────
// Spawned ONLY by a swing (slash) and a connect (impact + sparks), so a
// frame with no input costs one integer compare — see fxLive_ in game_fx.cpp.
// Drawn INSIDE the scene RT with everything else world-space, so the postfx
// grade/vignette/night pass runs over them too (they must read the same way
// as the floor they sit on), and they render identically with APOC_NO_SHADER
// because the render split only changes WHERE the draw calls land.
constexpr float FX_SLASH_LIFE    = 0.18f; // seconds the arc stays up (CD 0.6)
constexpr float FX_SLASH_DRAW    = 0.5f;  // 320 px art → 160 logical px
constexpr float FX_SLASH_SCALE0  = 0.94f; // arc scale at spawn
constexpr float FX_SLASH_SCALE1  = 1.10f; // …at death (grows outward)
constexpr float FX_SLASH_SWEEP0  = -9.f;  // rotation° at spawn (tip leads)
constexpr float FX_SLASH_SWEEP1  =  7.f;  // …at death (blade travels across)
constexpr float FX_SLASH_PUSH    = 10.f;  // logical px the pivot sits in front
                                          // of the body centre (keeps the
                                          // crescent out of the torso)
constexpr float FX_IMPACT_LIFE   = 0.22f; // seconds the star burst lasts
constexpr float FX_IMPACT_DRAW   = 0.42f; // 192 px art → 81 logical px
constexpr float FX_IMPACT_SCALE0 = 0.70f; // pops open…
constexpr float FX_IMPACT_SCALE1 = 1.12f; // …and keeps opening as it fades
constexpr float FX_IMPACT_BIG    = 1.35f; // killing-blow size multiplier
constexpr float FX_SPARK_LIFE    = 0.26f; // seconds a spark lives
constexpr float FX_SPARK_DRAW    = 0.5f;  // 32 px art → 16 logical px
constexpr float FX_SPARK_SPEED   = 190.f; // px/s outward at birth
constexpr float FX_SPARK_DRAG    = 7.5f;  // 1/s velocity damping (no gravity:
                                          // this is a top-down floor)
constexpr int   FX_SPARKS_HIT    = 6;     // sparks per ordinary connect
constexpr int   FX_SPARKS_KILL   = 11;    // …per killing blow

// ── Save-system UI ──────────────────────────────────────────────────────
// Autosave badge (bottom-left). Raised ONLY by the periodic autosave in
// updateGame — the manual save, the spawn checkpoint and the window-close
// checkpoint never show it. Procedural (no PNG): an OPEN ring — the gap is
// what makes the rotation read — spinning around an upright red "A" that
// stays put for legibility.
constexpr float BADGE_LIFE      = 2.0f;  // total seconds on screen
constexpr float BADGE_FADE_IN   = 0.25f; // fade-in seconds
constexpr float BADGE_FADE_OUT  = 0.5f;  // fade-out seconds
constexpr float BADGE_SPIN_DPS  = 300.f; // ring spin, degrees/second
constexpr float BADGE_CX        = 46.f;  // centre, logical px (bottom-left)
constexpr float BADGE_CY        = 754.f; // 800 − 46 → 24 px clear of the edge
constexpr float BADGE_R         = 22.f;  // ring mid-radius
constexpr float BADGE_W         = 3.f;   // ring thickness
constexpr float BADGE_ARC_DEG   = 290.f; // ring sweep → a 70° gap
constexpr float BADGE_TEXT      = 34.f;  // the "A"

// ── Save-slot browser geometry (800×800 logical view) ───────────────────
// Drawn by ui.cpp and hit-tested by game_ui.cpp from THIS one set of numbers,
// so the picture and the mouse can never drift apart. Rows are newest-first,
// at most SAVE_MAX_SLOTS of them.
constexpr float BR_ROW_X    = 40.f;  // list column, left edge
constexpr float BR_ROW_Y0   = 130.f; // first row, top
constexpr int   BR_MAX_ROWS = 8;     // == SAVE_MAX_SLOTS (save.hpp)
constexpr float BR_ROW_W    = 430.f;
constexpr float BR_ROW_H    = 66.f;  // row PITCH
constexpr float BR_ROW_BOX  = 60.f;  // drawn box height (6 px gap under it)
constexpr float BR_ROW_PAD  = 10.f;  // row inner padding, left/top
constexpr float BR_THUMB_W  = 96.f;  // row thumbnail box
constexpr float BR_THUMB_H  = 56.f;
constexpr float BR_TEXT_X   = 116.f; // row text column, from the row's left
constexpr float BR_PREV_X   = 496.f; // preview column
constexpr float BR_PREV_Y   = 130.f;
constexpr float BR_PREV_W   = 264.f;
constexpr float BR_PREV_H   = 198.f;
// Screenshots are captured at NATIVE viewport resolution (whatever WM size
// the window had), so each one is box-downscaled to at most this on open —
// eight full-size PNGs would otherwise be tens of MB while browsing.
constexpr unsigned BR_THUMB_MAX = 320u;

// ── Return-to-title confirm dialog (modal, drawn over the pause menu) ───
constexpr float CF_W       = 560.f, CF_H = 280.f;
constexpr float CF_X       = 120.f, CF_Y = 260.f;
constexpr float CF_BTN_W   = 150.f, CF_BTN_H = 46.f;
constexpr float CF_BTN_Y   = 410.f; // absolute y (panel spans 260..540)
constexpr float CF_BTN_0X  = 238.f; // 确认 / Confirm  (left)
constexpr float CF_BTN_1X  = 412.f; // 取消 / Cancel   (right)

// ── Crafting panel geometry (step D; 800×800 logical view) ────────────────
// Same contract as the browser's: drawn AND hit-tested from THIS one set of
// numbers (drawCraftPanel + craftRowAt), so picture and mouse can't drift.
// Opens from a LIVE run (state flips to Pause → the world freezes behind
// it, exactly like the save browser over the pause list).
constexpr float CL_W        = 560.f, CL_H = 420.f;
constexpr float CL_X        = 120.f, CL_Y = 230.f; // panel 120..680 × 230..650
constexpr float CL_ROW_Y0   = 310.f; // first recipe row, top (title block above)
constexpr float CL_ROW_H    = 52.f;  // row pitch (46 box + 6 gap)
constexpr float CL_ROW_BOX  = 46.f;
constexpr float CL_ROW_X    = 140.f; // rows inset 20 px from the panel edge
constexpr float CL_ROW_W    = 520.f;
constexpr int   CL_ROWS      = 6;    // visible rows (the panel only LISTS craftable recipes; MORE crafts ⇒ a hint line instead of a scrollbar)
constexpr float CL_HINT_Y   = 610.f; // footer hint line (inside the panel)
constexpr float CRAFT_TOAST_SEC = 1.6f; // 已制作 / Crafted toast lifetime

// Two container clicks within this window on the SAME slot gather the
// scattered stacks of that item onto the cursor (MC's double-click). Real
// double-clicks land well under 0.5 s; a stray second click of 0.9 s later
// would silently move the whole inventory. Measured against the pair's OWN
// clock (Game::dblClickClock_, not the per-frame one the loop restart()s),
// so this is real elapsed seconds.
constexpr float DBL_CLICK_MAX_SEC = 0.4f;
static_assert(DBL_CLICK_MAX_SEC > 0.f && DBL_CLICK_MAX_SEC < 1.f,
              "a double-click window: fast enough to be one gesture, too fast "
              "to be two separate clicks");

// ── Shared enums ───────────────────────────────────────────────────
// Dir's numeric order MUST match PlayerSprites::kDirNames:
// Down→"forward", Up→"backward", Left→"left", Right→"right".
enum class Dir   { Down, Up, Left, Right, Count = 4 };
enum class Frame { Idle = 0, StepLeft = 1, StepRight = 2, Count = 3 };

// Won is Dead's mirror: the run ENDED well. It freezes the world the same
// way (updateGame stops) and takes the same keys, but draws a victory card
// instead of the death screen.
enum class GameState { Menu, Pause, Game, Dead, Won };
enum class Lang      { ZH, EN };
