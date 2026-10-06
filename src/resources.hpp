#pragma once

#include <filesystem>

// Resolve the directory that contains the game's `models/` assets.
// FIX: resolve models/ relative to the executable, and try multiple candidates
// so the game runs from either the build dir or the project root.
// Returns exeDir/models when nothing was found.
std::filesystem::path findResourceRoot(const char* argv0);
