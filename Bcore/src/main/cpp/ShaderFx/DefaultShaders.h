#pragma once

#define SHADERFX_PRESET_TAG "ShaderFx preset v4"

#define SHADERFX_COMMON_BODY R"(
vec3 tap(vec2 o) { return texture(uTex, vUv + o * uTexel).rgb; }
float luma(vec3 c) { return dot(c, vec3(0.2126, 0.7152, 0.0722)); }
float hash(highp vec2 p) { return fract(52.9829189 * fract(dot(p, vec2(0.06711056, 0.00583715)))); }

void main() {
    vec3 c = texture(uTex, vUv).rgb;
    float noise = hash(gl_FragCoord.xy);

    // Contrast-adaptive sharpening: sharpens real edges, leaves flat or grainy areas alone.
    if (SHARPEN > 0.0) {
        vec3 n = tap(vec2(0.0, 1.0)), s = tap(vec2(0.0, -1.0));
        vec3 e = tap(vec2(1.0, 0.0)), w = tap(vec2(-1.0, 0.0));
        vec3 mn = min(c, min(min(n, s), min(e, w)));
        vec3 mx = max(c, max(max(n, s), max(e, w)));
        vec3 amp = sqrt(clamp(min(mn, 1.0 - mx) / max(mx, vec3(1e-4)), 0.0, 1.0));
        vec3 wgt = -amp / mix(8.0, 5.0, SHARPEN);
        c = clamp((c + (n + s + e + w) * wgt) / (1.0 + 4.0 * wgt), 0.0, 1.0);
    }

    // Depth effects - only when the scene depth buffer was captured this frame.
    if (uDepthValid > 0.5) {
        float raw = rawDepth(vUv);
        float dist = linearDepth(vUv);
        float sky = step(0.99999, raw);

        // Ambient occlusion: darkens creases and contact points. Computed at half resolution
        // in its own pass (using AO_RADIUS / AO_THICKNESS from this file); uAO is visibility.
        if (AO > 0.0) c *= mix(1.0, texture(uAO, vUv).r, AO);

        // Depth of field: softly blurs the distance behind the focus point (screen centre).
        if (DOF > 0.0) {
            float focus = linearDepth(vec2(0.5, 0.42));
            float blur = smoothstep(focus * DOF_START, focus * DOF_START + DOF_RANGE, dist) * DOF;
            c = mix(c, textureLod(uTex, vUv, 1.0 + 2.0 * blur).rgb, blur);
        }

        // Atmospheric haze tinted by the sky colour, so it matches the time of day. uSky is the
        // sky colour remembered over time (sky pixels only), so the haze keeps the right colour
        // when the camera looks down and no sky is on screen.
        if (FOG > 0.0) {
            vec4 skyMemory = texture(uSky, vec2(0.5));
            vec3 skyColor = skyMemory.a > 0.5 ? skyMemory.rgb : FOG_TINT;
            vec3 fogColor = mix(skyColor, FOG_TINT, 0.35);
            float f = (1.0 - exp(-max(dist - FOG_START, 0.0) * FOG_DENSITY)) * (1.0 - sky);
            c = mix(c, fogColor, f * FOG);
        }
    }

    // Bloom (config: bloom / bloom_threshold / bloom_radius).
    vec3 g = texture(uBloom, vUv).rgb * GLOW;
    c = 1.0 - (1.0 - c) * (1.0 - clamp(g, 0.0, 1.0));   // screen blend

    c *= BRIGHTNESS;

    // Saturation, plus vibrance which boosts muted colours more than already-vivid ones.
    float l = luma(c);
    float sat = max(c.r, max(c.g, c.b)) - min(c.r, min(c.g, c.b));
    c = clamp(mix(vec3(l), c, SATURATION + VIBRANCE * (1.0 - sat)), 0.0, 1.0);

    // Filmic S-curve contrast.
    c = mix(c, c * c * (3.0 - 2.0 * c), CONTRAST);

    // Split toning: tint shadows and highlights separately.
    c += mix(SHADOW_TINT, HIGHLIGHT_TINT, smoothstep(0.15, 0.85, luma(c)));

    // Colour LUT (config: lut=<file>.cube, lut_strength).
    c = applyLut(c);

    // Vignette (aspect-corrected so it suits the wide screen).
    vec2 d = (vUv - 0.5) * vec2(uResolution.x / uResolution.y, 1.0);
    c *= 1.0 - VIGNETTE * smoothstep(0.45, 1.35, length(d));

    // Dither so gradients stay smooth after quantisation.
    c += (noise - 0.5) * DITHER / 255.0;

    fragColor = vec4(clamp(c, 0.0, 1.0), 1.0);
}
)"

