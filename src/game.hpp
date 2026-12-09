#pragma once

#include "audio.hpp"
#include "config.hpp"
#include "district.hpp"
#include "enemy.hpp"
#include "items.hpp"
#include "options.hpp" // Options (settings persistence, loaded at boot)
#include "player.hpp"
#include "player_sprites.hpp"
#include "postfx.hpp"
#include "resources.hpp"
#include "save.hpp"      // SaveMeta + the slot store the UI browses
#include "survival.hpp"
#include "ui.hpp"       // UiModal + BrowserSlot (the save-system UI)
#include "world.hpp"

#include <SFML/Graphics.hpp>

#include <array>
#include <filesystem>
#include <string>
#include <tuple>       // updateGame's sub-step return values (see below)
#include <vector>

// The whole game: window, event handling, update and render loop.
// Owns all mutable state (menu selections, language, HUD alpha, …) so main()
// only wires argv → Game::run().
class Game {
public:
    // `argv0` is used only to locate the assets/ directory.
    explicit Game(const char* argv0);
    // Not `= default`: the body runs BEFORE any member is destroyed, and
    // it must — clearTextCache() drops the static sf::Text cache while
    // uiFont_ is still alive. See text_cache.hpp ("Teardown") for the
    // use-after-free this prevents at process exit.
    ~Game();

    // Runs until the window closes; returns the process exit code.
    int run();

    // ── Rolling save slots — THE UI-FACING API (browser batch) ─────────
    // Storage: <exe dir>/saves/<epoch>_<seq>.{apoc,png}, a pure rolling
    // SAVE_MAX_SLOTS=8 — every write appends a new slot and silently
    // evicts the oldest pair (autosaves included, manual saves not
    // protected). save.dat is history: run() migrates a legacy one into
    // the store on boot, then it is gone. All entries below are what the
    // load-browser UI should consume; localization/formatting stays in UI.
    //
    // Parse vs. apply is split explicitly: the save layer's saveRead()
    // fills a SaveState with ZERO game mutation (parse-only), and
    // applySaveState() is the only code that touches the run — loadSlot()
    // composes the two, so a failed parse can never half-load anything.

    // Every loadable slot, NEWEST FIRST, ≤ SAVE_MAX_SLOTS. A corrupt slot
    // is skipped AND its files deleted (one [slots] log line) — the UI
    // never sees it. Read-only: nothing on disk is rewritten or reordered.
    std::vector<SaveMeta> listSaves() const;
    // Parse-only + apply. false = missing/corrupt file, Game untouched.
    // Loading NEVER rewrites/reorders the slot; the next save appends.
    bool loadSlot(const std::filesystem::path& slotPath);
    // Continue / PAUSE_LOAD convenience: listSaves().front() (the newest
    // slot — what the old single-slot loadRun always resumed).
    bool loadRun();
    // Snapshot the run into a BRAND-NEW slot (world screenshot written
    // beside it, best-effort — a failed PNG never fails the save), then
    // prune to SAVE_MAX_SLOTS. Spawn checkpoint, pause save, periodic
    // autosave and the window-close checkpoint all funnel through here.
    bool writeNewSlot();
    // ≥1 loadable slot (dims Continue / 读取 in both menus).
    bool anySaves() const;
    // Drop EVERY slot + screenshot: death and new game — a dead or
    // abandoned run leaves nothing continuable (old single-slot delete,
    // applied to the whole store).
    void clearAllSaves();
    // writeNewSlot(), but only while state_ is Game or Pause — the
    // window-close hook. Menu/Dead frames hold nothing worth writing.
    void autoSaveIfInRun();

private:
    // ── Event handling (called once per pollEvent) ──
    void handleEvents();
    void onKeyPressed(sf::Keyboard::Key key);

