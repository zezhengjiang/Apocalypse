// ── Apocalypse: scene composite / grade ─────────────────────────────────────
// Drawn ONCE per frame over the offscreen SCENE texture (world + ground loot
// + sprites). The HUD, hotbar, toast, banners, menus and every piece of text
// are drawn AFTER this pass, straight to the window, so they never see a
// single one of these operations — the crispness batch (integer placeText()
// anchors, setSmooth(false) font atlas) stays exactly as landed.
//
// PLAIN GLSL 1.10: no `#version` line (SFML forwards the source untouched and
// the default window context is compatibility-profile, not core), so
// gl_FragColor / texture2D / gl_TexCoord are the built-ins we use. The
// texture coordinates come from SFML's built-in vertex shader
// (gl_TexCoord[0], y runs UP in this pipeline — MEASURED: uv.y = 252/255
// at the window top vs 3/255 at the bottom, gl_FragCoord as the dump-row
// anchor. The old "y runs DOWN like every SFML sprite" note was WRONG, and
// that is exactly how the lantern pool got mirrored: CPU-fed values
// (psy/WIN_H) are screen y-DOWN, while uv is y-UP — every CONVERSION below
// flips; texture2D(uScene, uv) needs the RAW v because it is internally
// consistent with how the RT was written (which is why the world picture
// never looked wrong).
//
// Tunables live here on purpose: the program is read from disk at startup, so
// re-tuning the look never needs a rebuild.

uniform sampler2D uScene;    // the offscreen scene texture (CurrentTexture)
uniform vec2  uView;         // logical view size in px (800×800) — doubles as
                             // the room grid: one room == one view
uniform float uTime;         // seconds, grain/dither phase
uniform float uDark;         // darkness() in [0,1]
uniform vec3  uNightTop;     // night sky colour, zenith   (0..1)
uniform vec3  uNightBot;     // night sky colour, horizon  (0..1)
uniform float uNightATop;    // night opacity, zenith
uniform float uNightABot;    // night opacity, horizon
uniform vec2  uLight;        // lantern centre in SCREEN fractions, y-DOWN
                             // (CPU: (psy + h/2)/WIN_H). uv is y-UP (see
                             // the header measurement), so the pool code
                             // flips uv before comparing — NOT this value.
uniform float uLightR;      // lantern pool radius, view fraction (the old
                            // 0.36 is now a CPU-side constant — config.hpp's
                            // LANTERN_RADIUS_DAY/NIGHT, lerped on darkness()
                            // so the island tightens into midnight); inner
                            // edge stays radius/18 = the old 0.02/0.36 pair
uniform float uHurt;         // hurt vignette pulse, 0..1
uniform vec2  uCam;          // camera centre in world px (room-edge ambient)
uniform float uAmbient;      // room-edge ambient strength, 0..1

// Cheap 2D hash — grain/dither without a noise texture.
float hash12(vec2 p) {
    vec3 p3 = fract(vec3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.x + p3.y) * p3.z);
}