// Enhanced works in the captured display range. Preserve endpoints and avoid
// introducing a second exposure transform or forcing the user's bloom switch.
#define SHADERFX_ENHANCED_BODY R"(
vec3 tap(vec2 o) { return texture(uTex, vUv + o * uTexel).rgb; }
float luma(vec3 c) { return dot(c, vec3(0.2126, 0.7152, 0.0722)); }
float hash(highp vec2 p) { return fract(52.9829189 * fract(dot(p, vec2(0.06711056, 0.00583715)))); }

void main() {
    vec3 scene = texture(uTex, vUv).rgb;
    vec3 c = scene;
    float noise = hash(gl_FragCoord.xy);

    // Contrast-adaptive sharpening: sharpens real edges, leaves flat or grainy areas alone.
    if (SHARPEN > 0.0) {
        vec3 n = tap(vec2(0.0, 1.0)), s = tap(vec2(0.0, -1.0));
        vec3 e = tap(vec2(1.0, 0.0)), w = tap(vec2(-1.0, 0.0));
        vec3 mn = min(c, min(min(n, s), min(e, w)));
        vec3 mx = max(c, max(max(n, s), max(e, w)));
        vec3 amp = sqrt(clamp(min(mn, 1.0 - mx) / max(mx, vec3(1e-4)), 0.0, 1.0));
        vec3 wgt = -amp / mix(8.0, 5.0, SHARPEN);
        c = clamp((c + (n + s + e + w) * wgt) / (1.0 + 4.0 * wgt), 0.0, 1.0);
    }

    if (uDepthValid > 0.5 && rawDepth(vUv) < 0.99999) {
        highp float dist = linearDepth(vUv);
        // Sample opposite points at full resolution. Only nearby, continuous
        // surfaces can shade one another. Reject a pair across a silhouette.
        if (AO > 0.0 && AO_RADIUS > 0.0 && dist < 26.0) {
            highp float radius = clamp(AO_RADIUS * uResolution.y * 0.35 / max(dist,1.0),1.0,8.0);
            highp float thickness = max(AO_THICKNESS,0.01);
            highp vec2 dir = vec2(1.0,0.0);
            highp float shadow = 0.0;
            for (int i=0; i<4; ++i) {
                highp vec2 offset = round(dir*radius)*uTexel;
                if (all(lessThan(abs(vUv-0.5)+abs(offset),vec2(0.5)))) {
                    highp float a = dist-linearDepth(vUv+offset);
                    highp float b = dist-linearDepth(vUv-offset);
                    highp float jump = max(abs(a),abs(b))/thickness;
                    highp float bend = (a+b)/thickness;
                    shadow += (1.0-smoothstep(0.45,1.0,jump))*smoothstep(0.05,0.55,bend);
                }
                dir = mat2(0.70710678,0.70710678,-0.70710678,0.70710678)*dir;
            }
            float fade = 1.0-smoothstep(8.0,26.0,dist);
            c *= 1.0 - AO*fade*min(shadow*0.25,0.50);
        }
        if (FOG > 0.0 && dist > FOG_START) {
            vec4 sky = texture(uSky,vec2(0.5));
            vec3 tint = vec3(0.69,0.77,0.86);
            if (sky.a > 0.5) tint = mix(tint,sky.rgb,0.65);
            float fade = 1.0-exp(-(dist-FOG_START)*FOG_DENSITY);
            c = mix(c,tint,FOG*fade);
        }
    }
    // Reuse the scene mip chain for local light diffusion. At LOD 0
    // the difference vanishes, including when mipmaps are disabled.
    vec3 soft = textureLod(uTex, vUv, 3.0).rgb;
    vec3 wide = textureLod(uTex, vUv, 4.0).rgb;
    vec3 light = mix(soft,wide,0.35);
    float bright = smoothstep(0.62,0.94,max(light.r,max(light.g,light.b)));
    vec3 halo = max(light-scene,vec3(0.0))*bright*0.55;
    vec3 glow = (max(texture(uBloom,vUv).rgb,vec3(0.0))+halo)*GLOW;
    c += (1.0-c) * (glow/(1.0+glow));
    c *= BRIGHTNESS;

    // Separate shadow and sunlit hues while preserving blacks and whites.
    float y = luma(c);
    float mid = 4.0*y*(1.0-y);
    vec3 tone = mix(vec3(-0.035,0.002,0.040),vec3(0.052,0.015,-0.042),
                    smoothstep(0.24,0.76,y));
    c += mid*(tone+vec3(0.018));
    c -= 0.066*smoothstep(vec3(0.72),vec3(1.04),c);
    c = clamp(c,0.0,1.0);
    float l = luma(c);
    float sat = max(c.r,max(c.g,c.b))-min(c.r,min(c.g,c.b));
    float boost = (SATURATION-1.0+VIBRANCE*(1.0-sat));
    // Ease saturation near the gamut boundary to retain coloured detail.
    float room = min(min(c.r,min(c.g,c.b)),1.0-max(c.r,max(c.g,c.b)));
    if (boost > 0.0) boost *= smoothstep(0.0,0.15,room);
    c = clamp(c+(c-l)*boost,0.0,1.0);
    c = mix(c,c*c*(3.0-2.0*c),CONTRAST);
    c = applyLut(c);
    c += (noise-0.5)*DITHER/255.0;
    fragColor = vec4(clamp(c,0.0,1.0),1.0);
}
)"

