#pragma once

#include "config.hpp" // Lang

// ── Story layer ─────────────────────────────────────────────────────────
// Narrative that the existing systems already imply: the city is cut into
// twenty-five districts (district.cpp), one of them is the Quarantine Zone
// that failed, one is the Last Sanctuary everybody is heading for, and the
// nights get harder the longer you last (DANGER_* in config.hpp). The story
// does not add mechanics — it TELLS the player the rules they are already
// playing by, which is what makes those rules feel like a world instead of
// a difficulty curve.
//
// Everything here is DATA + PURE LOGIC (no SFML, no window), so the page
// navigation and the epilogue bands are pinned by the self-tests instead of
// by screenshots. Rendering lives in ui.cpp (drawStoryPage).
//
// Text is authored bilingual side by side; the font gate checks every glyph.

struct StoryPage {
    const char* zh;
    const char* en;
};

// The opening narration, shown once per NEW run over the main menu. Kept to
// one screen per page: no wrapping code, no page can overflow the 800 px
// view (each line stays under ~26 CJK chars / ~64 Latin).
int  introPageCount();
const StoryPage& introPage(int i); // clamped: never out of range

// Advance one page, clamped at the last page (the caller starts the run when
// `storyAdvance` returns a value equal to count-1 AND the key is pressed
// again — see openStory's contract in game_input.cpp). Pure on purpose.
int storyAdvance(int page, int count);

// ── Death epilogue ─────────────────────────────────────────────────────
// A short line under the death screen, chosen by how many days the run
// survived. Bands (not per-day text) so the writing stays authored rather
// than generated, and so the thresholds are testable.
enum class EpilogueBand {
    FirstNights, // days 1..2  — died in the opening
    LongRun,     // days 3..6  — a real run, still not enough
    Legend,      // days 7+    — reached the far side of the arc
};

EpilogueBand epilogueBand(int days);
const char*  epilogueZh(EpilogueBand b);
const char*  epilogueEn(EpilogueBand b);