void main() {
    vec2 uv = gl_TexCoord[0].xy;
    vec3 c = texture2D(uScene, uv).rgb;

    // ── 1. Gentle grade ──────────────────────────────────────────────
    // A shallow S-curve plus +10% saturation. That is the whole trick:
    // the flat room fills stop reading as poster paint, without crushing
    // shadows or pushing the art into candy.
    c = mix(c, c * c * (3.0 - 2.0 * c), 0.15);
    float lum = dot(c, vec3(0.299, 0.587, 0.114));
    c = mix(vec3(lum), c, 1.10);

    // ── 2. Room-edge ambient ─────────────────────────────────────────
    // World position comes from uv + camera (rooms are exactly one view
    // wide, so uView IS the room grid). The floor darkens as it meets a
    // wall and clears again ~74 logical px in — depth for the flat fills,
    // and a soft threshold shadow at every doorway.
    vec2 world = vec2(uv.x * uView.x + uCam.x - uView.x * 0.5,
                      uv.y * uView.y + uCam.y - uView.y * 0.5);
    // y note: world.y also reads y-UP uv against y-DOWN uCam — but every
    // consumer below is min(q.y, 1.0 - q.y), and mirroring is an INVARIANT
    // of that (min(x,1-x) == min(1-x,x)): every pixel computes the identical
    // value either way. Documented, deliberately NOT "fixed" — a coordinate
    // read with provably zero visual effect doesn't earn a behaviour touch.
    vec2 q = fract(world / uView);
    float edgePx = min(min(q.x, 1.0 - q.x), min(q.y, 1.0 - q.y)) * uView.x;
    c *= 1.0 - uAmbient * (1.0 - smoothstep(14.0, 74.0, edgePx));

    // ── 3. Night ─────────────────────────────────────────────────────
    // Same palette and same darkness() the VertexArray overlay uses in the
    // no-shader fallback, but evaluated PER PIXEL: smooth falloff, and a
    // ±1/255 dither (step 6) so the low-opacity ramp can never band.
    // uLight/uLightR is the lantern: a warm pool around the player whose
    // RADIUS is fed per-frame (dusk-generous → tightest at midnight, so the
    // island visibly closes in as the night deepens). The pool's EFFECT is
    // still gated by uDark below — at full daylight uDark = 0 and this
    // block cannot touch a pixel, which is what keeps the day path identical
    // to the pre-lantern build. Inner edge = radius/18 keeps the exact
    // falloff shape of the old hardcoded smoothstep(0.36, 0.02, …).
    float top  = uv.y; // MEASURED y-UP: 1 at the TOP = zenith, 0 = horizon.
                       // (was `1.0 - uv.y` → the night sky's colour+ALPHA
                       // pair rendered UPSIDE-DOWN — aBot(156) at the zenith
                       // instead of aTop(170) — and disagreed with the
                       // NO_SHADER VertexArray path, which has always drawn
                       // vert(0,0, sky.top, aTop): this line makes the
                       // shader agree with the vertex path again.)
    // ── THE FIX (reported: "walk up, the light walks down") ─────────────
    // uLight arrives y-DOWN from the CPU ((psy + h/2)/WIN_H, screen space),
    // so put uv through the SAME convention BEFORE comparing: the flip used
    // to happen only on one side of `uv - uLight`, mirroring the pool's v
    // axis — radius and falloff were always right, the centre was upside
    // down. Radius/aspect untouched: same inputs, one shared axis.
    float pool = smoothstep(uLightR, uLightR / 18.0,
                            length((vec2(uv.x, 1.0 - uv.y) - uLight) *
                                   vec2(uView.x / uView.y, 1.0)));
    float nA = mix(uNightABot, uNightATop, top) * (1.0 - 0.60 * pool * uDark);
    vec3  nC = mix(uNightBot, uNightTop, top);
    c = mix(c, nC, clamp(nA, 0.0, 1.0));
    c += vec3(1.0, 0.72, 0.38) * pool * uDark * 0.055; // faint warm spill

    // ── 4. Vignette ──────────────────────────────────────────────────
    // Pulls the eye to the middle; deepens after dusk instead of sitting
    // at a fixed strength all day.
    float vd = length(uv - 0.5) * 2.0; // ~1.41 in the corners
    c *= 1.0 - smoothstep(0.74, 1.44, vd) * (0.22 + 0.20 * uDark);

    // ── 5. Hurt pulse ────────────────────────────────────────────────
    // Red bleeding in from the edges, driven by hurtFlash_ — the frame
    // reads "you got bitten" before the pink sprite tint even registers.
    if (uHurt > 0.0)
        c = mix(c, vec3(0.60, 0.07, 0.06),
                uHurt * smoothstep(0.62, 1.34, vd) * 0.80);

    // ── 6. Grain + dither ────────────────────────────────────────────
    // ±1.3/255 of animated noise: a little texture on the flat fills and,
    // more importantly, temporal dither so the night gradient steps
    // invisibly instead of showing contour bands.
    c += (hash12(gl_FragCoord.xy + vec2(fract(uTime) * 173.0)) - 0.5)
         * (2.6 / 255.0);

    gl_FragColor = vec4(clamp(c, 0.0, 1.0), 1.0);
}
