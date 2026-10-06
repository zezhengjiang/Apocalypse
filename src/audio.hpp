#pragma once

#include <SFML/Audio.hpp>

#include <array>
#include <cstddef>
#include <filesystem>
#include <optional>

// ── Sound effects ───────────────────────────────────────────────────
// Ten one-shot SFX, ONE FIXED Voice each. Never put these in a
// reallocating container: sf::Sound keeps a raw pointer into its
// sf::SoundBuffer, and moving a Voice would silently stop a playing
// sound (spec: fixed members only).
//
// Everything in here is failure-soft and non-throwing: a missing file or
// a missing playback device just leaves ok_ = false and the game running
// silent — no exceptions, no aborts, sf::err() stays available for the
// other asset loaders.
class Audio {
public:
    enum class Sfx {
        Step, Swing, Hit, Hurt, Pickup, Use, Fail, Death, MenuMove, Confirm,
        Kill,   // the killing blow (attack batch; appended so the ten
                // shipped ids keep their indexes)
        Count,
    };

    // Load <soundsRoot>/<name>.wav for every SFX, then probe the playback
    // device. False = silent game; logs one line per failure and returns —
    // partial state is fine, the game continues either way. Never throws.
    bool init(const std::filesystem::path& soundsRoot);

    bool available() const { return ok_; }

    // How many of the Count buffers loaded — lets APOC_AUDIO_TEST tell a
    // missing/corrupt file apart from a missing device.
    int loadedCount() const { return loaded_; }

    // One-shot playback: play() restarts a voice that is still sounding
    // (that IS the one-shot semantics we want). No-op when !available() or
    // muted(). Default volume per SFX lives in audio.cpp; `pitch` is
    // transient (1.0 = as authored, e.g. footsteps vary 0.92..1.07).
    void play(Sfx s, float pitch = 1.f);

    // Probe used by the harness: status of the voice right now (there is
    // no Sound::isPlaying() — it is getStatus() == Playing).
    bool isPlaying(Sfx s) const;

    // Mute is a plain stored flag (no sf::Listener calls needed).
    void setMuted(bool m) { muted_ = m; }
    bool muted() const { return muted_; }

private:
    struct Voice {
        sf::SoundBuffer buf;                   // must outlive the sound
        std::optional<sf::Sound> snd;          // sf::Sound has no default ctor
    };
    std::array<Voice, static_cast<int>(Sfx::Count)> voices_{};
    bool ok_ = false, muted_ = false;
    int  loaded_ = 0;
};
