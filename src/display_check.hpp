#pragma once

// ── Pre-flight display probe (Linux/X11) ─────────────────────────────
// FIX: SFML 3.1 std::abort()s INSIDE the sf::RenderWindow constructor when it
// cannot open the X display (prints "Failed to open X11 display; make sure the
// DISPLAY environment variable is set correctly", then SIGABRT + core dump).
// abort() from library code cannot be intercepted, so run the very same
// XOpenDisplay() check BEFORE constructing the window and exit with an
// actionable message instead of crashing.
// Observed trigger: a sandbox that replaces /tmp (e.g. `bwrap --tmpfs /tmp`)
// hides /tmp/.X11-unix/X0 while DISPLAY stays set, so XOpenDisplay fails.
// Returns false (with a message on stderr) when no display is reachable;
// returns true when the display looks usable or when the probe cannot be
// established (never worse than SFML's own abort).
bool canOpenDisplay();