    // ── Update (skipped while in the menu; frozen while paused) ──
    void updateGame(float dt);
    // updateGame's sub-steps (game_update.cpp). THE CALL ORDER IS FIXED and
    // lives ONLY in updateGame(): every sequence dependency the code
    // documents — "resolve the district FIRST, from the frame-start
    // position", "combat BEFORE enemy AI", "damage feeds survival BEFORE
    // the death check" — is spelled out in the sub-step bodies and must not
    // be re-ordered. Each sub-step holds its ORIGINAL inline block verbatim;
    // frame-local values are RETURNED (structured bindings in updateGame),
    // never cached in members, so the simulation cannot diverge.
    void updateAutosave(float dt);      // FIRST: the ONLY autoSaveTimer_ advance
    void updateClock(float dt);         // the ONLY timeOfDay_/days_ advance
    // Sleep (R): true while the run is in a Safe district at night with no
    // modal up — i.e. exactly when restUntilDawn() can do something. Draw
    // uses it for the contextual hint, so the key is advertised only where
    // it works (the HUD's no-dead-keys rule).
    bool canRest() const;
    void restUntilDawn();               // skips to 06:00 through updateClock
    // Daily airdrop: keeps chests_ holding EXACTLY the crate for the day the
    // clock shows (a crate lives 06:00 → 06:00). updateClock calls it every
    // tick with announce=true — the dawn swap is the only moment airdropDay_
    // moves forward, so the toast fires exactly once per day. startRun and
    // loadRun reset airdropDay_ to 0 first, then call it with announce=false
    // (a spawn or a load is not an event the player just watched happen).
    void syncAirdrop(bool announce);
    // HUD compass gate: true only while TODAY's crate exists AND still holds
    // something. Before the first dawn there is no crate, and a crate you
    // already emptied is not a destination — the chip must never advertise
    // an errand with nothing at the end of it (the R sleep hint's rule:
    // the surface only ever shows affordances that work).
    bool airdropHudVisible() const;
    // The crate's sentries (updateGame only, after updateHorde): posts
    // AIRDROP_GUARD_COUNT guards for the day the crate belongs to — but ONLY
    // on a frame where the player is standing outdoors in that crate's own
    // room with loot still in the box. Revealed, never simulated: the room-
    // entry alert already runs on "the world reacts when you arrive", and a
    // spawn from updateClock would mutate the enemy list at dawn in a room
    // nobody is watching (the night harness clears that list and counts it,
    // and a fight no one can see is not a fight). Idempotent through
    // spawnAirdropGuards' exact-id check; announces itself in the airdrop
    // toast lane the first time the pack appears.
    void syncAirdropGuards();
    // Midnight horde: consumes hordePending_ (armed by updateClock at the
    // midnight wrap). Runs AFTER updateDistrictAndRoom so the Safe/indoors
    // denial reads THIS frame's district, not last frame's.
    void updateHorde();
    // Task 4: torch fuel — burns while darkness() > TORCH_BURN_DARK_MIN and
    // the SELECTED slot holds a torch; one TORCH_BURN_TICK_SEC of fixed-dt
    // (same determinism policy as the timers around it) spends one dur.
    // Runs after updateClock so this frame's darkness decides.
    void updateTorchBurn(float dt);
    std::tuple<int, int> updateInput(); // (dirR, dirC); no diagonal; focus-gated
    std::tuple<int, int, bool> updateDistrictAndRoom(float dt); // (rr, rc, roomChanged)
    std::tuple<sf::Vector2f, bool> updateSprint(int dirR, int dirC, float dt);
                                        // (before, sprint) + the movement step
    void updateCombat(float dt);        // BEFORE updateEnemiesStep (kill lands first)
    void updateSurvivalStep(float dt, const sf::Vector2f& before, bool sprint);
    bool updateEnemiesStep(float dt, bool roomChanged, int rr, int rc); // false ⇒ death frame
    void updateTraps();                 // placed traps snap on overlapping bodies
    void updateCampfireBurn(float dt);  // each lit campfire spends fuel at night
    void updateFirePatches(float dt);   // molotov bursts burn fuel and hurt boxes
    void updatePickup();                // recompute target + hold-E grab
    void updateNPCTalk();               // recompute talk target every frame
    void updateNPCPatrol(float dt);     // guards pace their lane (clock-driven)
    void updateChestTarget();
    void updateWorkbenchTarget();         // workshop bench under the player
    bool useWorkbench();                  // E at the bench: repair selected weapon
    void updateShopTarget();              // shop barter counter under the player
    bool useShopCounter();                // E at the counter: trade, or explain
    bool useNpcTrade();                   // T in a trader's dialogue: trade, or explain
    // One receipt painter for BOTH barter paths (counter E, trader T): the
    // ShopTradeResult decides the toast copy and the sound, so the two
    // vendors can never drift into saying different things about the same
    // atomic outcome.
    void shopTradeReceipt(const ShopTrade& t, ShopTradeResult r);
    void updateSalvageTarget();           // warehouse salvage press under player
    bool useSalvagePress();               // E at the press: scrap selected weapon
    void updateVigilTarget();             // chapel vigil altar under the player
    bool useChapelVigil();                // E at the altar: meters -> health
    void updateTriageTarget();            // clinic triage cot under the player
    bool useClinicTriage();               // E at the cot: meters -> wound closed
    bool placeTrap();                     // E outdoors: set the selected Placeable
    bool throwMolotov();                  // E outdoors: throw toward player_.dir
    bool throwRattle();                   // E outdoors: ring it, divert the room
    // Shared landing search for both field throws: walk back from `range`
    // toward the player in 10 px steps and return the first point that is
    // clear of walls, the world edge and building footprints AND still at
    // least `minRange` px out. False = nothing legal, caller spends nothing.
    bool findThrowLanding(float range, float minRange, float& landX,
                          float& landY);
    bool litByCampfire() const;           // burning fire within CAMPFIRE_LIGHT_RADIUS
    void updateBuildingTarget();          // door under the player
    void enterBuilding(int idx);          // step inside (generates the interior)
    void exitBuilding();                  // back out at the door
    std::vector<Chest>& activeChests();   // interior chests while inside
    bool interiorBlocked(float l, float t, float r, float b,
                         float cl, float ct, float cr, float cb) const;
    bool onExitMat() const;               // standing on the interior's exit
    void refreshBuildingCleared();        // interior emptied -> cleared flag           // recompute chest under the player
    void updateHudTimers(float dt);     // toast + autosave badge
    void updateCamera(float dt);        // camera lerp + animation + footstep
    // Presentation-only juice: request a shake (magnitude in px, seconds) or
    // a simulation freeze. Both decay in time and never touch the sim camera
    // target; see updateCamera()/run().
    void addShake(float magnitude, float seconds);
    void addHitStop(float seconds);

