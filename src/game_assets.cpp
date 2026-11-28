// ── Construction-time item artwork ─────────────────────────────────────────
// The Water.png load-time background strip (edge-seeded flood fill) and
// loadItemArt(): one RGBA file per ItemType from models/things/, loaded ONCE
// from the constructor. A missing file costs exactly that item's colour-square
// fallback — same graceful contract as uiFontOk_, never a crash.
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

// ── Water.png load-time background strip ──────────────────────────────
// Water.png's exporter can only write an opaque WHITE background, so the
// icon would otherwise draw as a white 26×26 block. The SOURCE FILE IS NEVER
// MODIFIED — the strip runs once, here, on the sf::Image between
// loadFromFile() and tex.loadFromImage().
//
// A global white colour-key is FORBIDDEN: the bottle's own highlights and
// label are white too and sit INSIDE the object, so a plain
// "every pixel with r,g,b >= 245 → transparent" pass would punch holes in the
// artwork. What separates background from object is CONNECTIVITY: only the
// background white is 4-connected to the image border. Hence an EDGE-SEEDED
// flood fill — border pixels are the seeds, expansion walks only to
// qualifying 4-neighbours, and only pixels actually reached are cleared.
// Iterative (explicit stack): 344×415 ≈ 142k pixels, no recursion.
namespace {

// May this pixel be part of the BACKGROUND? alpha == 0 (already transparent)
// or all of r,g,b >= 245 (near-white within compression/AA tolerance).
// NOTE: this test alone does NOT clear anything — it only gates which pixels
// the edge flood may consume, which is what shields the interior white.
bool isStripBackground(const sf::Color& c) {
    return c.a == 0 || (c.r >= 245 && c.g >= 245 && c.b >= 245);
}

// Edge-seeded, 4-connected, iterative flood. Consumed pixels get alpha = 0
// and NOTHING else is touched (RGB preserved, so the AA fringe under the
// bottle keeps its colour). Returns the number of pixels stripped.
std::size_t stripBackgroundFlood(sf::Image& img) {
    const sf::Vector2u sz = img.getSize();
    const unsigned w = sz.x;
    const unsigned h = sz.y;
    if (w == 0 || h == 0) return 0;

    const std::size_t n = static_cast<std::size_t>(w) * h;
    std::vector<std::uint8_t> seen(n, 0);
    // Explicit LIFO stack of pixel indices. seen[] is set at PUSH time, so
    // no pixel is ever queued twice and the stack stays bounded by the
    // frontier, not by the image area.
    std::vector<std::uint32_t> stack;
    stack.reserve(1024);

    const auto idx = [w](unsigned x, unsigned y) {
        return static_cast<std::size_t>(y) * w + x;
    };
    // Queue a pixel only if it qualifies as background and isn't queued yet.
    const auto trySeed = [&](unsigned x, unsigned y) {
        const std::size_t i = idx(x, y);
        if (seen[i]) return;
        if (!isStripBackground(img.getPixel({x, y}))) return;
        seen[i] = 1;
        stack.push_back(static_cast<std::uint32_t>(i));
    };

    // Seeds: EVERY qualifying pixel on the image border (all four edges).
    for (unsigned x = 0; x < w; ++x) {
        trySeed(x, 0);
        trySeed(x, h - 1);
    }
    for (unsigned y = 0; y < h; ++y) {
        trySeed(0, y);
        trySeed(w - 1, y);
    }

    std::size_t stripped = 0;
    while (!stack.empty()) {
        const std::uint32_t i = stack.back();
        stack.pop_back();
        const unsigned x = i % w;
        const unsigned y = i / w;
        const sf::Color c = img.getPixel({x, y});
        img.setPixel({x, y}, sf::Color(c.r, c.g, c.b, 0)); // alpha only
        ++stripped;
        // 4-connectivity (no diagonals): expand to qualifying neighbours.
        if (x > 0)     trySeed(x - 1, y);
        if (x + 1 < w) trySeed(x + 1, y);
        if (y > 0)     trySeed(x, y - 1);
        if (y + 1 < h) trySeed(x, y + 1);
    }
    return stripped;
}

// Post-condition 1: every corner pixel is transparent — the flood really did
// start from (and clear) the border, not from somewhere inside the object.
bool cornersTransparent(const sf::Image& img) {
    const sf::Vector2u sz = img.getSize();
    if (sz.x == 0 || sz.y == 0) return false;
    const sf::Vector2u corners[4] = {{0u, 0u}, {sz.x - 1, 0u},
                                     {0u, sz.y - 1}, {sz.x - 1, sz.y - 1}};
    for (const sf::Vector2u c : corners)
        if (img.getPixel(c).a != 0) return false;
    return true;
}

// Post-condition 2: at least one fully opaque pixel survives — the flood ate
// background only and the bottle itself is still there.
bool objectPresent(const sf::Image& img) {
    const sf::Vector2u sz = img.getSize();
    for (unsigned y = 0; y < sz.y; ++y)
        for (unsigned x = 0; x < sz.x; ++x)
            if (img.getPixel({x, y}).a == 255) return true;
    return false;
}


} // namespace

