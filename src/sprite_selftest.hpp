#pragma once

#include <filesystem>

namespace sf { class RenderWindow; }
class PlayerSprites;

// Offscreen pixel self-test for the sprite pipeline (APOC_SELFTEST=1).
//
// Draws every [dir][frame] sprite into a RenderTexture with the SAME code
// the game uses, reads the pixels back, and asserts:
//   1) rendered aspect == source aspect (uniform scale, no stretching);
//   2) rendered content fits SPRITE_PX²;
//   3) the anchor puts every edge where the source art predicts (the
//      pixel-stable edge must not move between animation frames).
//
// Exits 0 on PASS, 1 on FAIL — no window focus or screenshot tooling needed.
// Returns false when APOC_SELFTEST is not set (caller continues normally).
bool runSpriteSelfTest(class sf::RenderWindow& window,
                       const class PlayerSprites& sprites,
                       const std::filesystem::path& playerDir,
                       int& exitCode);
