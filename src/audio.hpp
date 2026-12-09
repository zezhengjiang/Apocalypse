#pragma once

#include <SFML/Audio.hpp>

#include <array>
#include <cstddef>
#include <filesystem>
#include <optional>

// ── Sound effects + ambience ────────────────────────────────────────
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
        Horde,  // the midnight war-horn (appended: same index-stability rule)
        Count,
    };

    // The two ambient beds. These are NOT Sfx: they LOOP for as long as
    // their phase lasts (the one-shot restart semantics would make a loop
    // stutter every few seconds), so they get their own voices, their own
    // volumes and a setLoop() the SFX voices never touch.
    enum class Amb { Day, Night, Count };

    // Load <soundsRoot>/<name>.wav for every SFX + ambience bed, then probe
    // the playback device. False = silent game; logs one line per failure and
    // returns — partial state is fine, the game continues either way. Never
    // throws.
    bool init(const std::filesystem::path& soundsRoot);

    bool available() const { return ok_; }

    // How many of the Count buffers loaded — lets APOC_AUDIO_TEST tell a
    // missing/corrupt file apart from a missing device.
    int loadedCount() const { return loaded_; }

    // One-shot playback: play() restarts a voice that is still sounding
    // (that IS the one-shot semantics we want). No-op when !available() or
    // muted(). Default volume per SFX lives in audio.cpp; `pitch` is
    // transient (1.0 = as authored, e.g. footsteps vary 0.92..1.07).
    void play(Sfx s, float pitch);

    // Probe used by the harness: status of the voice right now (there is
    // no Sound::isPlaying() — it is getStatus() == Playing).
    bool isPlaying(Sfx s) const;

    // Ambience: starts `a` looping (and stops the opposite bed). Safe to
    // call every frame with the SAME phase — a no-op then, not a restart,
    // which is what lets the caller drive it from darkness() directly.
    // Mute and !ok_ silence it like play(); Amb::Count stops both beds.
    void ambience(Amb a);

    // True when the bed is currently the one playing (harness probe).
    // Reads the SOUND's status, not just the intent flag, so a bed that
    // failed to start (or was restarted from 0 by a stray same-bed call
    // that raced a stop) is caught by the audio selftest.
    bool isAmbience(Amb a) const;

    // Harness-only: how many FRAME-COUNTED restarts the beds took since
    // init — ambience() with the SAME bed must be a free no-op (the caller
    // drives it every frame), so this counter may only move on a real
    // phase change. Exposed because "no restart" is the contract, and only
    // the class can observe one.
    int ambienceStarts() const { return ambStarts_; }

    // Mute is a plain stored flag (no sf::Listener calls needed).
    void setMuted(bool m) { muted_ = m; }
    bool muted() const { return muted_; }

    // ── Volume faders (settings screen) ──────────────────────────────
    // Three buses on SFML's 0..100 scale: `master` multiplies everything,
    // `sfx` the one-shots, `amb` the looping beds. Applied as a multiplier
    // over the authored per-sound levels in audio.cpp (kVolumes /
    // kAmbVolumes), so the mix balance between sounds never changes — the
    // faders only scale buses. A bed ALREADY playing is re-volumed in
    // place; ambience() only sets volume when it starts a bed, so without
    // this the ambience fader would wait for the next phase change.
    void setVolumes(float master, float sfx, float amb);

    // Harness probes: the LIVE volume of a voice/bed (sf::Sound::getVolume
    // reports what was last set, which is exactly the contract under test:
    // fader × authored level, updated in place).
    float voiceVolume(Sfx s) const;
    float bedVolume(Amb a) const;

private:
    struct Voice {
        sf::SoundBuffer buf;                   // must outlive the sound
        std::optional<sf::Sound> snd;          // sf::Sound has no default ctor
    };
    std::array<Voice, static_cast<int>(Sfx::Count)> voices_{};
    std::array<Voice, static_cast<int>(Amb::Count)> amb_{}; // loop beds
    bool ok_ = false, muted_ = false;
    int  loaded_ = 0;
    std::optional<Amb> ambNow_;   // which bed is playing (nullopt = none)
    int  ambStarts_ = 0;          // real bed starts (same-bed no-ops excluded)
    float volMaster_ = 1.f, volSfx_ = 1.f, volAmb_ = 1.f; // 0..1 faders
};