void Game::loadItemArt() {
    // ── Item artwork: models/things/<ItemType name>.png — the user-made
    //    item icons, one RGBA file per ItemType (filenames match the enum
    //    names exactly: Bread / CannedFood / Water / Medkit). Loaded ONCE
    //    here, right after the player sprites. loadFromFile returns false
    //    instead of throwing, so a missing file costs only that item's
    //    colour-square fallback and the game keeps running (the same
    //    graceful pattern as uiFontOk_ below). setSmooth(true): the art is
    //    ~344px-class and drawn into a 26px box, so it needs good
    //    minification.
    //    Water.png is the one exception: its exporter can only write an
    //    opaque WHITE background, so it goes through the load-time strip
    //    below — an EDGE-SEEDED flood fill clears exactly the white that is
    //    4-connected to the image border (see stripBackgroundFlood(), which
    //    also documents why a global white colour-key is forbidden: the
    //    bottle's white highlights/label are INSIDE the object and only
    //    border connectivity separates background from artwork). The source
    //    asset on disk is deliberately left untouched; the strip happens
    //    purely in memory, before tex.loadFromImage(). Bread/CannedFood/
    //    Medkit already ship proper alpha and stay on the direct
    //    loadFromFile path, unprocessed. ──
    constexpr const char* kItemTexNames[] = {
        "Bread", "CannedFood", "Water", "Medkit",
        // Step B materials (file names = enum names, see items.hpp). No PNG
        // on disk yet → those four report "[itemtex] missing …" at boot and
        // draw their ItemDef colour square everywhere — the graceful
        // fallback, never a crash. tools/generate_item_placeholders.py drops
        // stand-in art in place until real art arrives.
        "Cloth", "Plank", "MetalParts", "Alcohol",
        // Step C weapons — placeholder art already shipped by the item-icon
        // script (tools/generate_item_placeholders.py), so 11/11 load.
        "Bat", "IronPipe", "Knife",
        // Step D crafted results (bandage/torch placeholders likewise on disk).
        "Bandage", "Torch",
        // Content batch: herb + poultice (placeholders from the same script).
        "Herb", "Poultice",
        // Content batch 2: rope → spear line + the alcohol/herb heal.
        "Rope", "Spear", "Antiseptic",
        // Combat prep (v17): the placed bear trap.
        "BearTrap",
        // Combat prep (v18): the placed campfire.
        "Campfire",
        // Combat prep (v19): the thrown molotov.
        "Molotov",
        // Diversion (v20): the thrown rattle.
        "Rattle",
        // The librarian's promise (v22): the salvaged hardcover.
        "Book"};
    // Per-entry: strip the white background at load time? True ONLY for
    // Water (the white-background one); every other shipped file has real
    // alpha (the four new ones arrive transparent or missing entirely).
    constexpr bool kItemTexStripBg[] = {false, false, true, false,
                                        false, false, false, false,
                                        false, false, false,
                                        false, false,
                                        false, false,
                                        false, false, false,
                                        false,
                                        false,
                                        false,
                                        false,
                                        false};
    static_assert(sizeof(kItemTexNames) / sizeof(*kItemTexNames) ==
                      static_cast<std::size_t>(ItemType::Count),
                  "kItemTexNames must cover every ItemType, in enum order");
    static_assert(sizeof(kItemTexStripBg) / sizeof(*kItemTexStripBg) ==
                      static_cast<std::size_t>(ItemType::Count),
                  "kItemTexStripBg must cover every ItemType, in enum order");
    int itemTexLoaded = 0;
    std::string stripNote; // Water's strip evidence for the [itemtex] line
    for (std::size_t i = 0; i < itemTex_.size(); ++i) {
        const std::filesystem::path p =
            modelsRoot_ / "things" / (std::string(kItemTexNames[i]) + ".png");
        bool ok = false;
        if (kItemTexStripBg[i]) {
            // Water: load → edge-flood strip → verify → upload. The two
            // post-conditions double as the evidence in the log line: a
            // transparent corner proves the border was the seed, and a
            // surviving fully-opaque pixel proves the object wasn't eaten.
            // If either fails, treat it as a load failure (colour-square
            // fallback) rather than ship a half-stripped icon.
            sf::Image img;
            if (img.loadFromFile(p.string())) {
                const std::size_t stripped = stripBackgroundFlood(img);
                const bool cornerOk = cornersTransparent(img);
                const bool objectOk = objectPresent(img);
                const char* cornerStr = cornerOk ? "transparent" : "opaque";
                const char* objectStr = objectOk ? "present" : "missing";
                ok = cornerOk && objectOk && itemTex_[i].loadFromImage(img);
                if (ok) {
                    stripNote = std::string("Water bg: ") +
                                std::to_string(stripped) +
                                " px stripped, corner=" + cornerStr +
                                ", object=" + objectStr;
                } else {
                    stripNote = std::string("Water bg: FAILED (corner=") +
                                cornerStr + ", object=" + objectStr +
                                ") — colour-square fallback";
                    sf::err() << "[itemtex] " << kItemTexNames[i]
                              << " bg strip post-condition failed (corner="
                              << cornerStr << ", object=" << objectStr
                              << ") — colour-square fallback" << std::endl;
                }
            } else {
                sf::err() << "[itemtex] missing " << p.generic_string()
                          << " — colour-square fallback for "
                          << kItemTexNames[i] << std::endl;
            }
        } else {
            ok = itemTex_[i].loadFromFile(p.string());
            if (!ok)
                sf::err() << "[itemtex] missing " << p.generic_string()
                          << " — colour-square fallback for "
                          << kItemTexNames[i] << std::endl;
        }
        if (ok) {
            itemTex_[i].setSmooth(true);
            // Mip chain — REQUIRED now that the generated placeholders are
            // authored at 128px (4x their 32px hotbar box). At that ratio a
            // bilinear read samples 4 texels out of 16 and the icon crawls
            // and shimmers on the floor (26px) and in the hotbar (32px); the
            // chain samples the average of the source footprint instead. Same
            // call, and the same tolerant failure mode, as player_sprites.cpp
            // and game_fx.cpp: a driver that cannot build mips still gets
            // linear minification, which is merely worse, not broken.
            if (!itemTex_[i].generateMipmap())
                std::cerr << "[itemtex] mipmap failed: " << p.generic_string()
                          << std::endl;
            itemTexOk_[i] = true;
            ++itemTexLoaded;
        }
    }
    std::cout << "[itemtex] " << itemTexLoaded << "/" << itemTex_.size()
              << " loaded";
    if (!stripNote.empty()) std::cout << ", " << stripNote;
    std::cout << std::endl;
}