    // Construction-time asset loading, split out of the constructor for
    // file layout ONLY (behaviour and comments unchanged; the definitions
    // sit next to their own code — item artwork + Water's load-time strip
    // in game_assets.cpp, attack-VFX artwork in game_fx.cpp). Same graceful
    // contracts as before — a missing file costs that one texture/effect.
    void loadItemArt();
    void loadWorldArt(); // NPC + chest sprites (procedural fallback if absent)
    void loadFxTextures();

    // Facing unit vector (screen convention: +y is DOWN) — shared by the
    // attack-VFX pivot in spawnSlash() and run()'s APOC_SWING test target,
    // so the two can never disagree about the facing lane. enemy.cpp keeps
    // its own private copy inside its anonymous namespace.
    static sf::Vector2f facingVec(Dir d);

    // Fresh run: reset player/survival/camera/banner, then enter Game.
    void startRun();

    // ── Save / continue helpers (the public UI-facing block above) ─────
    // Both roots sit beside the executable (findResourceRoot()'s parent —
    // the same base dir save.dat used):
    std::filesystem::path savesDir() const;       // <root>/saves — slot store
    std::filesystem::path legacySavePath() const; // <root>/save.dat — migrated on boot
    // ── Options (settings persistence) ────────────────────────────────
    // Preferences, never run state: loaded ONCE in run() right after
    // audio_.init and BEFORE the APOC_* env pins (validation must beat a
    // stored preference), then written back by every settings change. The
    // file sits beside the executable next to saves/ — same base dir, but
    // deliberately NOT inside the slot store (a preference survives death,
    // new game and load; a save slot does not). See options.hpp.
    std::filesystem::path optionsPath() const;
    Options opts_{}; // the settings screen's live values
    // Push the three volume faders into Audio. Called at boot and on every
    // change (Audio::setVolumes re-volumes the bed already playing, so a
    // mid-run fader move is heard immediately). lang_ is NOT synced here:
    // the language rows toggle it directly and persist it with the rest.
    void applyOptions();
    // opts_ → file, best-effort (a read-only install dir only loses
    // persistence, it never fails a settings click).
    void persistOptions();
    // The one call every settings change makes: apply now, save now.
    void commitOptions() {
        applyOptions();
        persistOptions();
    }
    // Run → SaveState snapshot (writeNewSlot) and back (loadSlot): the two
    // halves the public API composes. applySaveState() is the ONLY code
    // allowed to mutate the run from a parsed snapshot.
    SaveState makeSaveState() const;
    void applySaveState(SaveState&& s);
    // World-view screenshot for one slot (no HUD/pause/menus): preferred
    // source is the postfx scene RT (≤1 frame stale — saves fire during
    // update, the RT holds last frame); fallback renders the world once
    // into a temp RT at write time (postfx off / no frame yet). false ⇒
    // slot is written WITHOUT a png — never blocks the save.
    bool captureSlotShot(const std::filesystem::path& png);
    int  saveSelfTest();    // APOC_SAVE_TEST round-trip harness; 0 = pass
    int  slotsSelfTest();   // APOC_SLOTS_TEST rolling-store harness; 0 = pass
    int  audioSelfTest();   // APOC_AUDIO_TEST harness; 0 = pass
    int  collisionSelfTest(); // APOC_COLLISION_TEST harness; 0 = pass
    int  nightSelfTest();     // APOC_NIGHT_TEST harness; 0 = pass
    int  torchSelfTest();     // APOC_TORCH_TEST harness (3e); 0 = pass
    int  itemsSelfTest();     // APOC_ITEMS_TEST harness part 1 (step B); 0=pass
    int  contentSelfTest();   // …part 2: content batch (herb line + pins); 0=pass
    int  debugSelfTest();     // APOC_DEBUG_TEST harness (task 6); 0 = pass
    int  renderSelfTest();    // APOC_RENDER_TEST harness (text sharpness); 0=pass
    // Env-var harness chain run() delegates to (body in game_selftest.cpp,
    // the harness home): >=0 = process exit code for that APOC_* hook,
    // -1 = none matched and boot continues.
    int  harnessDispatch();

