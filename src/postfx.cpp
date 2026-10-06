#include "postfx.hpp"

#include <cstdlib>

namespace {

// Colour → 0..1 for the vec3 uniforms (the shader works in linear-ish float
// space, the game hands it the same 0..255 sf::Color it draws with).
float chan(std::uint8_t v) { return static_cast<float>(v) / 255.f; }

} // namespace

bool PostFx::init(const std::filesystem::path& shadersDir) {
    // Established APOC_* validation hook: force the plain render path (and
    // prove the fallback still boots) without rebuilding.
    if (const char* v = std::getenv("APOC_NO_SHADER"); v && *v && *v != '0') {
        status = "off (APOC_NO_SHADER)";
        return false;
    }
    if (!sf::Shader::isAvailable()) {
        status = "no GLSL on this driver";
        return false;
    }

    const std::filesystem::path file = shadersDir / "postfx.frag";
    if (!shader.loadFromFile(file, sf::Shader::Type::Fragment)) {
        // sf::loader already printed the compiler log to sf::err().
        status = "compile failed: " + file.generic_string();
        return false;
    }

    shader.setUniform("uScene", sf::Shader::CurrentTexture);
    ok = true;
    status = "ok";
    return true;
}

void PostFx::apply(const Frame& f) {
    if (!ok)
        return;
    shader.setUniform("uView", f.view); // room grid + logical size
    shader.setUniform("uTime", f.time);
    shader.setUniform("uDark", f.dark);
    shader.setUniform("uNightTop",
                      sf::Vector3f(chan(f.nightTop.r), chan(f.nightTop.g),
                                   chan(f.nightTop.b)));
    shader.setUniform("uNightBot",
                      sf::Vector3f(chan(f.nightBot.r), chan(f.nightBot.g),
                                   chan(f.nightBot.b)));
    shader.setUniform("uNightATop", f.nightATop);
    shader.setUniform("uNightABot", f.nightABot);
    shader.setUniform("uLight", f.light);
    shader.setUniform("uLightR", f.lightR); // lantern pool radius (view frac)
    shader.setUniform("uHurt", f.hurt);
    shader.setUniform("uCam", f.camera);
    shader.setUniform("uAmbient", f.ambient);
}
