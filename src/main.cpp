#include "display_check.hpp"
#include "game.hpp"

// ── Main ───────────────────────────────────────────────────────────
int main(int argc, char** argv) {
    // FIX: fail cleanly (exit 1, message) instead of SIGABRT + core dump when
    // no display is reachable — SFML aborts inside the RenderWindow
    // constructor in that case and the abort cannot be caught after the fact.
    if (!canOpenDisplay()) {
        return 1;
    }

    Game game(argc > 0 ? argv[0] : nullptr);
    return game.run();
}