    // ── Save-system UI (browser + return-to-title confirm) ─────────────
    // Both are MODALS layered over an existing state (menu or pause)
    // instead of new GameStates: the frame keeps drawing what is behind
    // them and handleModalKey() takes EVERY key first while one is open,
    // so navigation can never fall through to the entries underneath.
    // All localization/formatting of SaveMeta happens in openBrowser(),
    // once per open — the draw path is pure.
    void openBrowser();  // build the row views (texts + thumbnails) + log
    void closeBrowser(); // drop them: frees all thumbnail textures
    // Craft panel (step D): opens from the LIVE run (state → Pause freezes
    // the world behind it), Esc closes and returns to Game — the panel is
    // transient UI, never a GameState of its own.
    void openCraftModal();
    void closeCraftModal();
    // NPC dialogue: the E-on-a-survivor body, extracted so the screenshot
    // hook can press the SAME entry point instead of poking uiMode_.
    void startTalk();
    void craftSelected(int visibleRow); // Enter/click: craft or say why not
    // World map (Tab): read-only reference over the frozen run; any key or
    // click closes it (same contract as the craft panel, opposite content).
    void openMapModal();
    // Debug panel (task 6): opened from the LIVE run by the menu's 调试模式
    // row (which flags debugMode_ and starts a run) or F1 afterwards; Esc/F1
    // close back to Game. Actions mutate fields the save already carries.
    void openDebugModal();
    void closeDebugModal();
    void debugAction(int row); // row ∈ DEBUG_UI_COUNT, same order as draw
    void closeStory(bool startRunNow); // Story modal exit (always starts the run)
    void closeDialogue();              // Dialogue exit (resets the NPC cursor)
    void closeChestPanel();            // Chest exit (resets the stack cursor)
    void containerSlotClick(int cell, bool rightButton); // MC click in the chest screen
    void bagSlotClick(int slot, bool rightButton);       // MC click in the bag
    // Double-click gather (MC). `dblClickSecond` classifies a click against
    // the previous LEFT click on the same cell/screen within
    // DBL_CLICK_MAX_SEC and spends the pair when it matches; `gatherOnCursor`
    // then pulls the matching stacks of `type` onto held_ across the whole
    // open screen (both halves in a container). Session UI only — never saved.
    bool dblClickSecond(int cell, bool rightButton);
    bool gatherOnCursor(ItemType type);
    void dropHeld();                                    // never lose the cursor stack
    // 开箱方式 / chest looting = 一键全取 (the DEFAULT): E moves the whole
    // container into the bag in one press — no panel, one toast. Returns the
    // ITEMS moved (0 = empty box or full bag, and the caller says which).
    // The Minecraft-style transfer screen is the setting's OTHER value
    // (打开面板), not a deleted feature — see game_craft.cpp.
    int takeAllFromChest();
    void handleModalKey(sf::Keyboard::Key key);
    void activateMainMenuEntry(int id);
    void activatePauseEntry(int id);
    // Settings screen: ONE action for both input paths (Left/Right/Enter on
    // the keyboard side, a click on the row on the pointer side). Faders step
    // ±5, the toggles cycle; every branch ends in commitOptions() — apply to
    // Audio NOW and write the file NOW, so there is nothing to confirm and
    // nothing to lose.
    void settingsAdjust(int row, int dir);
    void onModalClick(sf::Mouse::Button button, sf::Vector2i pos);
    void activateConfirm(); // 确认 → title (no save, by design)
    void cancelConfirm();   // 取消 → back to the pause list, same entry
    void loadBrowserSlot(); // Enter/click on the selected row
    int  modalHover() const;      // row/button under the cursor, -1 = none
    sf::Vector2f logicalMouse() const; // cursor → 800×800 view space
    void drawAutosaveBadge(); // bottom-left ring, both shader paths

