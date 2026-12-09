#pragma once

#include "config.hpp" // Lang

#include <filesystem>

// ── Player options — preferences, never run state ────────────────────────
// The settings screen writes these; the game reads them at boot and on
// every change. They live OUTSIDE the save slots on purpose: a preference
// survives death, new game and load (the C++ port's options file is the
// counterpart of the web build's localStorage), while days_/health_/… are
// run state that dies with the run.
//
// Failure-soft like every other file this game reads: a missing file is
// the defaults, a corrupt line is skipped and keeps its default. Nothing
// here may ever block boot or throw.
struct Options {
    // Volume faders, 0..100 (SFML's scale). master multiplies EVERYTHING,
    // sfx the one-shots, amb the looping beds — same three-bus model as
    // the web build's settings screen.
    int master = 100;
    int sfx    = 100;
    int amb    = 100;

    Lang lang = Lang::ZH; // title/menu language, persisted with the rest

    // Gameplay toggles (all default ON — the shipped behaviour).
    bool shake = true;        // screen shake on hits / hordes
    bool autoPickup = true;   // walk over loot to grab it (no E press)
    int  chestMode = 0;       // E on a container: 0 take-all, 1 open panel
};

// Chest-looting modes (named so the settings row and the E chain agree).
constexpr int CHEST_MODE_AUTO  = 0; // E takes everything, no panel
constexpr int CHEST_MODE_PANEL = 1; // E opens the Minecraft-style transfer

// Read `file` (missing/corrupt → defaults, line-by-line tolerance so a
// future build's extra keys are ignored rather than rejected).
Options loadOptions(const std::filesystem::path& file);

// Write `o` whole (truncating rewrite — the file is seven lines). Returns
// false on I/O failure; the caller treats that as non-fatal (a read-only
// install dir must not break the game, it only loses persistence).
bool saveOptions(const std::filesystem::path& file, const Options& o);