// ── World art: NPC + chest sprites ─────────────────────────────────────
// Both are OPTIONAL. Every load failure leaves its ok flag false, and the
// renderer falls back to the procedural shapes it drew before this art
// existed (drawNPCs / drawChests) — so a missing file costs appearance, not
// correctness, exactly like itemTexOk_ and the fx textures.
//
// Chests are shipped as real RGBA (128x128, transparent, content flush to the
// bottom); NPCs are prepared by tools/prepare_npc_sprites.py into the
// player's own canvas (190x307, feet on the bottom edge), which is why one
// anchor and one scale serve both characters.
void Game::loadWorldArt() {
    const std::filesystem::path chestDir = modelsRoot_ / "chests";
    const char* kChestNames[kChestFrames] = {"chest_closed", "chest_open"};
    int chestsLoaded = 0;
    for (int i = 0; i < kChestFrames; ++i) {
        const auto p = chestDir / (std::string(kChestNames[i]) + ".png");
        if (chestTex_[i].loadFromFile(p.string())) {
            chestTex_[i].setSmooth(true);
            // 128 -> 26 is a 4.9x minification: without a mip chain the
            // planks crawl as the camera moves (same reason item textures
            // grew one when they went to 128 px).
            if (!chestTex_[i].generateMipmap())
                sf::err() << "[worldart] mipmap failed: " << p.generic_string()
                          << std::endl;
            chestTexOk_[i] = true;
            ++chestsLoaded;
        } else {
            sf::err() << "[worldart] missing " << p.generic_string()
                      << " — procedural chest" << std::endl;
        }
    }

    // Order MUST match kNPCDialogue in items.cpp (id -> file):
    //   0 settler  1 trader  2 medic  3 guard  4 librarian
    const std::filesystem::path npcDir = modelsRoot_ / "npc";
    const char* kNpcNames[kNpcTypes] = {"settler", "trader", "medic", "guard",
                                        "librarian"};
    int npcsLoaded = 0;
    for (int i = 0; i < kNpcTypes; ++i) {
        const auto p = npcDir / (std::string(kNpcNames[i]) + ".png");
        if (npcTex_[i].loadFromFile(p.string())) {
            npcTex_[i].setSmooth(true);
            if (!npcTex_[i].generateMipmap())
                sf::err() << "[worldart] mipmap failed: " << p.generic_string()
                          << std::endl;
            npcTexOk_[i] = true;
            ++npcsLoaded;
        } else {
            sf::err() << "[worldart] missing " << p.generic_string()
                      << " — procedural survivor" << std::endl;
        }
    }

    // The table and this file list are edited in different TUs; a mismatch
    // would silently draw the wrong survivor, so say it out loud.
    if (npcDialogueCount() != kNpcTypes)
        sf::err() << "[worldart] npcDialogueCount()=" << npcDialogueCount()
                  << " but kNpcTypes=" << kNpcTypes
                  << " — sprite ids may be off" << std::endl;

    std::cout << "[worldart] chests " << chestsLoaded << "/" << kChestFrames
              << ", npcs " << npcsLoaded << "/" << kNpcTypes << std::endl;
}