    UiModal uiMode_   = UiModal::None; // None | Browser|Confirm|Craft|Debug
    bool    uiFromPause_ = false;      // browser opened from Pause?
    int     browserSel_  = 0;          // last clicked slot row (preview fallback)
    int     craftSel_    = 0;          // craft panel: VISIBLE-row cursor
    int     debugSel_    = 0;          // debug panel: VISIBLE-row cursor
    // Settings screen keyboard cursor (SET_ROWS). Only a FALLBACK: the
    // pointer is the selection everywhere in this game, so it is used solely
    // while the mouse is off every row (drawSettings picks one or the other)
    // and it is reset to the first row each time the screen opens.
    int     setRow_      = 0;
    // Session flag: this run is a DEBUG one (menu row 调试模式 / Debug Mode).
    // SESSION-ONLY on purpose: never serialized (startRun doesn't clear it —
    // the flag lives for the PROCESS, so a death→respawn keeps debugging),
    // and every panel action writes fields the save already carries, so no
    // format change rides on it. Cleared only by process exit.
    bool    debugMode_   = false;
    // Double-click guard: when a click or key opens a modal, the following
    // MouseButtonPressed (the second click of a double-click at the same
    // screen spot) must not fall through onto the surface that just opened.
    // Set by every modal-opening path, cleared at the top of each handleEvents
    // call so it only ever eats exactly one event.
    bool    inputLock_   = false;
    // Double-click gather state (session UI, never saved — save.hpp's omit
    // contract): the previous LEFT click's time and WHERE it landed.
    // `dblClickCell_` is a screen-tagged key so a bag click can never pair
    // with a chest click at the same index, and the reset value (-1) can
    // never equal a real slot:  container cell c (0..71) → key c;
    // bag slot s (0..35)        → key DBL_KEY_BAG + s (=100..135);
    // nothing pending           → -1 (run start, and every screen close).
    // A dedicated CLOCK (not the loop's, which restart()s each frame) so the
    // pair's spacing is real elapsed time — and a self-test can pair two
    // clicks that land microseconds apart.
    int      dblClickCell_ = -1;
    sf::Time dblClickAt_;                                 // when it happened
    sf::Clock dblClickClock_;                             // source of "now"
    static constexpr int DBL_KEY_BAG = 100;              // see above
    std::vector<BrowserSlot> browser_; // built on open, freed on close
    float   badgeTimer_ = 0.f;         // seconds left of the autosave badge

    // ── Rendering ──
    // Framebuffer chooser: default is the unchanged 800×800; APOC_WIN_SCALE /
    // APOC_FULLSCREEN opt into a bigger one (sets fullscreen_ as a side effect,
    // which is why that member is declared before window_). See game.cpp.
    sf::VideoMode pickVideoMode();
    void fitView(sf::Vector2u winSize);
    void renderMenu(float dt); // dt ticks the modal toast (menus don't run updateGame)
    void renderGameAndPause(float dt);
    // World-space draws. `target` is either the window (plain path) or the
    // offscreen scene texture (post path) — the two paths differ ONLY in
    // where the identical draw calls land.
    void drawWorld(sf::RenderTarget& target);
    void drawBuildings(sf::RenderTarget& target);
    void drawInterior(sf::RenderTarget& target);
    void drawGroundItems(sf::RenderTarget& target); // world-space loot squares (+ pickup highlight)
    void drawDivertPulse(sf::RenderTarget& target); // rattle's ringing point (under the bodies)
    void drawNPCs(sf::RenderTarget& target);        // static survivors (+ talk highlight)
    void drawChests(sf::RenderTarget& target);      // world containers (+ open highlight)
    // Zombies + the player, feet-Y sorted so the "lower" body draws on top.
    void drawEntities(sf::RenderTarget& target, float psx, float psy);

    // ── Attack VFX (models/effects/*.png, generated by tools/generate_effects.py) ──
    // spawnSlash()/spawnImpact() are called ONLY from the swing block in
    // updateGame (hit event), updateAttackFx() ages them, drawAttackFx()
    // paints them ON TOP of the entities — still inside the scene RT, so the
    // grade runs over them and the APOC_NO_SHADER path draws the very same
    // sprites straight to the window. fxLive_ is the whole per-frame cost
    // when nothing is happening: one integer compare.
    void spawnSlash();
    void spawnImpact(float worldX, float worldY, bool killed);
    void updateAttackFx(float dt);
    void drawAttackFx(sf::RenderTarget& target, float ox, float oy);

    struct FxImpact { float t = -1.f, x = 0.f, y = 0.f, rot = 0.f;
                      bool big = false; };   // t < 0 = slot free
    struct FxSpark  { float t = -1.f, x = 0.f, y = 0.f, vx = 0.f, vy = 0.f; };
    static constexpr int kFxMaxImpacts = 4;
    static constexpr int kFxMaxSparks  = 24;
    std::array<FxImpact, kFxMaxImpacts> fxImpacts_{};
    std::array<FxSpark,  kFxMaxSparks>  fxSparks_{};
    float slashT_  = -1.f;                  // t < 0 = no arc in the air
    Dir   slashDir_ = Dir::Down;
    float slashX_  = 0.f, slashY_ = 0.f;    // pivot, WORLD coords
    int   fxLive_  = 0;                     // live slots; 0 ⇒ nothing to do
    int   fxSeed_  = 0xC0FFEE;              // spark jitter (deterministic)

    // Texture cache + per-texture ok flags: a missing file costs that one
    // effect, never a crash (same graceful pattern as itemTexOk_).
    std::array<sf::Texture, static_cast<int>(Dir::Count)> fxSlashTex_{};
    std::array<bool, static_cast<int>(Dir::Count)>        fxSlashOk_{};
    sf::Texture fxImpactTex_, fxSparkTex_;
    bool        fxImpactOk_ = false, fxSparkOk_ = false;