struct ShaderFxPreset {
    const char *name;
    const char *source;
};

static const ShaderFxPreset kDefaultPresets[] = {
    {"beautiful", R"(// )" SHADERFX_PRESET_TAG R"( - beautiful
// Balanced: crisp detail, soft bloom, contact shadows, gentle haze, richer colour.
// Edit the numbers and save - the game picks up the change in about a second.
const float SHARPEN      = 0.40;  // 0..1 edge-aware sharpening
const float GLOW         = 0.55;  // bloom strength (bloom amount also set in config.txt)
const float AO           = 0.45;  // ambient occlusion strength (needs depth)
const float AO_RADIUS    = 0.60;  // world-ish units
const float AO_THICKNESS = 0.35;
const float DOF          = 0.35;  // background blur (needs depth)
const float DOF_START    = 2.0;   // starts at this multiple of the focus distance
const float DOF_RANGE    = 60.0;
const float FOG          = 0.45;  // atmospheric haze (needs depth)
const float FOG_START    = 25.0;
const float FOG_DENSITY  = 0.012;
const vec3  FOG_TINT     = vec3(0.75, 0.82, 0.95);
const float BRIGHTNESS   = 1.03;
const float SATURATION   = 1.00;
const float VIBRANCE     = 0.30;  // extra colour for muted areas
const float CONTRAST     = 0.20;  // filmic S-curve
const vec3  SHADOW_TINT    = vec3(-0.010, 0.000, 0.020);   // slightly cool shadows
const vec3  HIGHLIGHT_TINT = vec3( 0.025, 0.012, -0.015);  // slightly warm highlights
const float VIGNETTE     = 0.18;
const float DITHER       = 1.0;
)" SHADERFX_COMMON_BODY},

    {"cinematic", R"(// )" SHADERFX_PRESET_TAG R"( - cinematic
// Teal shadows, warm highlights, deeper contrast, stronger bloom, haze and depth of field.
const float SHARPEN      = 0.30;
const float GLOW         = 0.75;
const float AO           = 0.55;
const float AO_RADIUS    = 0.70;
const float AO_THICKNESS = 0.35;
const float DOF          = 0.60;
const float DOF_START    = 1.6;
const float DOF_RANGE    = 40.0;
const float FOG          = 0.60;
const float FOG_START    = 18.0;
const float FOG_DENSITY  = 0.016;
const vec3  FOG_TINT     = vec3(0.85, 0.80, 0.75);
const float BRIGHTNESS   = 1.00;
const float SATURATION   = 0.92;
const float VIBRANCE     = 0.15;
const float CONTRAST     = 0.38;
const vec3  SHADOW_TINT    = vec3(-0.035, 0.010, 0.045);
const vec3  HIGHLIGHT_TINT = vec3( 0.045, 0.018, -0.035);
const float VIGNETTE     = 0.32;
const float DITHER       = 1.0;
)" SHADERFX_COMMON_BODY},

    {"clarity", R"(// )" SHADERFX_PRESET_TAG R"( - clarity
// Sharpening and a touch of colour only. The lightest preset on performance
// (set bloom=0 and depth_effects=0 in config.txt to make it lighter still).
const float SHARPEN      = 1.00;
const float GLOW         = 0.0;
const float AO           = 0.0;
const float AO_RADIUS    = 0.60;
const float AO_THICKNESS = 0.35;
const float DOF          = 0.0;
const float DOF_START    = 2.0;
const float DOF_RANGE    = 60.0;
const float FOG          = 0.0;
const float FOG_START    = 25.0;
const float FOG_DENSITY  = 0.012;
const vec3  FOG_TINT     = vec3(0.8);
const float BRIGHTNESS   = 1.00;
const float SATURATION   = 1.00;
const float VIBRANCE     = 0.10;
const float CONTRAST     = 0.08;
const vec3  SHADOW_TINT    = vec3(0.0);
const vec3  HIGHLIGHT_TINT = vec3(0.0);
const float VIGNETTE     = 0.0;
const float DITHER       = 1.0;
)" SHADERFX_COMMON_BODY},

    {"vivid", R"(// )" SHADERFX_PRESET_TAG R"( - vivid
// Punchy colour, crisp detail, bright bloom, light haze.
const float SHARPEN      = 0.50;
const float GLOW         = 0.50;
const float AO           = 0.40;
const float AO_RADIUS    = 0.60;
const float AO_THICKNESS = 0.35;
const float DOF          = 0.0;
const float DOF_START    = 2.0;
const float DOF_RANGE    = 60.0;
const float FOG          = 0.25;
const float FOG_START    = 35.0;
const float FOG_DENSITY  = 0.010;
const vec3  FOG_TINT     = vec3(0.80, 0.88, 1.00);
const float BRIGHTNESS   = 1.04;
const float SATURATION   = 1.08;
const float VIBRANCE     = 0.55;
const float CONTRAST     = 0.26;
const vec3  SHADOW_TINT    = vec3(0.0, 0.0, 0.010);
const vec3  HIGHLIGHT_TINT = vec3(0.012, 0.008, 0.0);
const float VIGNETTE     = 0.12;
const float DITHER       = 1.0;
)" SHADERFX_COMMON_BODY},

    {"enhanced", R"(// )" SHADERFX_PRESET_TAG R"( - enhanced (revision 3)
// Crisp detail, cool shadows, warm light and restrained highlight diffusion.
const float SHARPEN      = 1.0;
const float GLOW         = 0.32;
const float AO           = 0.39;
const float AO_RADIUS    = 0.21;
const float AO_THICKNESS = 0.235;
const float FOG          = 0.115;
const float FOG_START    = 35.0;
const float FOG_DENSITY  = 0.012;
const float BRIGHTNESS   = 1.0;
const float SATURATION   = 1.21;
const float VIBRANCE     = 0.19;
const float CONTRAST     = 0.14;
const float DITHER       = 1.0;
)" SHADERFX_ENHANCED_BODY},

    {"debug_depth", R"(// )" SHADERFX_PRESET_TAG R"( - debug_depth
// Shows the captured scene depth (near = white, far = black, red = no depth this frame).
// Use it to tune camera_far in config.txt. Not included in the 4-finger preset cycle.
void main() {
    if (uDepthValid < 0.5) { fragColor = vec4(0.6, 0.0, 0.0, 1.0); return; }
    float d = linearDepth(vUv) / uFar;
    fragColor = vec4(vec3(1.0 - sqrt(clamp(d, 0.0, 1.0))), 1.0);
}
)"},
};

