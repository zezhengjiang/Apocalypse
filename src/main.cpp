#include "display_check.hpp"
#include "game.hpp"

// ── Main ───────────────────────────────────────────────────────────
int main(int argc, char** argv) {
    // FIX: fail cleanly instead of SIGABRT + core dump when no display is
    // reachable — SFML aborts inside the RenderWindow
    // constructor in that case and the abort cannot be caught after the fact.
    // Exit 77 = the SKIP convention (CTest SKIP_RETURN_CODE, see
    // CMakeLists.txt): a display-gated self-test must SKIP, not fail, on a
    // headless machine; interactive users still see the message + nonzero.
    if (!canOpenDisplay()) {
        return 77;
    }

    Game game(argc > 0 ? argv[0] : nullptr);
    return game.run();
}