    // World art (models/npc/*.png, models/chests/*.png). Every one is
    // OPTIONAL: a missing/failed file leaves its ok flag false and the
    // renderer draws the original procedural shape instead — the same
    // graceful contract as itemTexOk_ and the fx textures.
    static constexpr int kChestFrames = 2; // 0 = closed (holds loot), 1 = open
    std::array<sf::Texture, kChestFrames> chestTex_{};
    std::array<bool, kChestFrames>        chestTexOk_{};
    static constexpr int kNpcTypes = 5;    // == npcDialogueCount(); see story
    std::array<sf::Texture, kNpcTypes>    npcTex_{};
    std::array<bool, kNpcTypes>           npcTexOk_{};

    // Pre-swing flash snapshot (see the swing block in updateGame): an
    // enemy already flashing BEFORE the swing can only come from a save
    // loaded within ENEMY_HIT_FLASH, and must not spawn a phantom impact.
    std::vector<unsigned char> fxFlashBefore_;

    // ── Lantern pool radius (task 3e) — both helpers PURE, no window or
    //    Game state, so APOC_TORCH_TEST drives them directly. ──
    // Target radius (view frac) for a given darkness(): night stop is the
    // TORCH radius when `torch` (selected slot holds a torch), else the
    // plain night radius; the lerp runs on darkness() exactly like before,
    // so dark = 0 collapses BOTH to LANTERN_RADIUS_DAY bit-for-bit and the
    // day frames stay identical.
    static float lanternTargetRadius(float dark, bool torch);
    // One smoothing frame: ease `cur` toward `target` by at most
    // LIGHT_R_SMOOTH_STEP, landing exactly inside one step (no overshoot,
    // no asymptotic crawl). Fixed-frame step → reproducible shader shots.
    static float stepLightRadius(float cur, float target);
    // Visual-only eased pool radius fed to uLightR; < 0 = "not settled
    // yet" (snap to the target on the next render, no boot sweep).
    // Pure presentation — never serialized, like slashT_/fxSeed_.
    float lightROut_ = -1.f;

    // (Re)size the scene texture to the letterboxed viewport in DEVICE
    // pixels so the graded composite is 1:1 with the window at any size.
    // false ⇒ keep the plain render path (never blocks startup).
    bool ensureSceneRT();

    // Perf breakdown (APOC_PERF=1): micros each render stage took last frame.
    struct StageMs { double world = 0, ground = 0, enemy = 0, post = 0, hud = 0, toast = 0; };
    StageMs lastStage_{};
    double  hudSprite_ = 0; // updateHudAlpha (entities have their own stage)
    double  hudBars_   = 0; // drawHud (status bars)
    double  hudHot_    = 0; // drawHotbar

    // ── State ──
    // DECLARED BEFORE window_ ON PURPOSE: the window's constructor argument
    // list calls pickVideoMode(), which sets this flag — and members are
    // initialized in DECLARATION order, so a later placement would hand the
    // window an uninitialized bool and pick the wrong state by luck.
    bool            fullscreen_ = false;
    sf::RenderWindow window_;
    sf::View        baseView_;
    sf::Font        uiFont_;
    bool            uiFontOk_ = false;

    GameState state_ = GameState::Menu;
    Lang      lang_  = Lang::ZH;
    // Opening narration cursor (UiModal::Story): which intro page is up.
    // Reset to 0 every time the story opens, so a skipped story starts over
    // next time instead of resuming mid-sentence.
    int       storyPage_ = 0;

    Player       player_;
    Camera       camera_;
    PlayerSprites sprites_;
    Survival     survival_;
    // Walk-cycle mirror for the footstep hook: compared against
    // player_.stepToggle every frame (seeded in startRun so a fresh spawn
    // can't fire a phantom step).
    bool lastStepToggle_ = false;

    // ── Items: world loot + 9-slot hotbar ──
    std::vector<GroundItem> groundItems_;
    Inventory               inv_;

    // ── NPCs: static world NPCs with dialogue ──
    std::vector<NPC> npcs_;
    int talkNpcIdx_ = -1; // which NPC the player is talking to (-1 = none)

    // Bag cursor (UiModal::Inventory): walks all 36 slots.
    int invCursor_ = 0;

    // ── Chests: the world's loot, in containers ──
    std::vector<Building> buildings_;   // enterable structures on open ground
    int   buildingIdx_ = -1;            // door under the player (-1 = none)
    int   inBuilding_  = -1;            // inside this building (-1 = outside)
    float outX_ = 0.f, outY_ = 0.f;     // where we stood when we went in
    std::vector<sf::FloatRect> interiorWalls_; // the active interior's walls
    std::vector<Chest> chests_;
    int chestIdx_ = -1;      // chest under the player (-1 = none)
    bool workbenchNear_ = false; // workshop bench in reach (inside only)
    bool shopNear_ = false;      // shop barter counter in reach (inside only)
    bool salvageNear_ = false;   // warehouse salvage press in reach (inside only)
    bool vigilNear_ = false;     // chapel vigil altar in reach (inside only)
    bool triageNear_ = false;    // clinic triage cot in reach (inside only)
    ItemStack held_;         // stack on the cursor (MC drag model)