static const char *kDefaultConfig = R"(# ShaderFx settings - most changes apply in about a second.
# In game: 3-finger tap = settings menu, 4-finger tap = effects on/off.

# Which games get ShaderFx: auto = every Unity game, or a comma-separated list of package names.
# Applies next game launch.
packages=auto

# ---- post-processing ----
enabled=1
particle_fx=0
particle_strength=80
particle_flow=1
# Any <name>.frag file in this folder can be used as a preset.
preset=clarity
bloom=0
bloom_threshold=0.72
bloom_radius=1.0
# Colour LUT: a .cube file in this folder (bundled: warm_film.cube, teal_orange.cube). Empty = none.
lut=
lut_strength=0.6
# Apply effects before the game's HUD is drawn, so menus/health bars stay untouched.
hud_exclude=1
# FXAA: smooths jagged edges on the 3D scene (not the HUD). Works on every GPU, including
# emulators where msaa has no effect. Cheap; can be combined with msaa.
fxaa=1
# Temporal anti-aliasing 0..1 (0 = off). Steadier fine detail, but softer while moving.
temporal_aa=0
# Use the scene depth buffer for ambient occlusion, depth of field and haze.
depth_effects=1
camera_near=0.3
camera_far=500
# Needed for depth of field and haze colour; 0 saves a little GPU time.
mipmaps=1
# Log FPS and the effect's CPU/GPU cost every 5 seconds (adb logcat -s ShaderFx).
stats=0
# Diagnostic files (textures/replaced_log.txt, world_status.txt, world_dump.txt). Troubleshooting only.
debug_files=0
# Keep Unity games on OpenGL ES (the effects and HD textures need it; Vulkan would skip them).
force_gles=1