    // ── Enemies: world spawns + melee state ──
    std::vector<Enemy> enemies_;
    float attackCd_     = 0.f; // time until the next swing is allowed
    float attackFlash_  = 0.f; // slash-tint seconds left
    float hurtFlash_    = 0.f; // red damage tint seconds left
    bool  attackNow_    = false; // Space pressed; consumed by updateGame
    // ── Combat feel (render/sim freeze only) ──
    float hitStop_      = 0.f; // simulation freeze seconds left (run() gate)
    float shakeTime_    = 0.f; // seconds left of the current shake
    float shakeDur_     = 0.f; // total duration, for the linear falloff
    float shakeMag_     = 0.f; // px at full strength
    float shakeOffX_    = 0.f; // last frame's offset, removed before lerp
    float shakeOffY_    = 0.f;
    float shakePhase_   = 0.f; // deterministic oscillation clock
    // Pickup: first matched index or -1; each tick consumes ALL items
    // under the player (merging handles space).
    int          pickupIdx_   = -1;
    int          pickupTimer_ = 0;   // frames E must be held before first use
    float        toastTimer_ = 0.f; // seconds left of the last pickup/use toast
    std::string  toast_;

    std::filesystem::path modelsRoot_;
    std::filesystem::path playerDir_;

    // ── Periodic autosave: autoSaveTimer_ is advanced ONLY at the top of
    //    updateGame() (the run loop calls that only while state_ == Game —
    //    pause/menu/dead frames never tick it, so death's save-deletion
    //    stays authoritative). autoSaveSec_ defaults to AUTO_SAVE_SEC and
    //    is overridden ONCE at init by APOC_AUTOSAVE_SEC (>0) — the
    //    established APOC_* test-hook pattern, validation only. ──
    float autoSaveTimer_ = 0.f;
    float autoSaveSec_   = AUTO_SAVE_SEC;

    // ── District banner (retriggered when the player's district changes) ──
    int   lastBlockR_ = -1;
    int   lastBlockC_ = -1;
    float bannerTimer_ = 0.f; // seconds left of BANNER_SHOW

    // ── Room-entry alert: last room index the player occupied (=-1 until
    //    startRun()/loadRun() seed it at the current room so neither path
    //    can fire a phantom alert). updateGame detects the change and
    //    updateEnemies does the release-then-alert. ──
    int lastRoomR_ = -1;
    int lastRoomC_ = -1;

    // Reusable draw shapes (avoid per-frame construction).
    sf::RectangleShape floorRect_;
    sf::RectangleShape wallRect_;

    // ── Scene post-processing (GLSL) ───────────────────────────────────
    // World + loot + sprites render into sceneRT_ and are composited to the
    // window through post_.shader (grade, room-edge ambient, night,
    // lantern, vignette, hurt pulse, grain). HUD/text/menus are drawn
    // afterwards, straight to the window, and are never touched.
    // post_.ok == false ⇒ NONE of this runs: the same draw calls go
    // straight to the window and the old VertexArray night overlay stays
    // (see renderGameAndPause).
    PostFx           post_;
    sf::RenderTexture sceneRT_;     // created/resized lazily (ensureSceneRT)
    sf::Vector2u     sceneRTSize_{0, 0};
    // sceneRT_ currently holds a REAL game frame (set after display() on
    // the post path, dropped by startRun): the preferred screenshot source
    // for writeNewSlot. false ⇒ plain path / no frame yet — capture falls
    // back to a one-off temp render, or skips the PNG entirely.
    bool             sceneRendered_ = false;
    sf::View         sceneView_     // logical 800×800 the scene draws in
        = sf::View(sf::FloatRect({0.f, 0.f},
                                 {static_cast<float>(WIN_W),
                                  static_cast<float>(WIN_H)}));
    float            fxTime_ = 0.f; // seconds since start (grain phase)
    // APOC_SHOTS=1 only: swallow PLAYER input (keyboard + mouse + the
    // polled move/attack/E gates). The WM gives the window focus when a
    // screenshot run starts, so keystrokes typed by ANYTHING else on the
    // machine during the run reach the game — measured poisoning a
    // byte-stable baseline by moving the player 43 px (a stray "S"). The
    // hasFocus() gates all read "true" for a focused window, so the only
    // honest fix is this switch; production paths never set shotDir, so it
    // is inert outside validation. Hook family: APOC_*.
    bool             inputMuted_ = false;