# ---- rendering upgrades (applied when the game starts) ----
# 32 = full colour instead of the game's 16-bit (removes banding). 16 = game default.
color_depth=32
# Multisample anti-aliasing: 0, 2 or 4.
msaa=4
# Anisotropic texture filtering (sharper ground textures at an angle): 0, 2, 4, 8 or 16.
anisotropy=16
trilinear=1

# ---- HD texture replacement (applied when the game starts; see textures/README.txt) ----
# replace: textures/replace/<key>.png is shown instead of the game's texture with that key.
texture_replace=1
# dump: saves every texture the game loads to textures/dump/<key>.ktx (once each).
texture_dump=0
# Extra GPU memory replacements may use, in MB.
texture_budget_mb=1024

# ---- World draw limits (stops NPCs/mobs/players popping in and out) ----
# The game draws at most 6..25 creatures and a limited number of players at once, within its draw
# distance x 0.5..1.5. These raise the limits (the server still decides who exists near you).
world_tweaks=1
world_mob_draw=300
world_player_draw=200
world_draw_mult=3.0
world_max_distance=1
# How far away NPCs / mobs / players are still drawn, in metres: 45 (game) to 90.
world_entity_distance=80
# How far terrain, buildings and scenery are drawn, in metres (game: at most 200).
world_terrain_distance=600

# ---- hook groups (applied when the game starts) ----
# Each can be turned off on its own if a device/emulator is unstable with it, instead of
# using safe mode (which turns all of them off).
hook_egl=1
hook_textures=1
hook_render_targets=1
hook_draws=1

# ---- Unity quality settings (re-applied every few seconds; -1/0 = game default) ----
target_fps=60
shadow_distance=120
# 0 low, 1 medium, 2 high, 3 very high
shadow_resolution=3
shadow_cascades=4
lod_bias=2.0
pixel_lights=4
# 0 = full resolution textures
texture_limit=0
)";

static const char *kReadme = R"(ShaderFx - client-side graphics upgrades for Unity (OpenGL ES) games in BlackBox FX
====================================================================

Only what you see is changed. The game's logic and network traffic are untouched.

In game
  3-finger tap   open/close the settings menu (all of the settings below, applied live)
  4-finger tap   effects on/off

What it does (each can be switched off in config.txt)
  Rendering upgrades   32-bit colour, 4x MSAA, 16x anisotropic + trilinear filtering
  Unity settings       60 fps cap, longer/higher-res shadows, more detail (LOD), more lights
  Post-processing      sharpening, bloom, ambient occlusion, depth of field, haze,
                       colour grading, .cube LUTs, vignette - applied before the HUD

Files (edits apply in about a second, no restart needed)
  config.txt       all settings (rendering upgrades need a game restart)
  <name>.frag      a preset: beautiful, cinematic, clarity, enhanced, vivid, debug_depth
  *.cube           colour LUTs (Adobe/Resolve 3D LUT format, any size up to 128)
  last_error.txt   appears if a preset fails to compile (the previous shader stays active)

Bundled presets are only written when missing, so your edits are kept. Delete a bundled
file to restore its default.

Writing your own preset
  Create <name>.frag with a GLSL ES 3.00 fragment shader body. If the file has no
  #version line, this header is added for you:

    in vec2 vUv;                    // 0..1 screen coordinate
    out vec4 fragColor;             // write the final colour here
    uniform sampler2D uTex;         // the 3D scene (mipmapped when mipmaps=1)
    uniform vec2 uTexel;            // 1.0 / resolution
    uniform vec2 uResolution;       // frame size in pixels
    uniform float uTime;            // seconds since the effect started
    uniform sampler2D uBloom;       // bloom result
    uniform float uDepthValid;      // 1.0 when depth is available this frame
    float rawDepth(vec2 uv);        // depth buffer value 0..1
    float linearDepth(vec2 uv);     // distance from the camera (uses camera_near/far)
    vec3 applyLut(vec3 c);          // applies the configured LUT

  Minimal example (greyscale):
    void main() {
        vec3 c = texture(uTex, vUv).rgb;
        fragColor = vec4(vec3(dot(c, vec3(0.299, 0.587, 0.114))), 1.0);
    }

Performance
  The log line "stats:" shows fps and the effect's CPU/GPU time per frame.
  Clarity is the lightest. Enhanced adds optional SMAA and depth-aware contact shading.
  bloom=0, depth_effects=0 and msaa=0 each save GPU time.
)";