    // ── Item artwork: models/things/<ItemType name>.png (user-made icons,
    //    one file per ItemType — Bread/CannedFood/Water/Medkit), loaded ONCE
    //    in the ctor right after the player sprites. Water.png's white
    //    background is stripped at that load (edge-seeded flood fill, in
    //    memory only — the asset on disk is untouched). itemTexOk_[i] false ⇒
    //    that item draws its ItemDef colour square instead, in BOTH the
    //    world drop and the hotbar slot — the same graceful pattern as
    //    uiFontOk_. Runtime-only state: nothing here is serialized, the save
    //    store is untouched. ──
    std::array<sf::Texture, static_cast<std::size_t>(ItemType::Count)> itemTex_{};
    std::array<bool, static_cast<std::size_t>(ItemType::Count)>        itemTexOk_{};

    float hudAlpha_ = 255.f;

    // ── Day / night cycle (advanced in updateGame alone, so pause/menu/
    //    dead frames freeze it naturally) ──
    float timeOfDay_ = 0.f; // wraps [0,1); 0 = midnight (1.0 = next midnight)
    int   days_      = 1;   // survival-days counter, ticks at midnight (the wrap)
    // Tonight's dusk hint (MC_DUSK_WARN_T..MC_DUSK_WARN_END_T =
    // 20:30..21:00) already shown?
    // The one day/night latch that IS serialized (save format v3 `warn`,
    // see SaveState::nightWarned): armed false, set by updateClock while
    // the clock sits INSIDE the dusk window, re-armed at the midnight wrap
    // — without the save a load at 20:40 would re-pop the hint the player
    // read at 20:31, and with the end bound a load past 21:00 never
    // re-hints at all ("夜幕将至" would be false once it IS night).
    bool  nightWarned_ = false;
    // Horde request armed by updateClock's midnight wrap, spent by
    // updateHorde() in the same frame. Runtime-only on purpose: midnight is
    // crossed while playing, and a save made before the wrap reloads before
    // it — re-deriving from the clock would double-spawn a horde the save
    // already contains on every load of that night.
    bool  hordePending_ = false;
    // Day whose airdrop crate is on the ground (0 = none). NOT serialized:
    // loadRun re-derives it from days_/timeOfDay_ (syncAirdrop), so the save
    // never has to agree with a field it didn't write — the crate itself
    // lives in chests_ and rides the existing v10 container wire format.
    // Runtime bookkeeping for "did the day change" only.
    int   airdropDay_ = 0;
    // Torch fuel timer (task 4): runtime-only accumulator — dur on the
    // STACK is the serialized truth (save v7); this resets in startRun like
    // every other transient and never reaches a file. ONE counter: the tick
    // lives entirely in Cd_ (a second "elapsed" timer was written and never
    // read — dead state, removed in the same batch's self-audit).
    float torchBurnCd_    = 0.f; // -> 0 at the tick boundary (subtracts the
                                 // TICK, keeps the overshoot: no drift
    // Campfire fuel accumulator — the same counter pattern as torchBurnCd_
    // (runtime-only; each fire's `dur` on the ground row is the serialized
    // truth, save v14+). ONE shared Cd_: fires burn in lockstep, and the
    // tick subtracts rather than resets so no overshoot drifts.
    float campfireBurnCd_ = 0.f;
    // Fire-patch (molotov burst) fuel accumulator — same counter pattern,
    // but a SEPARATE Cd_ from the campfires: a patch burns day AND night
    // (no burnGate), so sharing the gated campfire's clock would either
    // charge campfires in daylight or freeze patches at noon. Runtime-only;
    // each patch's `dur` on the ground row is the serialized truth.
    float fireBurnCd_ = 0.f;
    // The LIVE burning patches for this frame — groundItems_ filtered
    // through firePatchCircle right after updateFirePatches runs. Rebuilt
    // every frame (a patch expires when its fuel hits 0), then handed to
    // updateEnemies so fire-shy bodies can walk around what actually burns.
    // A scratch list, never serialized: it is derived from groundItems_.
    std::vector<GroundItem> firePatches_;
    // Eased night factor in [0,1] — smoothstep ramps at 06:00/21:00, night
    // floor with a midnight swell, wrap-around at midnight. Pure, no side
    // effects; the ramp and the overlay palette live together next to the
    // overlay in game_render.cpp.
    float darkness() const;

    // ── Sound effects (one fixed Audio; sounds/ beside models/ and fonts/) ──
    Audio audio_;
};

// ── Task 4 burn primitive — FREE so APOC_TORCH_TEST drives it directly ──
// Spends ONE dur on `slot`'s torch: part 1 counts the FRONT stick down,
// part 2 pops it at 0 and hands the burn to a fresh stick (TORCH_START_DUR
// — one fresh stick per stick, never a fuelless one), part 3 (last stick)
// empties the slot and raises the burn-out toast through the caller's toast
// lane (single-slot rule: it overwrites, like every other toast here) and,
// task 5, a LOW-FUEL ping on the exact dur == TORCH_LOW_FUEL_WARN crossing
// (once per stick, no state). Returns true only on the LAST stick's
// burn-out. Non-torch/empty → no-op.
bool burnDur(Inventory& inv, int slot, Lang lang, Audio& audio,
             std::string& toast, float& toastTimer);
