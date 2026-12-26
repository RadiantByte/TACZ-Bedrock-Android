#include "BulletHoles3D.hpp"
#include "EngineAnchors.hpp"
#include "GunRenderer3D.hpp"

#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <algorithm>
#include <android/log.h>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <dlfcn.h>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <mutex>
#include <numbers>

#include <pl/memory/Hook.hpp>

#include "model/Aiming.h"
#include "model/AttachmentPlacement.h"
#include "model/FunctionalBones.h"
#include "model/GunModelRules.h"
#include "model/LaserBeam.h"
#include "gun/TracerCounter.h"
#include "model/MuzzleFlash.h"
#include "model/PlayerArms.h"
#include "model/RefitPlacement.h"
#include "model/ScopeWindow.h"
#include "model/ShellEjection.h"
#include "model/ThirdPersonTransform.h"
#include "model/ViewTurnInertia.h"

#include "EngineAnchors.hpp"

namespace tacz::android {
namespace {

constexpr const char* kTag = "TaCZ-3D";

std::atomic<bool> gThermalViewActive{false};
std::atomic<bool> gWorldPass{false};

constexpr const char* kLaserVertSrc = R"GLSL(#version 300 es
precision highp float;
layout(location = 0) in vec3 a_pos;
layout(location = 1) in float a_alpha;

uniform mat4 u_mvp;

out float v_alpha;

void main() {
    v_alpha = a_alpha;
    gl_Position = u_mvp * vec4(a_pos, 1.0);
}
)GLSL";

constexpr const char* kLaserFragSrc = R"GLSL(#version 300 es
precision mediump float;
uniform vec3 u_color;
uniform float u_strength;
in float v_alpha;
out vec4 fragColor;

void main() {
    float a = clamp(v_alpha * u_strength, 0.0, 1.0);

    fragColor = vec4(u_color * a, a * 0.45);
}
)GLSL";

constexpr const char* kLensVertSrc = R"GLSL(#version 300 es
precision highp float;
layout(location = 0) in vec2 a_pos;
out vec2 v_uv;
void main() {
    v_uv = a_pos * 0.5 + 0.5;
    gl_Position = vec4(a_pos, 0.0, 1.0);
}
)GLSL";

constexpr const char* kLensFragSrc = R"GLSL(#version 300 es
precision mediump float;
uniform vec4 u_color;
uniform vec2 u_center;
uniform float u_aspect;
uniform float u_radius;
uniform vec2 u_vignette;
in vec2 v_uv;
out vec4 fragColor;
void main() {
    vec2 d = (v_uv - u_center) * vec2(u_aspect, 1.0);
    float r = length(d);
    if (u_radius > 0.0 && r > u_radius) discard;
    float shade = u_vignette.x > 0.001
        ? u_vignette.x * 0.42 * smoothstep(1.0 - u_vignette.y, 1.18, r / 0.34)
        : 0.0;
    float alpha = u_color.a + shade * (1.0 - u_color.a);
    fragColor = vec4(u_color.rgb * u_color.a * (1.0 - shade), alpha);
}
)GLSL";

constexpr const char* kScopeMaskVertSrc = R"GLSL(#version 300 es
precision highp float;
layout(location = 0) in vec3 a_pos;
uniform mat4 u_mvp;
void main() {
    gl_Position = u_mvp * vec4(a_pos, 1.0);
}
)GLSL";

constexpr const char* kScopeMaskFragSrc = R"GLSL(#version 300 es
precision mediump float;
out vec4 fragColor;
void main() {
    fragColor = vec4(0.0);
}
)GLSL";

model::Visit attachmentEvalVisibility(const model::Bone& bone, const model::Bone*  ) {
    const std::string_view n = bone.name;
    if (n.starts_with("scope_view") || n == "laser_beam" || n.starts_with("laser_beam_")) {
        return model::Visit::Hide;
    }
    return model::Visit::Draw;
}

constexpr const char* kGunVertSrc = R"GLSL(#version 300 es
precision highp float;
layout(location = 0) in vec3 a_pos;
layout(location = 1) in vec2 a_uv;
layout(location = 2) in vec3 a_normal;

uniform mat4 u_mvp;
uniform mat3 u_normalMat;
uniform mat4 u_mv;

out vec2 v_uv;
out vec3 v_normal;
out vec3 v_viewPos;

void main() {
    vec4 vp = u_mv * vec4(a_pos, 1.0);
    v_viewPos = vp.xyz;
    v_normal = normalize(u_normalMat * a_normal);
    v_uv = a_uv;
    gl_Position = u_mvp * vec4(a_pos, 1.0);
}
)GLSL";

constexpr const char* kGunFragSrc = R"GLSL(#version 300 es
precision mediump float;
in vec2 v_uv;
in vec3 v_normal;
in vec3 v_viewPos;

uniform sampler2D u_tex;
uniform sampler2D u_envLightTex;
uniform float u_illum;
uniform float u_alphaCut;
uniform float u_alphaMul;
uniform float u_flashGlow;
uniform float u_dynamicLight;
uniform float u_minAmbient;

out vec4 fragColor;

void main() {
    vec4 tex = texture(u_tex, v_uv);
    if (tex.a < u_alphaCut) discard;

    vec3 color;
    if (u_illum > 1.5) {

        color = tex.rgb;
    } else if (u_illum > 0.5) {

        color = clamp(tex.rgb * 1.28, vec3(0.0), vec3(1.0));
    } else {
        vec3 V = normalize(-v_viewPos);

        vec3 N = v_normal;
        float nLen = length(N);
        N = (nLen > 1e-4) ? (N / nLen) : vec3(0.0, 1.0, 0.0);
        if (dot(N, V) < 0.0) N = -N;



        vec3 light1 = normalize(vec3(0.20, 1.00, 0.70));
        vec3 light2 = normalize(vec3(-0.20, 0.80, -0.70));
        float d1 = max(dot(N, light1), 0.0);
        float d2 = max(dot(N, light2), 0.0);


        float faceShade = 0.44 + 0.56 * clamp(0.60 * d1 + 0.40 * d2, 0.0, 1.0);

        float hemi = clamp(0.5 * N.y + 0.5, 0.0, 1.0);
        vec3 tint = mix(vec3(0.95, 0.94, 0.92), vec3(1.01, 1.02, 1.04), hemi);
        vec3 diffuseLight = tint * clamp(faceShade, 0.42, 1.03);



        if (u_dynamicLight > 0.01) {
            vec3 avgAll = textureLod(u_envLightTex, vec2(0.50, 0.50), 4.0).rgb;
            vec3 topSky = textureLod(u_envLightTex, vec2(0.50, 0.78), 2.5).rgb;
            vec3 midL   = textureLod(u_envLightTex, vec2(0.22, 0.55), 2.5).rgb;
            vec3 midR   = textureLod(u_envLightTex, vec2(0.78, 0.55), 2.5).rgb;
            vec3 peak   = max(max(topSky, avgAll), max(midL, midR));
            vec3 envRgb = mix(avgAll, peak, 0.62);
            float envLuma = dot(envRgb, vec3(0.299, 0.587, 0.114));


            float dayFactor = smoothstep(0.025, 0.34, envLuma);
            float brightness = mix(u_minAmbient, 1.0, pow(dayFactor, 0.78));

            vec3 envNorm = envRgb / max(max(envRgb.r, max(envRgb.g, envRgb.b)), 0.03);
            vec3 nightTint = mix(vec3(0.76, 0.84, 1.02), vec3(1.0), dayFactor);
            vec3 bounceTint = mix(nightTint, mix(vec3(1.0), envNorm, 0.30), smoothstep(0.04, 0.25, envLuma));
            vec3 dynScale = mix(vec3(1.0), bounceTint * brightness, u_dynamicLight);
            diffuseLight *= dynScale;
        }


        vec3 albedo = tex.rgb;


        float lightScale = clamp(dot(diffuseLight, vec3(0.333)), 0.12, 1.05);
        vec3 H = normalize(light1 + V);
        float spec = pow(max(dot(N, H), 0.0), 32.0) * 0.07 * lightScale;
        vec3 specCol = mix(albedo, vec3(1.0), 0.35) * spec;


        float rim = pow(1.0 - clamp(dot(N, V), 0.0, 1.0), 3.5) * 0.05 * lightScale;
        vec3 rimCol = albedo * rim;


        vec3 flashLight = vec3(1.35, 0.86, 0.38) * (u_flashGlow * (0.40 + 0.60 * max(dot(N, vec3(0.0, 0.15, -1.0)), 0.0)));

        color = clamp(albedo * (diffuseLight + flashLight) + specCol + rimCol, vec3(0.0), vec3(1.0));
    }

    float a = clamp(tex.a * u_alphaMul, 0.0, 1.0);

    fragColor = vec4(color * a, a);
}
)GLSL";

constexpr const char* kFlashVertSrc = R"GLSL(#version 300 es
precision highp float;
layout(location = 0) in vec3 a_pos;
layout(location = 1) in vec2 a_uv;

uniform mat4 u_mvp;
out vec2 v_uv;

void main() {
    v_uv = a_uv;
    gl_Position = u_mvp * vec4(a_pos, 1.0);
}
)GLSL";

constexpr const char* kFlashFragSrc = R"GLSL(#version 300 es
precision mediump float;
in vec2 v_uv;
uniform sampler2D u_tex;
uniform float u_intensity;
out vec4 fragColor;

void main() {
    vec4 t = texture(u_tex, v_uv);
    float a = t.a * u_intensity;
    if (a < 0.02) discard;
    fragColor = vec4(t.rgb * a * 1.45, a * 0.85);
}
)GLSL";

constexpr const char* kBlitVertSrc = R"GLSL(#version 300 es
precision highp float;
layout(location = 0) in vec2 a_pos;
layout(location = 1) in vec2 a_uv;
out vec2 v_uv;

void main() {
    v_uv = a_uv;
    gl_Position = vec4(a_pos, 0.0, 1.0);
}
)GLSL";

constexpr const char* kBlitFragSrc = R"GLSL(#version 300 es
precision mediump float;
in vec2 v_uv;
uniform sampler2D u_tex;
uniform float u_linearOut;
out vec4 fragColor;

void main() {
    vec4 c = texture(u_tex, v_uv);
    if (c.a < 0.004) discard;
    if (u_linearOut > 0.5) {
        vec3 straight = clamp(c.rgb / max(c.a, 0.004), 0.0, 1.0);
        straight = pow(straight, vec3(2.2));
        fragColor = vec4(straight * c.a, c.a);
    } else {
        fragColor = c;
    }
}
)GLSL";

constexpr const char* kScopeVisionFragSrc = R"GLSL(#version 300 es
precision highp float;
in vec2 v_uv;

uniform sampler2D u_sceneTex;
uniform int u_mode;
uniform float u_gain;
uniform float u_noise;
uniform float u_time;
uniform float u_aspect;
uniform vec2 u_texel;
uniform vec2 u_vignette;
uniform vec4 u_heat[24];
uniform float u_thermalTanHalf;
uniform int u_heatCount;

out vec4 fragColor;

float hash12(vec2 p) {
    vec3 p3 = fract(vec3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.x + p3.y) * p3.z);
}

vec3 ironbowPalette(float t) {
    t = clamp(t, 0.0, 1.0);

    vec3 c0 = vec3(0.02, 0.01, 0.08);
    vec3 c1 = vec3(0.22, 0.03, 0.42);
    vec3 c2 = vec3(0.68, 0.09, 0.42);
    vec3 c3 = vec3(0.96, 0.42, 0.06);
    vec3 c4 = vec3(1.00, 0.90, 0.36);
    vec3 c5 = vec3(1.00, 1.00, 0.97);
    if (t < 0.20) return mix(c0, c1, t / 0.20);
    if (t < 0.44) return mix(c1, c2, (t - 0.20) / 0.24);
    if (t < 0.68) return mix(c2, c3, (t - 0.44) / 0.24);
    if (t < 0.88) return mix(c3, c4, (t - 0.68) / 0.20);
    return mix(c4, c5, (t - 0.88) / 0.12);
}

float thermalHeat(vec3 rgb, float gain) {

    float luma = dot(rgb, vec3(0.299, 0.587, 0.114));
    float maxC = max(rgb.r, max(rgb.g, rgb.b));
    float minC = min(rgb.r, min(rgb.g, rgb.b));
    float sat = (maxC > 0.015) ? ((maxC - minC) / maxC) : 0.0;



    float warmth = clamp((rgb.r - rgb.b) * 1.45 + (rgb.g - rgb.b) * 0.40, -0.35, 1.0);
    float coldSky = clamp((rgb.b - max(rgb.r, rgb.g)) * 2.4, 0.0, 1.0);


    float boosted = log(1.0 + luma * max(gain, 1.0) * 5.8) / log(1.0 + max(gain, 1.0) * 5.8);
    float heat = boosted * 0.82 + max(warmth, 0.0) * (0.28 + 0.35 * sat) - coldSky * 0.30;

    heat += smoothstep(0.45, 0.92, maxC) * 0.28;
    return clamp(heat, 0.0, 1.0);
}

void main() {
    vec2 centered = (v_uv - 0.5) * vec2(u_aspect, 1.0);
    float r = length(centered);

    float rNorm = clamp(r / 0.34, 0.0, 1.35);


    vec2 uv = v_uv;
    vec3 col = texture(u_sceneTex, uv).rgb;
    float n = (hash12(floor(gl_FragCoord.xy * 0.5) + fract(u_time * 17.3) * 113.0) - 0.5);
    vec3 outCol = col;

    if (u_mode == 1 || u_mode == 2) {

        float luma = dot(col, vec3(0.26, 0.62, 0.12));
        float g = max(u_gain, 1.5);
        float amp = log(1.0 + luma * g * 7.5) / log(1.0 + g * 7.5);
        amp = pow(clamp(amp + 0.045, 0.0, 1.0), 0.78);

        vec3 blur = (
            texture(u_sceneTex, clamp(uv + vec2(u_texel.x * 2.0, 0.0), vec2(0.001), vec2(0.999))).rgb +
            texture(u_sceneTex, clamp(uv - vec2(u_texel.x * 2.0, 0.0), vec2(0.001), vec2(0.999))).rgb +
            texture(u_sceneTex, clamp(uv + vec2(0.0, u_texel.y * 2.0), vec2(0.001), vec2(0.999))).rgb +
            texture(u_sceneTex, clamp(uv - vec2(0.0, u_texel.y * 2.0), vec2(0.001), vec2(0.999))).rgb
        ) * 0.25;
        float bloom = smoothstep(0.45, 0.95, dot(blur, vec3(0.333))) * 0.26;
        float val = clamp(amp + bloom + n * max(u_noise, 0.03) * 1.6, 0.0, 1.0);

        val *= 0.96 + 0.04 * sin(gl_FragCoord.y * 1.5708);
        vec3 phosphor = (u_mode == 1) ? vec3(0.16, 1.00, 0.34) : vec3(0.76, 0.94, 1.00);
        outCol = mix(phosphor * 0.04, phosphor, val) + smoothstep(0.86, 1.0, val) * vec3(0.32);
    } else if (u_mode == 3 || u_mode == 4 || u_mode == 5) {

        float hc = thermalHeat(col, u_gain);
        vec2 dx = vec2(u_texel.x * 1.6, 0.0);
        vec2 dy = vec2(0.0, u_texel.y * 1.6);
        float hl = thermalHeat(texture(u_sceneTex, clamp(uv - dx, vec2(0.001), vec2(0.999))).rgb, u_gain);
        float hr = thermalHeat(texture(u_sceneTex, clamp(uv + dx, vec2(0.001), vec2(0.999))).rgb, u_gain);
        float hd = thermalHeat(texture(u_sceneTex, clamp(uv - dy, vec2(0.001), vec2(0.999))).rgb, u_gain);
        float hu = thermalHeat(texture(u_sceneTex, clamp(uv + dy, vec2(0.001), vec2(0.999))).rgb, u_gain);
        float edge = clamp(length(vec2(hr - hl, hu - hd)) * 2.6, 0.0, 0.42);

        float avgN = (hl + hr + hd + hu) * 0.25;
        float detail = (hc - avgN) * 1.85;
        float h = clamp(hc + detail + edge * 0.68, 0.0, 1.0);

        h = clamp(smoothstep(0.04, 0.94, h) * 0.90 + h * 0.14, 0.0, 1.0);

        float scan = (sin(gl_FragCoord.y * 3.14159) * 0.5 + 0.5) * 0.024;
        h = clamp(h + n * clamp(u_noise, 0.015, 0.14) * 1.15 - scan, 0.0, 1.0);






        if (u_heatCount > 0) {
            float kTanHalf = u_thermalTanHalf;
            vec2 tang = vec2((uv.x * 2.0 - 1.0) * kTanHalf * u_aspect,
                             (uv.y * 2.0 - 1.0) * kTanHalf);
            float blob = 0.0;
            for (int i = 0; i < u_heatCount && i < 24; ++i) {
                vec2 he = max(u_heat[i].zw, vec2(1e-4));
                vec2 q = (tang - u_heat[i].xy) / he;
                if (abs(q.x) > 1.12 || abs(q.y) > 1.12) continue;
                float d = length(q);
                if (he.y > he.x * 1.55) {
                    float torso = length((q - vec2(0.0, -0.15)) / vec2(0.94, 0.78));
                    float head = length((q - vec2(0.0, 0.68)) / vec2(0.51, 0.31));
                    d = min(torso, head);
                }
                float inside = (1.0 - smoothstep(0.78, 1.05, d)) * (0.62 + 0.38 * edge);

                if (inside <= 0.0) continue;
                blob = max(blob, inside);
            }
            h = clamp(h + blob * 0.9, 0.0, 1.0);
        }

        if (u_mode == 3) {

            outCol = mix(vec3(0.04, 0.05, 0.07), vec3(0.98, 0.99, 1.00), pow(h, 0.88));
        } else if (u_mode == 4) {

            outCol = mix(vec3(0.92, 0.94, 0.97), vec3(0.03, 0.04, 0.06), pow(h, 0.92));
        } else {

            outCol = ironbowPalette(h);
        }
    }

    float vig = 1.0 - u_vignette.x * 0.42 * smoothstep(1.0 - u_vignette.y, 1.18, rNorm);
    outCol = clamp(outCol * vig, vec3(0.0), vec3(1.0));
    fragColor = vec4(outCol, 1.0);
}
)GLSL";

void drainGlErrors() { for (int i = 0; i < 16; ++i) if (glGetError() == GL_NO_ERROR) break; }

struct GlStateBackup {
    mutable bool saved = false;
    ~GlStateBackup() { restore(); }
    GLint unpackBuffer = 0, unpackRowLength = 0, unpackSkipRows = 0, unpackSkipPixels = 0;
    GLint unpackImageHeight = 0, unpackSkipImages = 0;
    GLint backFunc=GL_ALWAYS, backRef=0, backValueMask=-1, backWriteMask=-1;
    GLint backFail=GL_KEEP, backDepthFail=GL_KEEP, backDepthPass=GL_KEEP;
    GLint program = 0;
    GLint vao = 0;
    GLint arrayBuf = 0;
    GLint elemBuf = 0;
    GLint activeTex = 0;
    GLint tex2d = 0;
    GLint sampler0 = 0;
    GLint tex2d1 = 0;
    GLint sampler1 = 0;
    GLint renderbuf = 0;
    GLint fboDraw = 0;
    GLint fboRead = 0;
    GLint viewport[4]{};
    GLint scissorBox[4]{};
    GLboolean scissorTest = GL_FALSE;
    GLboolean depthTest = GL_FALSE;
    GLboolean depthMask = GL_TRUE;
    GLint depthFunc = GL_LESS;
    GLboolean cullFace = GL_FALSE;
    GLint cullMode = GL_BACK;
    GLint frontFace = GL_CCW;
    GLboolean blend = GL_FALSE;
    GLint blendSrcRgb = GL_ONE;
    GLint blendDstRgb = GL_ZERO;
    GLint blendSrcA = GL_ONE;
    GLint blendDstA = GL_ZERO;
    GLint blendEqRgb = GL_FUNC_ADD;
    GLint blendEqA = GL_FUNC_ADD;
    GLfloat blendColor[4]{0, 0, 0, 0};
    GLboolean colorMask[4]{GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE};
    GLboolean stencilTest = GL_FALSE;
    GLint stencilFunc = GL_ALWAYS;
    GLint stencilRef = 0;
    GLint stencilValueMask = 0xFF;
    GLint stencilWriteMask = 0xFF;
    GLint stencilFail = GL_KEEP;
    GLint stencilPassDepthFail = GL_KEEP;
    GLint stencilPassDepthPass = GL_KEEP;
    GLint stencilClearVal = 0;
    GLboolean polyOffsetFill = GL_FALSE;
    GLboolean sampleAlphaToCov = GL_FALSE;
    GLboolean sampleCov = GL_FALSE;
    GLboolean rasterDiscard = GL_FALSE;
    GLboolean dither = GL_TRUE;
    GLint unpackAlign = 4;
    GLfloat clearColor[4]{0, 0, 0, 0};
    GLfloat clearDepth = 1.0f;

    void save() {
        glGetIntegerv(GL_CURRENT_PROGRAM, &program);
        glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &vao);
        glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &arrayBuf);
        glGetIntegerv(GL_ELEMENT_ARRAY_BUFFER_BINDING, &elemBuf);
        glGetIntegerv(GL_ACTIVE_TEXTURE, &activeTex);
        glActiveTexture(GL_TEXTURE1);
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &tex2d1);
        glGetIntegerv(GL_SAMPLER_BINDING, &sampler1);
        glActiveTexture(GL_TEXTURE0);
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &tex2d);
        glGetIntegerv(GL_SAMPLER_BINDING, &sampler0);
        glGetIntegerv(GL_RENDERBUFFER_BINDING, &renderbuf);
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &fboDraw);
        glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &fboRead);
        glGetIntegerv(GL_VIEWPORT, viewport);
        glGetIntegerv(GL_SCISSOR_BOX, scissorBox);
        scissorTest = glIsEnabled(GL_SCISSOR_TEST);
        depthTest = glIsEnabled(GL_DEPTH_TEST);
        glGetBooleanv(GL_DEPTH_WRITEMASK, &depthMask);
        glGetIntegerv(GL_DEPTH_FUNC, &depthFunc);
        cullFace = glIsEnabled(GL_CULL_FACE);
        glGetIntegerv(GL_CULL_FACE_MODE, &cullMode);
        glGetIntegerv(GL_FRONT_FACE, &frontFace);
        blend = glIsEnabled(GL_BLEND);
        glGetIntegerv(GL_BLEND_SRC_RGB, &blendSrcRgb);
        glGetIntegerv(GL_BLEND_DST_RGB, &blendDstRgb);
        glGetIntegerv(GL_BLEND_SRC_ALPHA, &blendSrcA);
        glGetIntegerv(GL_BLEND_DST_ALPHA, &blendDstA);
        glGetIntegerv(GL_BLEND_EQUATION_RGB, &blendEqRgb);
        glGetIntegerv(GL_BLEND_EQUATION_ALPHA, &blendEqA);
        glGetFloatv(GL_BLEND_COLOR, blendColor);
        glGetBooleanv(GL_COLOR_WRITEMASK, colorMask);
        stencilTest = glIsEnabled(GL_STENCIL_TEST);
        glGetIntegerv(GL_STENCIL_FUNC, &stencilFunc);
        glGetIntegerv(GL_STENCIL_REF, &stencilRef);
        glGetIntegerv(GL_STENCIL_VALUE_MASK, &stencilValueMask);
        glGetIntegerv(GL_STENCIL_WRITEMASK, &stencilWriteMask);
        glGetIntegerv(GL_STENCIL_FAIL, &stencilFail);
        glGetIntegerv(GL_STENCIL_PASS_DEPTH_FAIL, &stencilPassDepthFail);
        glGetIntegerv(GL_STENCIL_PASS_DEPTH_PASS, &stencilPassDepthPass);
        glGetIntegerv(GL_STENCIL_CLEAR_VALUE, &stencilClearVal);
        polyOffsetFill = glIsEnabled(GL_POLYGON_OFFSET_FILL);
        sampleAlphaToCov = glIsEnabled(GL_SAMPLE_ALPHA_TO_COVERAGE);
        sampleCov = glIsEnabled(GL_SAMPLE_COVERAGE);
        rasterDiscard = glIsEnabled(GL_RASTERIZER_DISCARD);
        dither = glIsEnabled(GL_DITHER);
        glGetIntegerv(GL_UNPACK_ALIGNMENT, &unpackAlign);
        glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING, &unpackBuffer);
        glGetIntegerv(GL_UNPACK_ROW_LENGTH, &unpackRowLength);
        glGetIntegerv(GL_UNPACK_SKIP_ROWS, &unpackSkipRows);
        glGetIntegerv(GL_UNPACK_SKIP_PIXELS, &unpackSkipPixels);
        glGetIntegerv(GL_UNPACK_IMAGE_HEIGHT, &unpackImageHeight);
        glGetIntegerv(GL_UNPACK_SKIP_IMAGES, &unpackSkipImages);
        glGetIntegerv(GL_STENCIL_BACK_FUNC, &backFunc);
        glGetIntegerv(GL_STENCIL_BACK_REF, &backRef);
        glGetIntegerv(GL_STENCIL_BACK_VALUE_MASK, &backValueMask);
        glGetIntegerv(GL_STENCIL_BACK_WRITEMASK, &backWriteMask);
        glGetIntegerv(GL_STENCIL_BACK_FAIL, &backFail);
        glGetIntegerv(GL_STENCIL_BACK_PASS_DEPTH_FAIL, &backDepthFail);
        glGetIntegerv(GL_STENCIL_BACK_PASS_DEPTH_PASS, &backDepthPass);
        saved = true;

        glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
        glPixelStorei(GL_UNPACK_SKIP_ROWS, 0);
        glPixelStorei(GL_UNPACK_SKIP_PIXELS, 0);
        glPixelStorei(GL_UNPACK_IMAGE_HEIGHT, 0);
        glPixelStorei(GL_UNPACK_SKIP_IMAGES, 0);
        glGetFloatv(GL_COLOR_CLEAR_VALUE, clearColor);
        glGetFloatv(GL_DEPTH_CLEAR_VALUE, &clearDepth);
    }

    void restore() const {
        if (!saved) return;
        saved = false;
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, static_cast<GLuint>(fboDraw));
        glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(fboRead));
        glBindRenderbuffer(GL_RENDERBUFFER, static_cast<GLuint>(renderbuf));
        glViewport(viewport[0], viewport[1], viewport[2], viewport[3]);
        glScissor(scissorBox[0], scissorBox[1], scissorBox[2], scissorBox[3]);
        if (scissorTest) glEnable(GL_SCISSOR_TEST); else glDisable(GL_SCISSOR_TEST);
        if (depthTest) glEnable(GL_DEPTH_TEST); else glDisable(GL_DEPTH_TEST);
        glDepthMask(depthMask);
        glDepthFunc(static_cast<GLenum>(depthFunc));
        if (cullFace) glEnable(GL_CULL_FACE); else glDisable(GL_CULL_FACE);
        glCullFace(static_cast<GLenum>(cullMode));
        glFrontFace(static_cast<GLenum>(frontFace));
        if (blend) glEnable(GL_BLEND); else glDisable(GL_BLEND);
        glBlendFuncSeparate(
            static_cast<GLenum>(blendSrcRgb), static_cast<GLenum>(blendDstRgb),
            static_cast<GLenum>(blendSrcA), static_cast<GLenum>(blendDstA)
        );
        glBlendEquationSeparate(static_cast<GLenum>(blendEqRgb), static_cast<GLenum>(blendEqA));
        glBlendColor(blendColor[0], blendColor[1], blendColor[2], blendColor[3]);
        glColorMask(colorMask[0], colorMask[1], colorMask[2], colorMask[3]);
        glStencilFuncSeparate(GL_FRONT, static_cast<GLenum>(stencilFunc), stencilRef, static_cast<GLuint>(stencilValueMask));
        glStencilFuncSeparate(GL_BACK, static_cast<GLenum>(backFunc), backRef, static_cast<GLuint>(backValueMask));
        glStencilOpSeparate(GL_FRONT, static_cast<GLenum>(stencilFail), static_cast<GLenum>(stencilPassDepthFail), static_cast<GLenum>(stencilPassDepthPass));
        glStencilOpSeparate(GL_BACK, static_cast<GLenum>(backFail), static_cast<GLenum>(backDepthFail), static_cast<GLenum>(backDepthPass));
        glStencilMaskSeparate(GL_FRONT, static_cast<GLuint>(stencilWriteMask));
        glStencilMaskSeparate(GL_BACK, static_cast<GLuint>(backWriteMask));
        glClearStencil(stencilClearVal);
        if (stencilTest) glEnable(GL_STENCIL_TEST); else glDisable(GL_STENCIL_TEST);
        if (polyOffsetFill) glEnable(GL_POLYGON_OFFSET_FILL); else glDisable(GL_POLYGON_OFFSET_FILL);
        if (sampleAlphaToCov) glEnable(GL_SAMPLE_ALPHA_TO_COVERAGE); else glDisable(GL_SAMPLE_ALPHA_TO_COVERAGE);
        if (sampleCov) glEnable(GL_SAMPLE_COVERAGE); else glDisable(GL_SAMPLE_COVERAGE);
        if (rasterDiscard) glEnable(GL_RASTERIZER_DISCARD); else glDisable(GL_RASTERIZER_DISCARD);
        if (dither) glEnable(GL_DITHER); else glDisable(GL_DITHER);
        glPixelStorei(GL_UNPACK_ALIGNMENT, unpackAlign);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, unpackRowLength);
        glPixelStorei(GL_UNPACK_SKIP_ROWS, unpackSkipRows);
        glPixelStorei(GL_UNPACK_SKIP_PIXELS, unpackSkipPixels);
        glPixelStorei(GL_UNPACK_IMAGE_HEIGHT, unpackImageHeight);
        glPixelStorei(GL_UNPACK_SKIP_IMAGES, unpackSkipImages);
        glBindBuffer(GL_PIXEL_UNPACK_BUFFER, static_cast<GLuint>(unpackBuffer));
        glClearColor(clearColor[0], clearColor[1], clearColor[2], clearColor[3]);
        glClearDepthf(clearDepth);
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(tex2d1));
        glBindSampler(1, static_cast<GLuint>(sampler1));
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(tex2d));
        glBindSampler(0, static_cast<GLuint>(sampler0));
        glActiveTexture(static_cast<GLenum>(activeTex));
        glBindVertexArray(static_cast<GLuint>(vao));
        glBindBuffer(GL_ARRAY_BUFFER, static_cast<GLuint>(arrayBuf));
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, static_cast<GLuint>(elemBuf));
        glUseProgram(static_cast<GLuint>(program));
    }
};

GLuint compileShader(GLenum type, const char* src) {
    GLuint s = glCreateShader(type);
    if (!s) return 0;
    glShaderSource(s, 1, &src, nullptr);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[512]{};
        glGetShaderInfoLog(s, sizeof(log), nullptr, log);
        __android_log_print(ANDROID_LOG_ERROR, kTag, "Shader compile failed (0x%x): %s", type, log);
        glDeleteShader(s);
        return 0;
    }
    return s;
}

GLuint linkProgram(const char* vs, const char* fs) {
    GLuint v = compileShader(GL_VERTEX_SHADER, vs);
    GLuint f = compileShader(GL_FRAGMENT_SHADER, fs);
    if (!v || !f) {
        if (v) glDeleteShader(v);
        if (f) glDeleteShader(f);
        return 0;
    }
    GLuint p = glCreateProgram();
    glAttachShader(p, v);
    glAttachShader(p, f);
    glLinkProgram(p);
    glDeleteShader(v);
    glDeleteShader(f);
    GLint ok = 0;
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[512]{};
        glGetProgramInfoLog(p, sizeof(log), nullptr, log);
        __android_log_print(ANDROID_LOG_ERROR, kTag, "Program link failed: %s", log);
        glDeleteProgram(p);
        return 0;
    }
    return p;
}

GLuint uploadRgbaTexture(const uint8_t* rgba, int w, int h, bool linear) {
    if (!rgba || w <= 0 || h <= 0) return 0;
    GLuint tex = 0;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_BASE_LEVEL, 0);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, linear ? GL_LINEAR : GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, linear ? GL_LINEAR : GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    return tex;
}

std::vector<uint8_t> buildTacticalArmSkin() {
    constexpr int W = 64, H = 64;
    std::vector<uint8_t> img(W * H * 4, 0);
    auto setPx = [&](int x, int y, uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255) {
        if (x < 0 || x >= W || y < 0 || y >= H) return;
        const size_t i = (static_cast<size_t>(y) * W + static_cast<size_t>(x)) * 4u;
        img[i] = r; img[i + 1] = g; img[i + 2] = b; img[i + 3] = a;
    };
    auto fillArm = [&](int ox, int oy) {
        for (int y = 0; y < 16; ++y) {
            for (int x = 0; x < 16; ++x) {
                const bool weaveA = (((x * 37) ^ (y * 17)) & 3) == 0;
                const bool weaveB = (((x + y) & 1) == 0);
                const bool seam = (x % 4 == 0);
                if (y >= 14) {

                    const uint8_t r = weaveA ? 206 : 194;
                    const uint8_t g = weaveA ? 160 : 148;
                    const uint8_t b = weaveA ? 126 : 114;
                    setPx(ox + x, oy + y, r, g, b, 255);
                } else if (y == 12) {

                    const uint8_t c = weaveB ? 112 : 98;
                    setPx(ox + x, oy + y, c, c + 3, c + 6, 255);
                } else if (y >= 11) {

                    const uint8_t c = weaveA ? 86 : 74;
                    setPx(ox + x, oy + y, c, c + 2, c + 5, 255);
                } else if (y == 10) {

                    setPx(ox + x, oy + y, 134, 122, 98, 255);
                } else if (y == 9) {

                    setPx(ox + x, oy + y, 76, 86, 70, 255);
                } else {

                    const int delta = (weaveA ? 10 : 0) - (seam ? 12 : 0) + (weaveB ? 4 : -2);
                    const auto clampB = [](int v) -> uint8_t {
                        return static_cast<uint8_t>(std::clamp(v, 0, 255));
                    };
                    setPx(ox + x, oy + y, clampB(106 + delta), clampB(118 + delta), clampB(96 + delta), 255);
                }
            }
        }

        for (int y = 0; y < 4; ++y) {
            for (int x = 8; x < 12; ++x) {
                setPx(ox + x, oy + y, 184, 142, 110, 255);
            }
        }

        for (int y = 0; y < 4; ++y) {
            for (int x = 4; x < 8; ++x) {
                setPx(ox + x, oy + y, 102, 114, 92, 255);
            }
        }
    };

    fillArm(40, 16);
    fillArm(32, 48);
    return img;
}

std::vector<uint8_t> buildProceduralFlash() {
    constexpr int S = 64;
    std::vector<uint8_t> img(S * S * 4, 0);
    for (int y = 0; y < S; ++y) {
        for (int x = 0; x < S; ++x) {
            const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(S) * 2.0f - 1.0f;
            const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(S) * 2.0f - 1.0f;
            const float r = std::sqrt(u * u + v * v);
            const float ang = std::atan2(v, u);
            const float rays = 0.55f + 0.45f * std::pow(std::fabs(std::cos(ang * 3.0f)), 2.5f);
            const float core = std::exp(-r * r * 10.0f);
            const float halo = std::clamp(1.0f - r / std::max(0.2f, rays), 0.0f, 1.0f);
            const float val = std::clamp(core + halo * halo * 0.85f, 0.0f, 1.0f);
            const float cr = std::clamp(val * 1.4f, 0.0f, 1.0f);
            const float cg = std::clamp(core * 1.2f + halo * 0.65f, 0.0f, 1.0f);
            const float cb = std::clamp(core * 0.95f + halo * 0.15f, 0.0f, 1.0f);
            const size_t i = (static_cast<size_t>(y) * S + static_cast<size_t>(x)) * 4u;
            img[i] = static_cast<uint8_t>(cr * 255.0f);
            img[i + 1] = static_cast<uint8_t>(cg * 255.0f);
            img[i + 2] = static_cast<uint8_t>(cb * 255.0f);
            img[i + 3] = static_cast<uint8_t>(val * 255.0f);
        }
    }
    return img;
}

struct GpuGroupRange {
    int bone = -1;
    bool illuminated = false;
    GLsizei indexCount = 0;
    size_t indexByteOffset = 0;
};

struct GpuGunMesh {
    uint64_t assetKey = 0;
    std::string displayId;
    GLuint vao = 0;
    GLuint vbo = 0;
    GLuint ebo = 0;
    GLuint tex = 0;
    GLuint flashTex = 0;
    std::vector<GpuGroupRange> groups;

    void destroy(bool currentContextValid) {
        if (currentContextValid) {
            if (vao) glDeleteVertexArrays(1, &vao);
            if (vbo) glDeleteBuffers(1, &vbo);
            if (ebo) glDeleteBuffers(1, &ebo);
            if (tex) glDeleteTextures(1, &tex);
            if (flashTex) glDeleteTextures(1, &flashTex);
        }
        assetKey = 0;
        displayId.clear();
        vao = vbo = ebo = tex = flashTex = 0;
        groups.clear();
    }
};

struct PackedVert {
    float px, py, pz;
    float u, v;
    float nx, ny, nz;
};
static_assert(sizeof(PackedVert) == 32);

using EglSwapBuffersFn = EGLBoolean (*)(EGLDisplay, EGLSurface);
using GlClearFn = void (*)(GLbitfield);
using GlClearBufferfvFn = void (*)(GLenum, GLint, const GLfloat*);
using GlClearBufferfiFn = void (*)(GLenum, GLint, GLfloat, GLint);

std::mutex gHookMutex;
void* gEglSwapTarget = nullptr;
EglSwapBuffersFn gOrigEglSwap = nullptr;
void* gGlClearTarget = nullptr;
GlClearFn gOrigGlClear = nullptr;
void* gGlClearBufFvTarget = nullptr;
GlClearBufferfvFn gOrigGlClearBufFv = nullptr;
void* gGlClearBufFiTarget = nullptr;
GlClearBufferfiFn gOrigGlClearBufFi = nullptr;

thread_local bool tInOurGl = false;

glm::mat3 safeNormalMatrix(const glm::mat4& mv) {
    const glm::mat3 upper(mv);
    const float det = glm::determinant(upper);
    if (std::isfinite(det) && std::fabs(det) > 1e-7f) {
        return glm::transpose(glm::inverse(upper));
    }
    return upper;
}

glm::mat4 proceduralMeleeTransform(float p) {
    if (p < 0.0f || p > 1.0f) return glm::mat4(1.0f);

    float thrust = 0.0f;
    float side = 0.0f;
    float lift = 0.0f;
    float yawDeg = 0.0f;
    float pitchDeg = 0.0f;
    float rollDeg = 0.0f;

    auto smoothstep = [](float t) {
        t = std::clamp(t, 0.0f, 1.0f);
        return t * t * (3.0f - 2.0f * t);
    };

    if (p < 0.22f) {
        const float u = smoothstep(p / 0.22f);
        thrust = 0.07f * u;
        side = 0.06f * u;
        lift = -0.02f * u;
        yawDeg = -14.0f * u;
        pitchDeg = 8.0f * u;
        rollDeg = -12.0f * u;
    } else if (p < 0.48f) {
        const float u = smoothstep((p - 0.22f) / 0.26f);
        thrust = 0.07f * (1.0f - u) - 0.26f * u;
        side = 0.06f * (1.0f - u) - 0.19f * u;
        lift = -0.02f * (1.0f - u) + 0.045f * u;
        yawDeg = -14.0f * (1.0f - u) + 34.0f * u;
        pitchDeg = 8.0f * (1.0f - u) - 16.0f * u;
        rollDeg = -12.0f * (1.0f - u) + 28.0f * u;
    } else {
        const float u = smoothstep((p - 0.48f) / 0.52f);
        const float r = 1.0f - u;
        thrust = -0.26f * r;
        side = -0.19f * r;
        lift = 0.045f * r;
        yawDeg = 34.0f * r;
        pitchDeg = -16.0f * r;
        rollDeg = 28.0f * r;
    }

    glm::mat4 m(1.0f);
    m = glm::translate(m, glm::vec3(side, lift, thrust));
    m = glm::rotate(m, glm::radians(yawDeg), glm::vec3(0.0f, 1.0f, 0.0f));
    m = glm::rotate(m, glm::radians(pitchDeg), glm::vec3(1.0f, 0.0f, 0.0f));
    m = glm::rotate(m, glm::radians(rollDeg), glm::vec3(0.0f, 0.0f, 1.0f));
    return m;
}

}

struct GunRenderer3D::Impl {
    SnapshotFn snapshotFn;
    MuzzleFn muzzleFn;
    std::mutex frameMutex;
    std::atomic<bool> hookInstalled{false};
    std::atomic<bool> preUiHookInstalled{false};
    std::atomic<bool> drewPreUi{false};
    std::atomic<bool> enabled{true};
    std::atomic<bool> armsEnabled{true};
    std::atomic<bool> shellsEnabled{true};
    std::atomic<bool> turnInertiaEnabled{true};
    std::atomic<bool> laserEnabled{true};
    std::atomic<int> laserColorOverride{-1};
    std::atomic<bool> syncArmSkinEnabled{true};
    std::atomic<bool> dynamicLightingEnabled{true};
    std::atomic<bool> scopeThermalEnabled{true};
    std::atomic<int> thermalModeOverride{0};
    std::atomic<bool> expScopeLensEnabled{true};
    std::atomic<bool> hasPlayerSkin{false};
    std::mutex skinMutex;
    RawRgbaTexture pendingPlayerSkin;
    bool pendingPlayerSkinDirty = false;
    std::atomic<bool> inMenu{false};
    std::atomic<bool> inWorld{false};
    std::atomic<bool> firstPerson{true};
    std::atomic<bool> glReady{false};
    std::atomic<int> viewportW{0};
    std::atomic<int> viewportH{0};
    std::atomic<uint64_t> framesDrawn{0};
    std::atomic<uint32_t> lastDrawCalls{0};
    std::atomic<uint32_t> lastTriangles{0};
    std::atomic<uint32_t> activeShellsCount{0};
    std::atomic<uint32_t> drawnAttachmentsCount{0};
    mutable std::mutex infoMutex;
    std::string loadedModel;

    EGLSurface trackedSurface = EGL_NO_SURFACE;
    bool sceneStarted = false;
    bool drewThisFrame = false;
    GLint worldFbo = -1;
    GLint sceneStartProgram = 0;
    int sceneSurfW = 0;
    int sceneSurfH = 0;

    EGLContext boundCtx = EGL_NO_CONTEXT;
    bool initFailed = false;
    GLuint gunProg = 0;
    GLint uGunMvp = -1, uGunMv = -1, uGunNormalMat = -1, uGunTex = -1, uGunEnvLightTex = -1;
    GLint uGunIllum = -1, uGunAlphaCut = -1, uGunAlphaMul = -1, uGunFlashGlow = -1;
    GLint uGunDynamicLight = -1, uGunMinAmbient = -1;

    GLuint scopeVisionProg = 0;
    GLint uSvSceneTex = -1, uSvMode = -1, uSvGain = -1, uSvNoise = -1;
    GLint uSvTime = -1, uSvAspect = -1, uSvTexel = -1, uSvVignette = -1;
    GLuint scopeMaskProg = 0;
    GLint uScopeMaskMvp = -1;

    GLint uSvTanHalf = -1;
    GLint uSvHeatCount = -1;
    GLint uSvHeat[24] = {};

    GLuint envLightFbo = 0, envLightTex = 0;
    bool envLightValid = false;
    std::chrono::steady_clock::time_point nextEnvLightSample{};
    GLint envLightSource = -1;

    GLuint scopeBgFbo = 0, scopeBgTex = 0;
    int scopeBgW = 0, scopeBgH = 0;
    bool scopeFullSize = false;

    GLuint playerSkinTex = 0;

    GLuint flashProg = 0;
    GLint uFlashMvp = -1, uFlashTex = -1, uFlashIntensity = -1;
    GLuint flashVao = 0, flashVbo = 0;
    GLuint defaultFlashTex = 0;

    GLuint blitProg = 0;
    GLint uBlitTex = -1;
    GLint uBlitLinear = -1;
    GLuint blitVao = 0, blitVbo = 0;

    GLuint blurProg = 0;
    GLint uBlurTex = -1;
    GLint uBlurStep = -1;
    GLint uBlurTint = -1;
    GLint uBlurAlpha = -1;
    GLuint blurFbo[2]{0, 0};
    GLuint blurTex[2]{0, 0};
    int blurW = 0, blurH = 0;

    GLuint laserProg = 0;
    GLint uLaserMvp = -1, uLaserColor = -1, uLaserStrength = -1;
    GLuint laserVao = 0, laserVbo = 0, laserEbo = 0;
    GLsizei laserIndexCount = 0;

    GLuint lensProg = 0;
    GLint uLensColor = -1, uLensCenter = -1, uLensAspect = -1, uLensRadius = -1, uLensVignette = -1;

    GLuint fbo = 0, fboColor = 0, fboDepth = 0;
    bool fboHasStencil = false;
    int fboW = 0, fboH = 0;

    GLuint armVao[2]{0, 0};
    GLuint armVbo[2]{0, 0};
    GLuint armEbo[2]{0, 0};
    GLsizei armIndexCount[2]{0, 0};
    GLuint armTex = 0;

    GpuGunMesh activeGun;
    GpuGunMesh activeShell;
    std::array<GpuGunMesh, 6> activeAtts;
    model::BoneFrame boneFrame;
    model::BoneFrame attFrame;
    model::BoneFrame opticFrame;
    uint64_t opticFrameAssetKey = 0;
    model::BoneFrame shellFrame;
    model::shell::Queue shellQueue;
    struct ActiveTracer : RenderFrame3D::TracerRequest {
        glm::vec3 muzzleOffset{0.f};
        glm::vec3 pos{0.f}, previous{0.f};
        int tick = 0;

        void advance(int target) {
            while (tick < target) {
                previous = pos;
                pos += velocity;
                velocity *= 1.f - friction;
                velocity.y -= gravity;
                ++tick;
            }
        }
        glm::vec3 sample(float t) const {
            const float fraction = t - static_cast<float>(tick);
            return fraction < 0.f ? glm::mix(previous, pos, 1.f + fraction) : pos + velocity * fraction;
        }
    };
    uint64_t tracerEpoch = 0;
    std::vector<ActiveTracer> activeTracers;
    model::ScopeViewSwitcher scopeViewSwitcher;
    uint64_t lastScopeAttKey = 0;
    model::AimDynamics aimFovDynamics{1.2f, 1.2f, 0.5f};
    uint64_t lastFovAssetKey = 0;
    float lastIdleTime = -1.0f;

    void resetHandlesForNewContext(bool deleteInCurrent) {
        activeGun.destroy(deleteInCurrent);
        activeShell.destroy(deleteInCurrent);
        for (auto& a : activeAtts) a.destroy(deleteInCurrent);
        shellQueue.clear();
        activeTracers.clear();
        if (deleteInCurrent) {
            if (fbo) glDeleteFramebuffers(1, &fbo);
            if (fboColor) glDeleteTextures(1, &fboColor);
            if (fboDepth) glDeleteRenderbuffers(1, &fboDepth);
            if (gunProg) glDeleteProgram(gunProg);
            if (flashProg) glDeleteProgram(flashProg);
            if (blitProg) glDeleteProgram(blitProg);
            if (laserProg) glDeleteProgram(laserProg);
            if (lensProg) glDeleteProgram(lensProg);
            if (flashVao) glDeleteVertexArrays(1, &flashVao);
            if (flashVbo) glDeleteBuffers(1, &flashVbo);
            if (defaultFlashTex) glDeleteTextures(1, &defaultFlashTex);
            if (blitVao) glDeleteVertexArrays(1, &blitVao);
            if (blitVbo) glDeleteBuffers(1, &blitVbo);
            if (laserVao) glDeleteVertexArrays(1, &laserVao);
            if (laserVbo) glDeleteBuffers(1, &laserVbo);
            if (laserEbo) glDeleteBuffers(1, &laserEbo);
            for (int i = 0; i < 2; ++i) {
                if (armVao[i]) glDeleteVertexArrays(1, &armVao[i]);
                if (armVbo[i]) glDeleteBuffers(1, &armVbo[i]);
                if (armEbo[i]) glDeleteBuffers(1, &armEbo[i]);
            }
            if (armTex) glDeleteTextures(1, &armTex);
            if (playerSkinTex) glDeleteTextures(1, &playerSkinTex);
            if (scopeVisionProg) glDeleteProgram(scopeVisionProg);
            if (scopeMaskProg) glDeleteProgram(scopeMaskProg);
            if (envLightFbo) glDeleteFramebuffers(1, &envLightFbo);
            if (envLightTex) glDeleteTextures(1, &envLightTex);
            if (scopeBgFbo) glDeleteFramebuffers(1, &scopeBgFbo);
            if (scopeBgTex) glDeleteTextures(1, &scopeBgTex);
            if (blurProg) glDeleteProgram(blurProg);
            for (int i = 0; i < 2; ++i) {
                if (blurFbo[i]) glDeleteFramebuffers(1, &blurFbo[i]);
                if (blurTex[i]) glDeleteTextures(1, &blurTex[i]);
            }
        }
        fbo = fboColor = fboDepth = 0;
        fboHasStencil = false;
        fboW = fboH = 0;
        envLightFbo = envLightTex = 0;
        envLightValid = false;
        scopeBgFbo = scopeBgTex = 0;
        scopeBgW = scopeBgH = 0;
        nextEnvLightSample = {};
        envLightSource = -1;
        scopeMaskProg = 0;
        blurProg = 0;
        blurFbo[0] = blurFbo[1] = 0;
        blurTex[0] = blurTex[1] = 0;
        blurW = blurH = 0;
        gunProg = flashProg = blitProg = laserProg = lensProg = scopeVisionProg = 0;
        flashVao = flashVbo = defaultFlashTex = 0;
        blitVao = blitVbo = 0;
        laserVao = laserVbo = laserEbo = 0;
        laserIndexCount = 0;
        for (int i = 0; i < 2; ++i) {
            armVao[i] = armVbo[i] = armEbo[i] = 0;
            armIndexCount[i] = 0;
        }
        armTex = 0;
        playerSkinTex = 0;
        {
            std::lock_guard slock(skinMutex);
            if (!pendingPlayerSkin.rgba.empty()) pendingPlayerSkinDirty = true;
        }
        initFailed = false;
        glReady.store(false, std::memory_order_relaxed);
    }

    bool ensureGlInit(EGLContext ctx) {
        if (ctx == EGL_NO_CONTEXT) return false;
        if (ctx != boundCtx) {

            resetHandlesForNewContext(false);
            boundCtx = ctx;
        }
        if (gunProg) return true;
        if (initFailed) return false;

        const char* ver = reinterpret_cast<const char*>(glGetString(GL_VERSION));
        __android_log_print(ANDROID_LOG_INFO, kTag, "Initializing GLES3 3D viewmodel renderer (%s)", ver ? ver : "?");

        gunProg = linkProgram(kGunVertSrc, kGunFragSrc);
        flashProg = linkProgram(kFlashVertSrc, kFlashFragSrc);
        blitProg = linkProgram(kBlitVertSrc, kBlitFragSrc);
        if (!gunProg || !flashProg || !blitProg) {
            initFailed = true;
            resetHandlesForNewContext(true);
            return false;
        }

        uGunMvp = glGetUniformLocation(gunProg, "u_mvp");
        uGunMv = glGetUniformLocation(gunProg, "u_mv");
        uGunNormalMat = glGetUniformLocation(gunProg, "u_normalMat");
        uGunTex = glGetUniformLocation(gunProg, "u_tex");
        uGunEnvLightTex = glGetUniformLocation(gunProg, "u_envLightTex");
        uGunIllum = glGetUniformLocation(gunProg, "u_illum");
        uGunAlphaCut = glGetUniformLocation(gunProg, "u_alphaCut");
        uGunAlphaMul = glGetUniformLocation(gunProg, "u_alphaMul");
        uGunFlashGlow = glGetUniformLocation(gunProg, "u_flashGlow");
        uGunDynamicLight = glGetUniformLocation(gunProg, "u_dynamicLight");
        uGunMinAmbient = glGetUniformLocation(gunProg, "u_minAmbient");

        scopeMaskProg = linkProgram(kScopeMaskVertSrc, kScopeMaskFragSrc);
        if (scopeMaskProg) uScopeMaskMvp = glGetUniformLocation(scopeMaskProg, "u_mvp");

        scopeVisionProg = linkProgram(kBlitVertSrc, kScopeVisionFragSrc);
        if (scopeVisionProg) {
            uSvSceneTex = glGetUniformLocation(scopeVisionProg, "u_sceneTex");
            uSvMode = glGetUniformLocation(scopeVisionProg, "u_mode");
            uSvGain = glGetUniformLocation(scopeVisionProg, "u_gain");
            uSvNoise = glGetUniformLocation(scopeVisionProg, "u_noise");
            uSvTime = glGetUniformLocation(scopeVisionProg, "u_time");
            uSvAspect = glGetUniformLocation(scopeVisionProg, "u_aspect");
            uSvTexel = glGetUniformLocation(scopeVisionProg, "u_texel");
            uSvVignette = glGetUniformLocation(scopeVisionProg, "u_vignette");
            uSvHeatCount = glGetUniformLocation(scopeVisionProg, "u_heatCount");
            uSvTanHalf = glGetUniformLocation(scopeVisionProg, "u_thermalTanHalf");
            for (int hi = 0; hi < 24; ++hi) {
                char heatName[24];
                snprintf(heatName, sizeof(heatName), "u_heat[%d]", hi);
                uSvHeat[hi] = glGetUniformLocation(scopeVisionProg, heatName);
            }
            __android_log_print(ANDROID_LOG_INFO, kTag, "Scope thermal/NVG post-process shader compiled OK");
        } else {
            __android_log_print(ANDROID_LOG_WARN, kTag, "Scope thermal/NVG shader failed; using tint fallback");
        }

        {
            glGenTextures(1, &envLightTex);
            glBindTexture(GL_TEXTURE_2D, envLightTex);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            std::vector<uint8_t> white(16 * 16 * 4, 255u);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 16, 16, 0, GL_RGBA, GL_UNSIGNED_BYTE, white.data());
            glGenerateMipmap(GL_TEXTURE_2D);
            glGenFramebuffers(1, &envLightFbo);
            glBindFramebuffer(GL_FRAMEBUFFER, envLightFbo);
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, envLightTex, 0);
            if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
                glDeleteFramebuffers(1, &envLightFbo);
                envLightFbo = 0;
            }
            glBindFramebuffer(GL_FRAMEBUFFER, 0);
        }

        uFlashMvp = glGetUniformLocation(flashProg, "u_mvp");
        uFlashTex = glGetUniformLocation(flashProg, "u_tex");
        uFlashIntensity = glGetUniformLocation(flashProg, "u_intensity");

        uBlitTex = glGetUniformLocation(blitProg, "u_tex");
        uBlitLinear = glGetUniformLocation(blitProg, "u_linearOut");

        static constexpr const char* kBlurFragSrc = R"GLSL(#version 300 es
precision mediump float;
in vec2 v_uv;
uniform sampler2D u_tex;
uniform vec2 u_step;
uniform vec3 u_tint;
uniform float u_alpha;
out vec4 fragColor;
void main() {
    vec3 c = texture(u_tex, v_uv).rgb * 0.2270270;
    c += texture(u_tex, clamp(v_uv + u_step * 1.3846154, vec2(0.002), vec2(0.998))).rgb * 0.3162162;
    c += texture(u_tex, clamp(v_uv - u_step * 1.3846154, vec2(0.002), vec2(0.998))).rgb * 0.3162162;
    c += texture(u_tex, clamp(v_uv + u_step * 3.2307692, vec2(0.002), vec2(0.998))).rgb * 0.0702703;
    c += texture(u_tex, clamp(v_uv - u_step * 3.2307692, vec2(0.002), vec2(0.998))).rgb * 0.0702703;
    fragColor = vec4(c * u_tint, u_alpha);
}
)GLSL";
        blurProg = linkProgram(kBlitVertSrc, kBlurFragSrc);
        if (blurProg) {
            uBlurTex = glGetUniformLocation(blurProg, "u_tex");
            uBlurStep = glGetUniformLocation(blurProg, "u_step");
            uBlurTint = glGetUniformLocation(blurProg, "u_tint");
            uBlurAlpha = glGetUniformLocation(blurProg, "u_alpha");
        }

        laserProg = linkProgram(kLaserVertSrc, kLaserFragSrc);
        if (laserProg) {
            uLaserMvp = glGetUniformLocation(laserProg, "u_mvp");
            uLaserColor = glGetUniformLocation(laserProg, "u_color");
            uLaserStrength = glGetUniformLocation(laserProg, "u_strength");
            const auto unit = model::laser::unitBeamVertices(true);
            struct BeamPack { float x, y, z, a; };
            std::array<BeamPack, 32> bv{};
            for (size_t i = 0; i < unit.size(); ++i) {
                bv[i] = {unit[i].pos.x, unit[i].pos.y, unit[i].pos.z, unit[i].alpha};
            }
            std::array<uint16_t, 48> bi{};
            for (uint16_t q = 0; q < 8; ++q) {
                const uint16_t b = static_cast<uint16_t>(q * 4);
                bi[q * 6 + 0] = b;
                bi[q * 6 + 1] = static_cast<uint16_t>(b + 1);
                bi[q * 6 + 2] = static_cast<uint16_t>(b + 2);
                bi[q * 6 + 3] = b;
                bi[q * 6 + 4] = static_cast<uint16_t>(b + 2);
                bi[q * 6 + 5] = static_cast<uint16_t>(b + 3);
            }
            glGenVertexArrays(1, &laserVao);
            glGenBuffers(1, &laserVbo);
            glGenBuffers(1, &laserEbo);
            glBindVertexArray(laserVao);
            glBindBuffer(GL_ARRAY_BUFFER, laserVbo);
            glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(sizeof(bv)), bv.data(), GL_STATIC_DRAW);
            glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, laserEbo);
            glBufferData(GL_ELEMENT_ARRAY_BUFFER, static_cast<GLsizeiptr>(sizeof(bi)), bi.data(), GL_STATIC_DRAW);
            glEnableVertexAttribArray(0);
            glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(BeamPack), reinterpret_cast<void*>(0));
            glEnableVertexAttribArray(1);
            glVertexAttribPointer(1, 1, GL_FLOAT, GL_FALSE, sizeof(BeamPack), reinterpret_cast<void*>(12));
            laserIndexCount = static_cast<GLsizei>(bi.size());
        }

        lensProg = linkProgram(kLensVertSrc, kLensFragSrc);
        if (lensProg) {
            uLensColor = glGetUniformLocation(lensProg, "u_color");
            uLensCenter = glGetUniformLocation(lensProg, "u_center");
            uLensAspect = glGetUniformLocation(lensProg, "u_aspect");
            uLensRadius = glGetUniformLocation(lensProg, "u_radius");
            uLensVignette = glGetUniformLocation(lensProg, "u_vignette");
        }

        static constexpr float kBlitVerts[] = {
            -1.0f, -1.0f, 0.0f, 0.0f,
             1.0f, -1.0f, 1.0f, 0.0f,
             1.0f,  1.0f, 1.0f, 1.0f,
            -1.0f, -1.0f, 0.0f, 0.0f,
             1.0f,  1.0f, 1.0f, 1.0f,
            -1.0f,  1.0f, 0.0f, 1.0f,
        };
        glGenVertexArrays(1, &blitVao);
        glGenBuffers(1, &blitVbo);
        glBindVertexArray(blitVao);
        glBindBuffer(GL_ARRAY_BUFFER, blitVbo);
        glBufferData(GL_ARRAY_BUFFER, sizeof(kBlitVerts), kBlitVerts, GL_STATIC_DRAW);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), nullptr);
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), reinterpret_cast<void*>(2 * sizeof(float)));

        static constexpr float kFlashVerts[] = {
            -0.5f, -0.5f, 0.0f, 0.0f, 1.0f,
             0.5f, -0.5f, 0.0f, 1.0f, 1.0f,
             0.5f,  0.5f, 0.0f, 1.0f, 0.0f,
            -0.5f, -0.5f, 0.0f, 0.0f, 1.0f,
             0.5f,  0.5f, 0.0f, 1.0f, 0.0f,
            -0.5f,  0.5f, 0.0f, 0.0f, 0.0f,
        };
        glGenVertexArrays(1, &flashVao);
        glGenBuffers(1, &flashVbo);
        glBindVertexArray(flashVao);
        glBindBuffer(GL_ARRAY_BUFFER, flashVbo);
        glBufferData(GL_ARRAY_BUFFER, sizeof(kFlashVerts), kFlashVerts, GL_STATIC_DRAW);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 5 * sizeof(float), nullptr);
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 5 * sizeof(float), reinterpret_cast<void*>(3 * sizeof(float)));

        auto procFlash = buildProceduralFlash();
        defaultFlashTex = uploadRgbaTexture(procFlash.data(), 64, 64, true);

        auto armSkin = buildTacticalArmSkin();
        armTex = uploadRgbaTexture(armSkin.data(), 64, 64, false);
        for (int s = 0; s < 2; ++s) {
            const auto armSide = (s == 0) ? model::Arm::Left : model::Arm::Right;
            auto verts = model::playerArmVertices(armSide, false, false, {64, 64}, 0.0f);
            std::vector<PackedVert> pv;
            std::vector<uint16_t> idx;
            pv.reserve(verts.size());
            idx.reserve((verts.size() / 4) * 6);
            for (const auto& v : verts) {
                pv.push_back({v.pos.x, v.pos.y, v.pos.z, v.uv.x, v.uv.y, v.normal.x, v.normal.y, v.normal.z});
            }
            for (size_t q = 0; q + 3 < pv.size(); q += 4) {
                const auto b = static_cast<uint16_t>(q);
                idx.push_back(b); idx.push_back(b + 1); idx.push_back(b + 2);
                idx.push_back(b); idx.push_back(b + 2); idx.push_back(b + 3);
            }
            glGenVertexArrays(1, &armVao[s]);
            glGenBuffers(1, &armVbo[s]);
            glGenBuffers(1, &armEbo[s]);
            glBindVertexArray(armVao[s]);
            glBindBuffer(GL_ARRAY_BUFFER, armVbo[s]);
            glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(pv.size() * sizeof(PackedVert)), pv.data(), GL_STATIC_DRAW);
            glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, armEbo[s]);
            glBufferData(GL_ELEMENT_ARRAY_BUFFER, static_cast<GLsizeiptr>(idx.size() * sizeof(uint16_t)), idx.data(), GL_STATIC_DRAW);
            glEnableVertexAttribArray(0);
            glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(PackedVert), reinterpret_cast<void*>(0));
            glEnableVertexAttribArray(1);
            glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(PackedVert), reinterpret_cast<void*>(12));
            glEnableVertexAttribArray(2);
            glVertexAttribPointer(2, 3, GL_FLOAT, GL_FALSE, sizeof(PackedVert), reinterpret_cast<void*>(20));
            armIndexCount[s] = static_cast<GLsizei>(idx.size());
        }

        glReady.store(true, std::memory_order_relaxed);
        return true;
    }

    bool ensureFbo(int targetW, int targetH) {

        int w = targetW;
        int h = targetH;
        const int maxDim = 1920;
        if (w > maxDim || h > maxDim) {
            const float s = static_cast<float>(maxDim) / static_cast<float>(std::max(w, h));
            w = std::max(320, static_cast<int>(w * s));
            h = std::max(180, static_cast<int>(h * s));
        }
        if (fbo && fboW == w && fboH == h) return true;

        if (fbo) glDeleteFramebuffers(1, &fbo);
        if (fboColor) glDeleteTextures(1, &fboColor);
        if (fboDepth) glDeleteRenderbuffers(1, &fboDepth);
        fbo = fboColor = fboDepth = 0;

        glGenTextures(1, &fboColor);
        glBindTexture(GL_TEXTURE_2D, fboColor);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_BASE_LEVEL, 0);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);

        glGenRenderbuffers(1, &fboDepth);
        glBindRenderbuffer(GL_RENDERBUFFER, fboDepth);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, w, h);

        glGenFramebuffers(1, &fbo);
        glBindFramebuffer(GL_FRAMEBUFFER, fbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, fboColor, 0);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, fboDepth);
        fboHasStencil = true;

        GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
        if (status != GL_FRAMEBUFFER_COMPLETE) {
            __android_log_print(ANDROID_LOG_WARN, kTag,
                "DEPTH24_STENCIL8 FBO incomplete (0x%x), retrying DEPTH_COMPONENT24 (%dx%d)", status, w, h);
            glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, 0);
            glBindRenderbuffer(GL_RENDERBUFFER, fboDepth);
            glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, w, h);
            glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, fboDepth);
            fboHasStencil = false;
            status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
        }
        if (status != GL_FRAMEBUFFER_COMPLETE) {
            __android_log_print(ANDROID_LOG_ERROR, kTag, "Offscreen FBO incomplete: 0x%x (%dx%d)", status, w, h);
            glDeleteFramebuffers(1, &fbo);
            glDeleteTextures(1, &fboColor);
            glDeleteRenderbuffers(1, &fboDepth);
            fbo = fboColor = fboDepth = 0;
            fboHasStencil = false;
            fboW = fboH = 0;
            return false;
        }
        __android_log_print(ANDROID_LOG_INFO, kTag, "Offscreen FBO ready: %dx%d stencil=%d", w, h, fboHasStencil ? 1 : 0);
        fboW = w;
        fboH = h;
        return true;
    }

    bool ensureRigidMeshUploaded(
        GpuGunMesh& slot,
        uint64_t assetKey,
        const std::string& label,
        const model::RigidGunModel& rigid,
        const RawRgbaTexture& tex
    ) {
        if (assetKey == 0) {
            slot.destroy(true);
            return false;
        }
        if (slot.assetKey == assetKey && slot.vao != 0) return true;
        slot.destroy(true);

        std::vector<PackedVert> verts;
        std::vector<uint32_t> indices;
        size_t totalVerts = 0;
        for (const auto& g : rigid.groups) totalVerts += g.vertices.size();
        if (totalVerts == 0 || tex.rgba.empty() || tex.width <= 0 || tex.height <= 0) return false;

        verts.reserve(totalVerts);
        indices.reserve((totalVerts / 4) * 6);
        slot.groups.reserve(rigid.groups.size());

        for (const auto& g : rigid.groups) {
            if (g.vertices.size() < 4) continue;
            const size_t firstIdx = indices.size();
            const uint32_t baseV = static_cast<uint32_t>(verts.size());
            for (const auto& v : g.vertices) {
                verts.push_back({v.pos.x, v.pos.y, v.pos.z, v.uv.x, v.uv.y, v.normal.x, v.normal.y, v.normal.z});
            }
            const size_t quads = g.vertices.size() / 4;
            for (size_t q = 0; q < quads; ++q) {
                const uint32_t b = baseV + static_cast<uint32_t>(q * 4);
                indices.push_back(b); indices.push_back(b + 1); indices.push_back(b + 2);
                indices.push_back(b); indices.push_back(b + 2); indices.push_back(b + 3);
            }
            slot.groups.push_back(GpuGroupRange{
                g.bone,
                g.illuminated,
                static_cast<GLsizei>(indices.size() - firstIdx),
                firstIdx * sizeof(uint32_t),
            });
        }
        if (indices.empty()) return false;

        glGenVertexArrays(1, &slot.vao);
        glGenBuffers(1, &slot.vbo);
        glGenBuffers(1, &slot.ebo);
        glBindVertexArray(slot.vao);
        glBindBuffer(GL_ARRAY_BUFFER, slot.vbo);
        glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(verts.size() * sizeof(PackedVert)), verts.data(), GL_STATIC_DRAW);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, slot.ebo);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, static_cast<GLsizeiptr>(indices.size() * sizeof(uint32_t)), indices.data(), GL_STATIC_DRAW);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(PackedVert), reinterpret_cast<void*>(0));
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(PackedVert), reinterpret_cast<void*>(12));
        glEnableVertexAttribArray(2);
        glVertexAttribPointer(2, 3, GL_FLOAT, GL_FALSE, sizeof(PackedVert), reinterpret_cast<void*>(20));

        slot.tex = uploadRgbaTexture(tex.rgba.data(), tex.width, tex.height, false);
        slot.assetKey = assetKey;
        slot.displayId = label;
        return slot.tex != 0;
    }

    bool ensureGunUploaded(const GunModelAsset& asset) {
        if (activeGun.assetKey == asset.assetKey && activeGun.vao != 0) return true;
        activeGun.destroy(true);

        std::vector<PackedVert> verts;
        std::vector<uint32_t> indices;
        size_t totalVerts = 0;
        for (const auto& g : asset.rigid.groups) totalVerts += g.vertices.size();
        if (totalVerts == 0 || asset.gunTexture.rgba.empty()) return false;

        verts.reserve(totalVerts);
        indices.reserve((totalVerts / 4) * 6);
        activeGun.groups.reserve(asset.rigid.groups.size());

        for (const auto& g : asset.rigid.groups) {
            if (g.vertices.size() < 4) continue;
            const size_t firstIdx = indices.size();
            const uint32_t baseV = static_cast<uint32_t>(verts.size());
            for (const auto& v : g.vertices) {
                verts.push_back({v.pos.x, v.pos.y, v.pos.z, v.uv.x, v.uv.y, v.normal.x, v.normal.y, v.normal.z});
            }
            const size_t quads = g.vertices.size() / 4;
            for (size_t q = 0; q < quads; ++q) {
                const uint32_t b = baseV + static_cast<uint32_t>(q * 4);
                indices.push_back(b); indices.push_back(b + 1); indices.push_back(b + 2);
                indices.push_back(b); indices.push_back(b + 2); indices.push_back(b + 3);
            }
            activeGun.groups.push_back(GpuGroupRange{
                g.bone,
                g.illuminated,
                static_cast<GLsizei>(indices.size() - firstIdx),
                firstIdx * sizeof(uint32_t),
            });
        }
        if (indices.empty()) return false;

        glGenVertexArrays(1, &activeGun.vao);
        glGenBuffers(1, &activeGun.vbo);
        glGenBuffers(1, &activeGun.ebo);
        glBindVertexArray(activeGun.vao);
        glBindBuffer(GL_ARRAY_BUFFER, activeGun.vbo);
        glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(verts.size() * sizeof(PackedVert)), verts.data(), GL_STATIC_DRAW);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, activeGun.ebo);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, static_cast<GLsizeiptr>(indices.size() * sizeof(uint32_t)), indices.data(), GL_STATIC_DRAW);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(PackedVert), reinterpret_cast<void*>(0));
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(PackedVert), reinterpret_cast<void*>(12));
        glEnableVertexAttribArray(2);
        glVertexAttribPointer(2, 3, GL_FLOAT, GL_FALSE, sizeof(PackedVert), reinterpret_cast<void*>(20));

        activeGun.tex = uploadRgbaTexture(
            asset.gunTexture.rgba.data(),
            asset.gunTexture.width,
            asset.gunTexture.height,
            false
        );
        if (!asset.muzzleTexture.rgba.empty()) {
            activeGun.flashTex = uploadRgbaTexture(
                asset.muzzleTexture.rgba.data(),
                asset.muzzleTexture.width,
                asset.muzzleTexture.height,
                true
            );
        }

        activeGun.assetKey = asset.assetKey;
        activeGun.displayId = asset.displayId;
        {
            std::lock_guard lock(infoMutex);
            loadedModel = asset.displayId;
        }
        __android_log_print(
            ANDROID_LOG_INFO, kTag,
            "Uploaded 3D gun '%s': %zu groups, %zu verts, %zu tris, tex=%dx%d",
            asset.displayId.c_str(),
            activeGun.groups.size(),
            verts.size(),
            indices.size() / 3,
            asset.gunTexture.width,
            asset.gunTexture.height
        );
        return true;
    }

    void beforeClear(GLbitfield mask) {
        std::unique_lock frameLock(frameMutex, std::try_to_lock);
        if (!frameLock.owns_lock()) return;
        if (!enabled.load(std::memory_order_relaxed)) return;
        if (inMenu.load(std::memory_order_relaxed)) return;
        if (!inWorld.load(std::memory_order_relaxed)) return;
        if (!firstPerson.load(std::memory_order_relaxed)) return;
        if (!snapshotFn) return;

        const bool colorClear = (mask & GL_COLOR_BUFFER_BIT) != 0;
        const bool depthClear = (mask & GL_DEPTH_BUFFER_BIT) != 0;
        if (!colorClear && (!depthClear || !sceneStarted || drewThisFrame)) return;

        EGLContext ctx = eglGetCurrentContext();
        EGLSurface surface = eglGetCurrentSurface(EGL_DRAW);
        EGLDisplay dpy = eglGetCurrentDisplay();
        if (ctx == EGL_NO_CONTEXT || surface == EGL_NO_SURFACE || dpy == EGL_NO_DISPLAY) return;

        const bool sameSurface = (ctx == boundCtx && surface == trackedSurface);
        if (sameSurface && drewThisFrame) return;

        GLint vp[4]{};
        glGetIntegerv(GL_VIEWPORT, vp);
        EGLint w = sceneSurfW;
        EGLint h = sceneSurfH;
        if (colorClear || !sameSurface || w < 320 || h < 180) {
            if (!eglQuerySurface(dpy, surface, EGL_WIDTH, &w) ||
                !eglQuerySurface(dpy, surface, EGL_HEIGHT, &h)) {
                return;
            }
        }
        if (w < 320 || h < 180) return;
        if (vp[0] != 0 || vp[1] != 0 || vp[2] != w || vp[3] != h) return;

        if (glIsEnabled(GL_SCISSOR_TEST)) {
            GLint sc[4]{};
            glGetIntegerv(GL_SCISSOR_BOX, sc);
            if (sc[0] > 0 || sc[1] > 0 || sc[0] + sc[2] < w || sc[1] + sc[3] < h) return;
        }

        GLint depthBits = 0;
        glGetIntegerv(GL_DEPTH_BITS, &depthBits);
        if (depthBits == 0) return;

        GLint curFbo = 0;
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &curFbo);

        if (!sameSurface) {
            trackedSurface = surface;
            sceneStarted = false;
            drewThisFrame = false;
            worldFbo = -1;
        }

        if (colorClear) {
            if (!drewThisFrame) {
                sceneStarted = true;
                sceneSurfW = w;
                sceneSurfH = h;
                worldFbo = curFbo;
                glGetIntegerv(GL_CURRENT_PROGRAM, &sceneStartProgram);
            }
            return;
        }

        if (!sceneStarted || drewThisFrame || curFbo != worldFbo) return;
        GLint sceneProg = 0;
        glGetIntegerv(GL_CURRENT_PROGRAM, &sceneProg);
        if (!sceneProg || sceneProg == sceneStartProgram) return;

        if (!gWorldPass.load(std::memory_order_acquire)) return;
        bholes::drawPreUi();

        if (renderIntoTarget(ctx, curFbo, w, h)) {
            drewThisFrame = true;
            drewPreUi.store(true, std::memory_order_relaxed);
        }
    }

    void onSwapBuffers(EGLDisplay dpy, EGLSurface surface) {
        std::unique_lock frameLock(frameMutex, std::try_to_lock);
        if (!frameLock.owns_lock()) return;
        const bool worldPass = gWorldPass.exchange(false, std::memory_order_acq_rel);
        const bool alreadyDrew = drewThisFrame;

        if (surface == trackedSurface || trackedSurface == EGL_NO_SURFACE) {
            sceneStarted = false;
            drewThisFrame = false;
            worldFbo = -1;
        }
        if (!worldPass) { gThermalViewActive.store(false, std::memory_order_relaxed); return; }
        if (alreadyDrew) return;

        if (!enabled.load(std::memory_order_relaxed)) return;
        if (inMenu.load(std::memory_order_relaxed)) return;
        if (!inWorld.load(std::memory_order_relaxed)) return;
        if (!snapshotFn) return;

        EGLint surfW = 0, surfH = 0;
        if (!eglQuerySurface(dpy, surface, EGL_WIDTH, &surfW) ||
            !eglQuerySurface(dpy, surface, EGL_HEIGHT, &surfH)) {
            return;
        }

        if (surfW < 320 || surfH < 180) return;

        EGLContext ctx = eglGetCurrentContext();
        if (ctx == EGL_NO_CONTEXT) return;

        bholes::drawOnSwap();

        if (renderIntoTarget(ctx, 0, surfW, surfH)) {
            drewPreUi.store(false, std::memory_order_relaxed);
        }
    }

    bool ensureBlurFbos(int surfW, int surfH) {
        if (!blurProg || surfW < 64 || surfH < 64) return false;
        const int wantW = std::max(64, surfW / 4);
        const int wantH = std::max(64, surfH / 4);
        if (blurFbo[0] && blurFbo[1] && blurW == wantW && blurH == wantH) return true;
        for (int i = 0; i < 2; ++i) {
            if (blurFbo[i]) glDeleteFramebuffers(1, &blurFbo[i]);
            if (blurTex[i]) glDeleteTextures(1, &blurTex[i]);
            blurFbo[i] = blurTex[i] = 0;
        }
        blurW = blurH = 0;
        drainGlErrors();
        glGenFramebuffers(2, blurFbo);
        glGenTextures(2, blurTex);
        for (int i = 0; i < 2; ++i) {
            glBindTexture(GL_TEXTURE_2D, blurTex[i]);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, wantW, wantH, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            glBindFramebuffer(GL_FRAMEBUFFER, blurFbo[i]);
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, blurTex[i], 0);
            if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
                for (int k = 0; k < 2; ++k) {
                    if (blurFbo[k]) glDeleteFramebuffers(1, &blurFbo[k]);
                    if (blurTex[k]) glDeleteTextures(1, &blurTex[k]);
                    blurFbo[k] = blurTex[k] = 0;
                }
                return false;
            }
        }
        blurW = wantW;
        blurH = wantH;
        return glGetError() == GL_NO_ERROR;
    }

    void applyBackgroundBlur(GLint targetFbo, int surfW, int surfH, float strength, float darkenMul) {
        strength = std::clamp(strength, 0.0f, 1.0f);
        if (strength <= 0.01f || !ensureBlurFbos(surfW, surfH)) return;
        drainGlErrors();

        glDisable(GL_SCISSOR_TEST);
        glDisable(GL_DEPTH_TEST);
        glDepthMask(GL_FALSE);
        glDisable(GL_STENCIL_TEST);
        glDisable(GL_CULL_FACE);

        glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(targetFbo));
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, blurFbo[0]);
        glBlitFramebuffer(0, 0, surfW, surfH, 0, 0, blurW, blurH, GL_COLOR_BUFFER_BIT, GL_LINEAR);
        if (glGetError() != GL_NO_ERROR) {
            glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(targetFbo));
            return;
        }

        const float radius = 1.0f + 1.15f * strength;
        glUseProgram(blurProg);
        glBindVertexArray(blitVao);
        glActiveTexture(GL_TEXTURE0);
        glBindSampler(0, 0);
        glUniform1i(uBlurTex, 0);
        glDisable(GL_BLEND);

        glBindFramebuffer(GL_FRAMEBUFFER, blurFbo[1]);
        glViewport(0, 0, blurW, blurH);
        glBindTexture(GL_TEXTURE_2D, blurTex[0]);
        glUniform2f(uBlurStep, radius / static_cast<float>(blurW), 0.0f);
        glUniform3f(uBlurTint, 1.0f, 1.0f, 1.0f);
        glUniform1f(uBlurAlpha, 1.0f);
        glDrawArrays(GL_TRIANGLES, 0, 6);

        glBindFramebuffer(GL_FRAMEBUFFER, blurFbo[0]);
        glBindTexture(GL_TEXTURE_2D, blurTex[1]);
        glUniform2f(uBlurStep, 0.0f, radius / static_cast<float>(blurH));
        glDrawArrays(GL_TRIANGLES, 0, 6);

        glBindFramebuffer(GL_FRAMEBUFFER, blurFbo[1]);
        glBindTexture(GL_TEXTURE_2D, blurTex[0]);
        glUniform2f(uBlurStep, (radius * 0.85f) / static_cast<float>(blurW), 0.0f);
        glDrawArrays(GL_TRIANGLES, 0, 6);

        glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(targetFbo));
        glViewport(0, 0, surfW, surfH);
        glEnable(GL_BLEND);
        glBlendEquationSeparate(GL_FUNC_ADD, GL_FUNC_ADD);
        glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
        glBindTexture(GL_TEXTURE_2D, blurTex[1]);
        glUniform2f(uBlurStep, 0.0f, (radius * 0.85f) / static_cast<float>(blurH));
        const float t = 1.0f - (1.0f - darkenMul) * strength;
        glUniform3f(uBlurTint, t * 0.96f, t * 0.99f, t * 1.02f);
        glUniform1f(uBlurAlpha, strength);
        glDrawArrays(GL_TRIANGLES, 0, 6);
        drainGlErrors();
    }

    bool renderIntoTarget(EGLContext ctx, GLint targetFbo, int surfW, int surfH) {
        try {
            return renderIntoTargetUnchecked(ctx, targetFbo, surfW, surfH);
        } catch (const std::exception& ex) {
            __android_log_print(ANDROID_LOG_ERROR, "TaCZ-Android", "render C++ exception: %s; disabling 3D until reload", ex.what());
            __android_log_print(ANDROID_LOG_ERROR, kTag, "3D renderer exception: %s", ex.what());
            enabled.store(false, std::memory_order_relaxed);
            return false;
        } catch (...) {
            __android_log_print(ANDROID_LOG_ERROR, "TaCZ-Android", "render unknown C++ exception; disabling 3D until reload");
            enabled.store(false, std::memory_order_relaxed);
            return false;
        }
    }

    bool sampleEnvironment(GLint targetFbo, int width, int height) {
        drainGlErrors();
        glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(targetFbo));
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, envLightFbo);
        glBlitFramebuffer(0, 0, width, height, 0, 0, 16, 16, GL_COLOR_BUFFER_BIT, GL_LINEAR);
        if (glGetError() != GL_NO_ERROR) return false;
        glActiveTexture(GL_TEXTURE1);
        glBindSampler(1, 0);
        glBindTexture(GL_TEXTURE_2D, envLightTex);
        glGenerateMipmap(GL_TEXTURE_2D);
        glActiveTexture(GL_TEXTURE0);
        return glGetError() == GL_NO_ERROR;
    }

    bool captureScopeColor(GLint targetFbo, int sourceW, int sourceH, bool fullSize = false) {
        const int width = fullSize ? sourceW : (sourceW + 1) / 2;
        const int height = fullSize ? sourceH : (sourceH + 1) / 2;
        if (!scopeBgFbo || scopeBgW != width || scopeBgH != height) {
            if (scopeBgFbo) glDeleteFramebuffers(1, &scopeBgFbo);
            if (scopeBgTex) glDeleteTextures(1, &scopeBgTex);
            glActiveTexture(GL_TEXTURE0);
            glGenTextures(1, &scopeBgTex);
            glBindTexture(GL_TEXTURE_2D, scopeBgTex);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);

            glGenFramebuffers(1, &scopeBgFbo);
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, scopeBgFbo);
            glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, scopeBgTex, 0);
            if (glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
                glDeleteFramebuffers(1, &scopeBgFbo);
                glDeleteTextures(1, &scopeBgTex);
                scopeBgFbo = scopeBgTex = 0;
                scopeBgW = scopeBgH = 0;
                return false;
            }
            scopeBgW = width;
            scopeBgH = height;
        }

        drainGlErrors();
        glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(targetFbo));
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, scopeBgFbo);
        glBlitFramebuffer(0, 0, sourceW, sourceH, 0, 0, width, height, GL_COLOR_BUFFER_BIT,
                          fullSize ? GL_NEAREST : GL_LINEAR);
        if (glGetError() == GL_NO_ERROR) return true;
        if (!fullSize) {
            scopeFullSize = true;
            return captureScopeColor(targetFbo, sourceW, sourceH, true);
        }

        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, scopeBgTex);
        glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 0, 0, width, height);
        return glGetError() == GL_NO_ERROR;
    }

    bool renderIntoTargetUnchecked(EGLContext ctx, GLint targetFbo, int surfW, int surfH) {
        RenderFrame3D frame = snapshotFn();

        gThermalViewActive.store(false, std::memory_order_relaxed);
        const bool wbBlurOnly = (!frame.visible || !frame.asset) && frame.workbenchOpen && frame.bgBlurEnabled;
        if (!wbBlurOnly && (!frame.visible || !frame.asset)) return false;

        struct ReentrancyGuard {
            bool prev;
            ReentrancyGuard() : prev(tInOurGl) { tInOurGl = true; }
            ~ReentrancyGuard() { tInOurGl = prev; }
        } guard;

        GlStateBackup state;
        state.save();

        if (!ensureGlInit(ctx)) {
            state.restore();
            return false;
        }
        if (wbBlurOnly) {
            applyBackgroundBlur(targetFbo, surfW, surfH, 1.0f, 0.72f);
            state.restore();
            return true;
        }
        if (!ensureFbo(surfW, surfH) || !ensureGunUploaded(*frame.asset)) {
            state.restore();
            return false;
        }

        const GunModelAsset& asset = *frame.asset;
        viewportW.store(surfW, std::memory_order_relaxed);
        viewportH.store(surfH, std::memory_order_relaxed);

        model::GunRenderState gunState = frame.gunState;
        gunState.ammoCount = frame.ammo;
        gunState.bulletInBarrel = frame.bulletInBarrel;
        gunState.additionalMagazine = model::additionalMagazineKeyed(frame.pose);

        const float aim = std::clamp(frame.aimProgress, 0.0f, 1.0f);
        const bool refitActive = frame.refitSnapshot.active();

        const animation::Pose* activePose = &frame.pose;
        animation::Pose inertiaPose;
        if (turnInertiaEnabled.load(std::memory_order_relaxed) && !refitActive) {
            const float damp = 1.0f - aim * 0.72f;
            if (std::fabs(frame.viewTurn.sx) > 1e-4f || std::fabs(frame.viewTurn.sy) > 1e-4f) {
                model::ViewTurnFrame scaledTurn{
                    frame.viewTurn.dx * damp,
                    frame.viewTurn.dy * damp,
                    frame.viewTurn.sx * damp,
                    frame.viewTurn.sy * damp,
                };
                inertiaPose = model::effectiveViewTurnPose(asset.geo, frame.pose, scaledTurn);
                activePose = &inertiaPose;
            }
        }

        auto visit = [&gunState](const model::Bone& bone, const model::Bone* parent) {
            return model::gunVisibility(bone, parent, gunState);
        };
        model::evaluateBoneFrame(asset.geo, asset.rigid, *activePose, visit, boneFrame);

        const double dt = (lastIdleTime >= 0.0f && frame.idleTime >= lastIdleTime)
            ? std::clamp(static_cast<double>(frame.idleTime - lastIdleTime), 0.0, 0.1)
            : 0.0;
        lastIdleTime = frame.idleTime;

        glm::mat4 activeAimView = asset.ironView;
        const uint64_t scopeKey = frame.attachments[0] ? frame.attachments[0]->assetKey : 0;
        if (scopeKey != lastScopeAttKey) {
            scopeViewSwitcher.reset();
            lastScopeAttKey = scopeKey;
        }
        if (frame.hasScopeAim) {
            activeAimView = scopeViewSwitcher.update(frame.scopeViewIndex, frame.scopeAimView, dt);
        }

        glm::mat4 placement = model::firstPersonAimTransform(asset.idleView, activeAimView, aim, asset.ads.path);

        const float refitOpenEase = refitActive ? model::refitview::easeOutCubic(frame.refitSnapshot.opening) : 0.0f;
        const bool useAuthorRefit = refitActive && asset.hasRefitWhole;
        if (useAuthorRefit) {
            auto viewFor = [&](int slot) -> const glm::mat4& {
                if (slot >= 0 && slot < 6) return asset.refitViews[static_cast<size_t>(slot)];
                return asset.refitWhole;
            };
            model::RefitPlacementInput rIn;
            rIn.idle = asset.idleView;
            rIn.aim = activeAimView;
            rIn.from = viewFor(frame.refitSnapshot.from);
            rIn.to = viewFor(frame.refitSnapshot.to);
            rIn.aimProgress = aim;
            rIn.path = asset.ads.path;
            rIn.opening = refitOpenEase;
            rIn.transition = model::refitview::easeOutCubic(frame.refitSnapshot.transition);
            placement = model::refitPlacement(placement, rIn);
        }

        const float constraintW = useAuthorRefit ? model::refitConstraintWeight(aim, refitOpenEase) : aim;
        placement = model::applyConstraint(
            placement,
            model::constraintTransform(asset.geo, *activePose),
            constraintW
        );

        const float t = frame.idleTime;
        const float swayScale = (1.0f - aim * 0.88f) * (1.0f - refitOpenEase);
        const float swayX = std::sin(t * 1.45f) * 0.0045f * swayScale;
        const float swayY = std::cos(t * 2.90f) * 0.0032f * swayScale;
        const float kick = std::clamp(frame.recoilKick, 0.0f, 1.0f);
        const float kickZ = kick * (0.045f * (1.0f - aim * 0.45f));
        const float kickY = kick * (0.008f * (1.0f - aim * 0.55f));
        const float kickPitch = kick * glm::radians(3.6f * (1.0f - aim * 0.55f));
        const float kickRoll = kick * std::sin(t * 37.0f) * glm::radians(0.8f * (1.0f - aim * 0.6f));
        const float crawlRoll = (frame.crawling && !refitActive) ? glm::radians(-6.5f * (1.0f - aim)) : 0.0f;

        glm::mat4 motion(1.0f);
        motion = glm::translate(motion, glm::vec3(swayX, swayY + kickY, kickZ));
        motion = glm::rotate(motion, kickPitch, glm::vec3(1.0f, 0.0f, 0.0f));
        motion = glm::rotate(motion, kickRoll + crawlRoll, glm::vec3(0.0f, 0.0f, 1.0f));

        if (frame.meleeProgress >= 0.0f && frame.meleeProgress <= 1.0f) {
            motion = proceduralMeleeTransform(frame.meleeProgress) * motion;
        }

        if (refitActive && !useAuthorRefit && aim < 0.05f) {
            const float refitW = refitOpenEase * (1.0f - (aim / 0.05f));
            const glm::vec3 pivot(0.0f, -0.05f, -0.45f);
            glm::mat4 refitM(1.0f);
            refitM = glm::translate(refitM, pivot + glm::vec3(0.0f, 0.02f, -0.04f) * refitW);
            refitM = glm::rotate(refitM, glm::radians((18.0f + std::sin(t * 0.7f) * 8.0f) * refitW), glm::vec3(0.0f, 1.0f, 0.0f));
            refitM = glm::rotate(refitM, glm::radians(-3.0f * refitW), glm::vec3(1.0f, 0.0f, 0.0f));
            refitM = glm::translate(refitM, -pivot);
            motion = refitM * motion;
        }

        glm::quat camRot{1.0f, 0.0f, 0.0f, 0.0f};
        if (!refitActive) {
            if (auto it = frame.pose.find("camera"); it != frame.pose.end() && it->second.rotation) {
                const glm::quat scaled = model::scaledCameraRotation(
                    model::cameraBoneRotation(*it->second.rotation),
                    aim,
                    std::max(1.0f, frame.activeZoom)
                );
                if (frame.worldCameraAnimActive) {
                    const glm::vec3 e = model::quaternionAngles(scaled);
                    camRot = glm::angleAxis(e.z, glm::vec3(0.0f, 0.0f, 1.0f));
                } else {
                    camRot = scaled;
                }
            }
        }

        glm::mat4 baseModelView = glm::mat4_cast(camRot) * motion * placement;

        const auto fovCurve = asset.ads.fov ? asset.ads.fov->model : std::nullopt;
        const float effectiveAimForFov = aim * (1.0f - refitOpenEase);
        const float targetZoomFov = std::clamp(frame.activeZoomModelFov, 10.0f, 110.0f);
        const float desiredFov = std::clamp(
            model::modelAimFov(asset.idleModelFov, targetZoomFov, effectiveAimForFov, fovCurve),
            12.0f, 110.0f
        );
        if (lastFovAssetKey != asset.assetKey || dt == 0.0) {
            aimFovDynamics.reset(desiredFov);
            lastFovAssetKey = asset.assetKey;
        }
        const float fov = std::clamp(
            pack::adsFovSmooth(fovCurve) ? aimFovDynamics.update(desiredFov, dt) : desiredFov,
            12.0f, 110.0f
        );

        const float aspect = static_cast<float>(surfW) / static_cast<float>(surfH);

        glm::mat4 proj = glm::perspective(glm::radians(fov), aspect, 0.006f, 128.0f);

        if (frame.thirdPerson) {

            const glm::mat4 hand = model::thirdPersonJavaHandMatrix(frame.thirdPersonHand);
            {
                static bool sLogged3pHand = false;
                if (!sLogged3pHand) {
                    sLogged3pHand = true;
                    const glm::mat4& raw = frame.thirdPersonHand;
                    __android_log_print(ANDROID_LOG_INFO, "TACZ",
                        "[3p-hand] rawTop t=(%.3f,%.3f,%.3f) geo=%s tpScale=%s",
                        raw[3][0], raw[3][1], raw[3][2],
                        asset.geo.identifier.c_str(),
                        asset.thirdPersonScale ? "vec3" : "none");
                }
            }
            if (asset.geo.find("thirdperson_hand") >= 0) {
                baseModelView = hand * model::thirdPersonPlacement(asset.geo, asset.thirdPersonScale);
            } else {
                baseModelView = hand;
            }
            proj = frame.thirdPersonProjection;
        }

        glm::mat4 muzzle{1.0f};
        muzzle[3] = glm::vec4(0.17f, -0.13f, -0.6f, 1.0f);
        const bool hasMuzzle = asset.muzzleBone >= 0 && static_cast<size_t>(asset.muzzleBone) < boneFrame.world.size();
        if (hasMuzzle) {
            muzzle = baseModelView * boneFrame.world[static_cast<size_t>(asset.muzzleBone)];
            muzzle = glm::translate(muzzle, glm::vec3(0.0f, 0.0f, -frame.muzzleFlashOffset / 16.0f));
        }
        if (!frame.thirdPerson && !refitActive && muzzleFn) {
            muzzleFn(frame.gunSessionEpoch, glm::vec3(muzzle[3]));
        }

        const bool flashVisible = frame.showMuzzleFlash && frame.muzzleAgeMs <= 55.0f && frame.muzzleFlashScaleMul > 0.01f;
        const float flashGlow = flashVisible
            ? std::clamp(1.0f - frame.muzzleAgeMs / 55.0f, 0.0f, 1.0f) * 0.75f * std::min(frame.muzzleFlashScaleMul, 1.2f)
            : 0.0f;

        {
            std::lock_guard slock(skinMutex);
            if (pendingPlayerSkinDirty && !pendingPlayerSkin.rgba.empty() &&
                pendingPlayerSkin.width > 0 && pendingPlayerSkin.height > 0) {
                if (playerSkinTex) {
                    glDeleteTextures(1, &playerSkinTex);
                    playerSkinTex = 0;
                }
                playerSkinTex = uploadRgbaTexture(
                    pendingPlayerSkin.rgba.data(),
                    pendingPlayerSkin.width,
                    pendingPlayerSkin.height,
                    false
                );
                pendingPlayerSkinDirty = false;
                if (playerSkinTex) {
                    hasPlayerSkin.store(true, std::memory_order_release);
                    __android_log_print(
                        ANDROID_LOG_INFO, kTag,
                        "Uploaded synced 1P player arm skin %dx%d (tex=%u)",
                        pendingPlayerSkin.width, pendingPlayerSkin.height, playerSkinTex
                    );
                }
            }
        }

        glDisable(GL_SCISSOR_TEST);
        const bool dynamicLight = dynamicLightingEnabled.load(std::memory_order_relaxed);
        if (!dynamicLight) {
            envLightValid = false;
            nextEnvLightSample = {};
        } else if (envLightFbo && envLightTex) {
            const auto now = std::chrono::steady_clock::now();
            if (now >= nextEnvLightSample || envLightSource != targetFbo) {
                envLightSource = targetFbo;
                nextEnvLightSample = now + std::chrono::milliseconds(125);
                envLightValid = sampleEnvironment(targetFbo, surfW, surfH);
            }
        }

        const auto& scopeAsset = frame.attachments[0];
        const int scopeLocator = asset.attachLocatorBones[0];
        const bool opticOnGun = scopeAsset && scopeLocator >= 0 &&
            static_cast<size_t>(scopeLocator) < boneFrame.world.size() &&
            boneFrame.parentVisible[static_cast<size_t>(scopeLocator)];
        int visionMode = 0;
        if (opticOnGun && scopeAsset->isScope && !scopeAsset->oculars.empty() &&
            fboHasStencil && scopeVisionProg && !refitActive && aim > 0.08f &&
            scopeThermalEnabled.load(std::memory_order_relaxed)) {
            constexpr std::array overrides{0, 3, 4, 5, 1, 2};
            const int modeOverride = thermalModeOverride.load(std::memory_order_relaxed);
            visionMode = modeOverride > 0 && modeOverride < static_cast<int>(overrides.size())
                ? overrides[modeOverride]
                : static_cast<int>(scopeAsset->scopeLens.visionMode);
        }
        const bool scopeBgValid = visionMode != 0 && captureScopeColor(targetFbo, surfW, surfH, scopeFullSize);
        const float dynLightStrength = (dynamicLight && envLightValid) ? 1.0f : 0.0f;
        const float minAmbientFloor = refitActive ? 0.62f : 0.13f;

        glBindFramebuffer(GL_FRAMEBUFFER, fbo);
        glViewport(0, 0, fboW, fboH);
        glDisable(GL_SCISSOR_TEST);
        glDisable(GL_STENCIL_TEST);
        glDisable(GL_CULL_FACE);
        glDisable(GL_POLYGON_OFFSET_FILL);
        glDisable(GL_SAMPLE_ALPHA_TO_COVERAGE);
        glDisable(GL_SAMPLE_COVERAGE);
        glDisable(GL_RASTERIZER_DISCARD);
        glFrontFace(GL_CCW);
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        glDepthMask(GL_TRUE);
        glStencilMask(0xFF);
        glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
        glClearDepthf(1.0f);
        glClearStencil(0);
        const GLbitfield clearBits = GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT |
                                     (fboHasStencil ? GL_STENCIL_BUFFER_BIT : 0u);
        if (gOrigGlClear) {
            gOrigGlClear(clearBits);
        } else {
            glClear(clearBits);
        }

        uint32_t draws = 0;
        uint32_t tris = 0;
        uint32_t drawnAtts = 0;
        uint32_t drawnShells = 0;

        struct PreparedOptic {
            bool valid = false;
            const AttachmentModelAsset* att = nullptr;
            glm::mat4 mountMv{1.0f};
            uint32_t scopeCutMask = 0;
            uint32_t sightMask = 0;
            bool scopeActive = false;
        };
        PreparedOptic optic;

        auto drawAttGroup = [&](const GpuGunMesh& mesh, const model::BoneFrame& bf,
                                const glm::mat4& mountMv, const GpuGroupRange& grp, float illumVal) {
            const glm::mat4 mv = mountMv * bf.world[static_cast<size_t>(grp.bone)];
            const glm::mat4 mvp = proj * mv;
            const glm::mat3 nmat = safeNormalMatrix(mv);
            glUniformMatrix4fv(uGunMvp, 1, GL_FALSE, glm::value_ptr(mvp));
            glUniformMatrix4fv(uGunMv, 1, GL_FALSE, glm::value_ptr(mv));
            glUniformMatrix3fv(uGunNormalMat, 1, GL_FALSE, glm::value_ptr(nmat));
            glUniform1f(uGunIllum, illumVal);
            glDrawElements(
                GL_TRIANGLES,
                grp.indexCount,
                GL_UNSIGNED_INT,
                reinterpret_cast<const void*>(grp.indexByteOffset)
            );
            draws++;
            tris += static_cast<uint32_t>(grp.indexCount / 3);
        };

        auto isSlotScopeOcular = [](const AttachmentModelAsset& att, const std::vector<model::scope::OcularEntry>& oculars, int slotIdx) {
            for (const auto& o : oculars) {
                if (o.slot == slotIdx) {

                    return att.isScope && (!att.isSight || o.isScopeOcular);
                }
            }
            return att.isScope && !att.isSight;
        };

        if (opticOnGun && ensureRigidMeshUploaded(activeAtts[0], scopeAsset->assetKey, scopeAsset->attachmentId,
                                                 scopeAsset->rigid, scopeAsset->texture)) {
            optic.valid = true;
            optic.att = scopeAsset.get();
            optic.mountMv = baseModelView * model::attachmentPlacement(
                boneFrame.world[static_cast<size_t>(scopeLocator)],
                optic.att->mountOffset
            );
            if (opticFrameAssetKey != optic.att->assetKey) {
                model::evaluateBoneFrame(optic.att->geo, optic.att->rigid, {}, attachmentEvalVisibility, opticFrame);
                opticFrameAssetKey = optic.att->assetKey;
            }
            optic.scopeActive = fboHasStencil && !refitActive && aim > 0.08f && optic.att->isScope;
        } else if (!scopeAsset && activeAtts[0].vao != 0) {
            activeAtts[0].destroy(true);
        }

        glUseProgram(gunProg);
        glActiveTexture(GL_TEXTURE0);
        glBindSampler(0, 0);
        glUniform1i(uGunTex, 0);
        glUniform1f(uGunFlashGlow, flashGlow);

        if (optic.valid && optic.scopeActive && !optic.att->oculars.empty()) {
            glEnable(GL_STENCIL_TEST);
            glDisable(GL_DEPTH_TEST);
            glDisable(GL_BLEND);
            glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
            glDepthMask(GL_FALSE);

            bool irisWritten = false;
            for (const auto& o : optic.att->oculars) {
                if (o.slot < 0 || o.slot >= 6) continue;
                const bool isScopeOc = optic.att->isScope && (!optic.att->isSight || o.isScopeOcular);
                if (!isScopeOc) continue;

                const GLuint bit = static_cast<GLuint>(1u << o.slot);

                bool useIris = false;
                if (lensProg && frame.aimProgress < 0.84f &&
                    o.bone >= 0 && static_cast<size_t>(o.bone) < opticFrame.world.size()) {
                    const glm::vec4 viewCenter = optic.mountMv * opticFrame.world[static_cast<size_t>(o.bone)] * glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
                    const glm::vec4 clipCenter = proj * viewCenter;
                    if (clipCenter.w > 1e-4f) {
                        const glm::vec2 uvCenter = glm::vec2(clipCenter.x, clipCenter.y) / clipCenter.w * 0.5f + 0.5f;
                        const float t = std::clamp((frame.aimProgress - 0.08f) / 0.76f, 0.0f, 1.0f);
                        const float smoothT = t * t * (3.0f - 2.0f * t);
                        const float radius = 0.015f + 0.75f * smoothT;

                        glStencilMask(0x80u);
                        if (irisWritten) glClear(GL_STENCIL_BUFFER_BIT);
                        glStencilFunc(GL_ALWAYS, 0x80, 0x80);
                        glStencilOp(GL_KEEP, GL_KEEP, GL_REPLACE);
                        glUseProgram(lensProg);
                        glBindVertexArray(blitVao);
                        glUniform4f(uLensColor, 0.0f, 0.0f, 0.0f, 1.0f);
                        glUniform2f(uLensCenter, uvCenter.x, uvCenter.y);
                        glUniform1f(uLensAspect, aspect);
                        glUniform1f(uLensRadius, radius);
                        glUniform2f(uLensVignette, 0.0f, 0.0f);
                        glDrawArrays(GL_TRIANGLES, 0, 6);
                        ++draws;
                        tris += 2;
                        irisWritten = true;
                        useIris = true;
                    }
                }

                glBindVertexArray(activeAtts[0].vao);
                glUseProgram(scopeMaskProg ? scopeMaskProg : gunProg);
                if (!scopeMaskProg) {
                    glBindTexture(GL_TEXTURE_2D, activeAtts[0].tex);
                    glUniform1f(uGunAlphaCut, 0.0f);
                    glUniform1f(uGunAlphaMul, 1.0f);
                }
                glStencilMask(bit);
                if (useIris) {
                    glStencilFunc(GL_EQUAL, static_cast<GLint>(0x80u | bit), 0x80u);
                } else {
                    glStencilFunc(GL_ALWAYS, static_cast<GLint>(bit), 0xFF);
                }
                glStencilOp(GL_KEEP, GL_KEEP, GL_REPLACE);

                bool wroteAny = false;
                for (const auto& grp : activeAtts[0].groups) {
                    if (!model::drawableRigidBone(opticFrame, grp.bone)) continue;
                    if (model::scope::part(optic.att->geo, grp.bone) != model::scope::Part::Ocular) continue;
                    const auto gSlot = model::scope::ocularSlot(optic.att->geo, optic.att->oculars, grp.bone);
                    if (gSlot.value_or(0) != o.slot) continue;
                    if (scopeMaskProg) {
                        const glm::mat4 mvp = proj * optic.mountMv * opticFrame.world[static_cast<size_t>(grp.bone)];
                        glUniformMatrix4fv(uScopeMaskMvp, 1, GL_FALSE, glm::value_ptr(mvp));
                        glDrawElements(GL_TRIANGLES, grp.indexCount, GL_UNSIGNED_INT,
                                       reinterpret_cast<const void*>(grp.indexByteOffset));
                        ++draws;
                        tris += static_cast<uint32_t>(grp.indexCount / 3);
                    } else {
                        drawAttGroup(activeAtts[0], opticFrame, optic.mountMv, grp, 1.0f);
                    }
                    wroteAny = true;
                }
                if (wroteAny) {
                    optic.scopeCutMask |= bit;
                }
            }

            glUseProgram(gunProg);
            glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
            glDepthMask(GL_TRUE);
            glStencilMask(0x00);
        }

        if (optic.scopeCutMask != 0u) {
            glEnable(GL_STENCIL_TEST);
            glStencilFunc(GL_EQUAL, 0, optic.scopeCutMask);
            glStencilOp(GL_KEEP, GL_KEEP, GL_KEEP);
            glStencilMask(0x00);
        } else {
            glDisable(GL_STENCIL_TEST);
        }

        glEnable(GL_DEPTH_TEST);
        glDepthFunc(GL_LEQUAL);
        glDisable(GL_BLEND);

        glUseProgram(gunProg);
        glBindTexture(GL_TEXTURE_2D, activeGun.tex);
        glUniform1f(uGunAlphaCut, asset.enableTransparency ? 0.90f : 0.10f);
        glUniform1f(uGunAlphaMul, 1.0f);
        glUniform1f(uGunFlashGlow, flashGlow);
        if (uGunEnvLightTex >= 0 && envLightTex) {
            glActiveTexture(GL_TEXTURE1);
            glBindSampler(1, 0);
            glBindTexture(GL_TEXTURE_2D, envLightTex);
            glUniform1i(uGunEnvLightTex, 1);
            glActiveTexture(GL_TEXTURE0);
        }
        if (uGunDynamicLight >= 0) glUniform1f(uGunDynamicLight, dynLightStrength);
        if (uGunMinAmbient >= 0) glUniform1f(uGunMinAmbient, minAmbientFloor);

        glBindVertexArray(activeGun.vao);
        auto drawGunGroups = [&](bool translucentPass) {
            for (const auto& grp : activeGun.groups) {
                if (!model::drawableRigidBone(boneFrame, grp.bone)) continue;
                const glm::mat4 mv = baseModelView * boneFrame.world[static_cast<size_t>(grp.bone)];
                const glm::mat4 mvp = proj * mv;
                const glm::mat3 nmat = safeNormalMatrix(mv);
                glUniformMatrix4fv(uGunMvp, 1, GL_FALSE, glm::value_ptr(mvp));
                glUniformMatrix4fv(uGunMv, 1, GL_FALSE, glm::value_ptr(mv));
                glUniformMatrix3fv(uGunNormalMat, 1, GL_FALSE, glm::value_ptr(nmat));
                glUniform1f(uGunIllum, grp.illuminated ? 1.0f : 0.0f);
                glDrawElements(
                    GL_TRIANGLES,
                    grp.indexCount,
                    GL_UNSIGNED_INT,
                    reinterpret_cast<const void*>(grp.indexByteOffset)
                );
                draws++;
                tris += static_cast<uint32_t>(grp.indexCount / 3);
            }
            (void)translucentPass;
        };

        drawGunGroups(false);

        struct PendingLaser {
            glm::mat4 mv;
            gun::laser::Config cfg;
        };
        std::vector<PendingLaser> pendingLasers;
        const bool wantLaser = laserEnabled.load(std::memory_order_relaxed) && !frame.reloading && !refitActive;
        if (wantLaser && asset.gunLaserBone >= 0 &&
            static_cast<size_t>(asset.gunLaserBone) < boneFrame.world.size() &&
            boneFrame.parentVisible[static_cast<size_t>(asset.gunLaserBone)]) {
            pendingLasers.push_back({
                baseModelView * boneFrame.world[static_cast<size_t>(asset.gunLaserBone)],
                asset.gunLaserConfig.value_or(gun::laser::Config{})
            });
        }

        if (optic.valid) {
            glBindTexture(GL_TEXTURE_2D, activeAtts[0].tex);
            glBindVertexArray(activeAtts[0].vao);
            glUniform1f(uGunAlphaMul, 1.0f);
            for (const auto& grp : activeAtts[0].groups) {
                if (!model::drawableRigidBone(opticFrame, grp.bone)) continue;
                const auto partKind = model::scope::part(optic.att->geo, grp.bone);
                if (partKind == model::scope::Part::Hidden ||
                    partKind == model::scope::Part::Division ||
                    partKind == model::scope::Part::Ring) {
                    continue;
                }
                if (partKind == model::scope::Part::Ocular) {
                    const int oSlot = model::scope::ocularSlot(optic.att->geo, optic.att->oculars, grp.bone).value_or(0);
                    if (!isSlotScopeOcular(*optic.att, optic.att->oculars, oSlot)) {
                        continue;
                    }

                    if (optic.scopeActive && frame.aimProgress >= 0.84f &&
                        oSlot >= 0 && oSlot < 6 &&
                        (optic.scopeCutMask & static_cast<uint32_t>(1u << oSlot)) != 0u) {
                        continue;
                    }
                    glUniform1f(uGunAlphaCut, 0.05f);
                } else {
                    glUniform1f(uGunAlphaCut, 0.12f);
                }
                const bool illum = grp.illuminated || model::scope::isIlluminatedBone(optic.att->geo, grp.bone);
                drawAttGroup(activeAtts[0], opticFrame, optic.mountMv, grp, illum ? 1.0f : 0.0f);
            }
            glUniform1f(uGunAlphaCut, 0.12f);
            drawnAtts++;

            if (wantLaser && !optic.att->laserBones.empty()) {
                const auto cfg = optic.att->laserConfig.value_or(gun::laser::Config{});
                for (int lb : optic.att->laserBones) {
                    if (lb >= 0 && static_cast<size_t>(lb) < opticFrame.world.size()) {
                        pendingLasers.push_back({optic.mountMv * opticFrame.world[static_cast<size_t>(lb)], cfg});
                    }
                }
            }
        }

        for (size_t slot = 1; slot < 6; ++slot) {
            const auto& attPtr = frame.attachments[slot];
            if (!attPtr) {
                if (activeAtts[slot].vao != 0) activeAtts[slot].destroy(true);
                continue;
            }
            const int locBone = asset.attachLocatorBones[slot];
            if (locBone < 0 || static_cast<size_t>(locBone) >= boneFrame.world.size()) continue;
            if (!boneFrame.parentVisible[static_cast<size_t>(locBone)]) continue;

            const AttachmentModelAsset& att = *attPtr;
            if (!ensureRigidMeshUploaded(activeAtts[slot], att.assetKey, att.attachmentId, att.rigid, att.texture)) {
                continue;
            }

            model::evaluateBoneFrame(att.geo, att.rigid, {}, attachmentEvalVisibility, attFrame);
            const glm::mat4 mountMv = baseModelView * model::attachmentPlacement(
                boneFrame.world[static_cast<size_t>(locBone)],
                att.mountOffset
            );

            glBindTexture(GL_TEXTURE_2D, activeAtts[slot].tex);
            glBindVertexArray(activeAtts[slot].vao);
            glUniform1f(uGunAlphaCut, 0.12f);
            glUniform1f(uGunAlphaMul, 1.0f);
            for (const auto& grp : activeAtts[slot].groups) {
                if (!model::drawableRigidBone(attFrame, grp.bone)) continue;
                const auto pk = model::scope::part(att.geo, grp.bone);
                if (pk == model::scope::Part::Hidden || pk == model::scope::Part::Ocular || pk == model::scope::Part::Division) {
                    continue;
                }
                const bool illum = grp.illuminated || model::scope::isIlluminatedBone(att.geo, grp.bone);
                drawAttGroup(activeAtts[slot], attFrame, mountMv, grp, illum ? 1.0f : 0.0f);
            }
            drawnAtts++;

            if (wantLaser && !att.laserBones.empty()) {
                const auto cfg = att.laserConfig.value_or(gun::laser::Config{});
                for (int lb : att.laserBones) {
                    if (lb >= 0 && static_cast<size_t>(lb) < attFrame.world.size()) {
                        pendingLasers.push_back({mountMv * attFrame.world[static_cast<size_t>(lb)], cfg});
                    }
                }
            }
        }

        if (optic.valid) {
            if (optic.scopeCutMask != 0u) glDisable(GL_STENCIL_TEST);
            glBindTexture(GL_TEXTURE_2D, activeAtts[0].tex);
            glBindVertexArray(activeAtts[0].vao);
            glUniform1f(uGunAlphaCut, 0.12f);
            glUniform1f(uGunAlphaMul, 1.0f);
            for (const auto& grp : activeAtts[0].groups) {
                if (!model::drawableRigidBone(opticFrame, grp.bone)) continue;
                if (model::scope::part(optic.att->geo, grp.bone) != model::scope::Part::Ring) continue;
                const bool illum = grp.illuminated || model::scope::isIlluminatedBone(optic.att->geo, grp.bone);
                drawAttGroup(activeAtts[0], opticFrame, optic.mountMv, grp, illum ? 1.0f : 0.0f);
            }
            if (optic.scopeCutMask != 0u) {
                glEnable(GL_STENCIL_TEST);
                glStencilFunc(GL_EQUAL, 0, optic.scopeCutMask);
                glStencilOp(GL_KEEP, GL_KEEP, GL_KEEP);
                glStencilMask(0x00);
            }
        }

        const GLuint activeArmTex = (syncArmSkinEnabled.load(std::memory_order_relaxed) && playerSkinTex)
            ? playerSkinTex : armTex;
        if (!frame.thirdPerson && armsEnabled.load(std::memory_order_relaxed) && activeArmTex && frame.refitSnapshot.opening <= 0.01f) {
            glBindTexture(GL_TEXTURE_2D, activeArmTex);
            glUniform1f(uGunAlphaCut, 0.10f);
            glUniform1f(uGunIllum, 0.0f);
            for (int s = 0; s < 2; ++s) {
                if (asset.armPaths[s].empty() || armIndexCount[s] <= 0) continue;
                auto armLocal = model::playerArmTransformFromFrame(asset.geo, asset.armPaths[s], boneFrame);
                if (!armLocal) continue;
                const glm::mat4 mv = baseModelView * (*armLocal);
                const glm::mat4 mvp = proj * mv;
                const glm::mat3 nmat = safeNormalMatrix(mv);
                glBindVertexArray(armVao[s]);
                glUniformMatrix4fv(uGunMvp, 1, GL_FALSE, glm::value_ptr(mvp));
                glUniformMatrix4fv(uGunMv, 1, GL_FALSE, glm::value_ptr(mv));
                glUniformMatrix3fv(uGunNormalMat, 1, GL_FALSE, glm::value_ptr(nmat));
                glDrawElements(GL_TRIANGLES, armIndexCount[s], GL_UNSIGNED_SHORT, nullptr);
                draws++;
                tris += static_cast<uint32_t>(armIndexCount[s] / 3);
            }
        }

        shellQueue.begin({1u, frame.gunSessionEpoch, 1u, 0});
        if (shellsEnabled.load(std::memory_order_relaxed) &&
            asset.shellAsset && asset.shellSettings && model::shell::valid(*asset.shellSettings) &&
            !asset.shellWindows.empty()) {
            const auto& settings = *asset.shellSettings;
            shellQueue.expire(settings, frame.nowMs);
            for (const auto& req : frame.newShells) {
                if (req.window >= 0 && static_cast<size_t>(req.window) < asset.shellWindows.size()) {
                    shellQueue.enqueue(req, true);
                    size_t count = 0;
                    for (const auto& entry : shellQueue.entries) count += entry.second.size();
                    while (count > 16) {
                        auto oldest = shellQueue.entries.end();
                        for (auto it = shellQueue.entries.begin(); it != shellQueue.entries.end(); ++it) {
                            if (!it->second.empty() && (oldest == shellQueue.entries.end() ||
                                it->second.front().request.at < oldest->second.front().request.at)) oldest = it;
                        }
                        if (oldest == shellQueue.entries.end()) break;
                        oldest->second.pop_front(); --count;
                    }
                }
            }
            if (!shellQueue.entries.empty() &&
                ensureRigidMeshUploaded(activeShell, asset.shellAsset->assetKey, asset.shellAsset->modelId,
                                        asset.shellAsset->rigid, asset.shellAsset->texture)) {

                for (const auto& [winIdx, _] : shellQueue.entries) {
                    if (winIdx < 0 || static_cast<size_t>(winIdx) >= asset.shellWindows.size()) continue;
                    const int sb = asset.shellWindows[static_cast<size_t>(winIdx)];
                    if (sb >= 0 && static_cast<size_t>(sb) < boneFrame.world.size()) {
                        shellQueue.capture(winIdx, baseModelView * boneFrame.world[static_cast<size_t>(sb)]);
                    }
                }
                model::evaluateBoneFrame(
                    asset.shellAsset->geo, asset.shellAsset->rigid, {},
                    [](const model::Bone&, const model::Bone*) { return model::Visit::Draw; },
                    shellFrame
                );
                glBindTexture(GL_TEXTURE_2D, activeShell.tex);
                glBindVertexArray(activeShell.vao);
                glUniform1f(uGunAlphaCut, 0.10f);
                glUniform1f(uGunAlphaMul, 1.0f);
                glUniform1f(uGunIllum, 0.0f);
                for (const auto& [winIdx, queue] : shellQueue.entries) {
                    (void)winIdx;
                    for (const auto& item : queue) {
                        if (!item.captured) continue;
                        const glm::mat4 shellMv = (*item.captured) *
                            model::shell::motion(settings, item.request, frame.nowMs);
                        for (const auto& grp : activeShell.groups) {
                            if (!model::drawableRigidBone(shellFrame, grp.bone)) continue;
                            const glm::mat4 mv = shellMv * shellFrame.world[static_cast<size_t>(grp.bone)];
                            const glm::mat4 mvp = proj * mv;
                            const glm::mat3 nmat = safeNormalMatrix(mv);
                            glUniformMatrix4fv(uGunMvp, 1, GL_FALSE, glm::value_ptr(mvp));
                            glUniformMatrix4fv(uGunMv, 1, GL_FALSE, glm::value_ptr(mv));
                            glUniformMatrix3fv(uGunNormalMat, 1, GL_FALSE, glm::value_ptr(nmat));
                            glDrawElements(
                                GL_TRIANGLES,
                                grp.indexCount,
                                GL_UNSIGNED_INT,
                                reinterpret_cast<const void*>(grp.indexByteOffset)
                            );
                            draws++;
                            tris += static_cast<uint32_t>(grp.indexCount / 3);
                        }
                        drawnShells++;
                    }
                }
            }
        } else {
            shellQueue.clear();
        }

        if (asset.enableTransparency) {
            glBindTexture(GL_TEXTURE_2D, activeGun.tex);
            glBindVertexArray(activeGun.vao);
            glEnable(GL_BLEND);
            glBlendFuncSeparate(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
            glDepthMask(GL_FALSE);
            glUniform1f(uGunAlphaCut, 0.04f);
            glUniform1f(uGunAlphaMul, 0.85f);
            drawGunGroups(true);
            glDepthMask(GL_TRUE);
        }

        if (!pendingLasers.empty() && laserProg && laserVao && laserIndexCount > 0) {
            glUseProgram(laserProg);
            glBindVertexArray(laserVao);
            glEnable(GL_BLEND);
            glBlendFuncSeparate(GL_ONE, GL_ONE, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
            glDepthMask(GL_FALSE);
            for (const auto& l : pendingLasers) {
                const auto dims = model::laser::firstPersonDimensions(l.cfg);
                if (!dims) continue;
                const float w = std::clamp(dims->width, 0.002f, 0.03f);
                const float len = std::clamp(dims->length, 0.5f, 28.0f);
                const glm::mat4 lMv = glm::scale(l.mv, glm::vec3(w, w, len));
                const glm::mat4 lMvp = proj * lMv;
                const int overrideRgb = laserColorOverride.load(std::memory_order_relaxed);
                const glm::vec3 col = model::laser::normalizedRgb(
                    overrideRgb >= 0 ? (overrideRgb & 0xFFFFFF) : l.cfg.defaultColor
                );
                glUniformMatrix4fv(uLaserMvp, 1, GL_FALSE, glm::value_ptr(lMvp));
                glUniform3f(uLaserColor, col.r, col.g, col.b);
                glUniform1f(uLaserStrength, 0.85f);
                glDrawElements(GL_TRIANGLES, laserIndexCount, GL_UNSIGNED_SHORT, nullptr);
                draws++;
                tris += static_cast<uint32_t>(laserIndexCount / 3);
            }
            glDepthMask(GL_TRUE);
        }

        {
            if (frame.thirdPerson || tracerEpoch != frame.gunSessionEpoch) {
                activeTracers.clear();
                tracerEpoch = frame.gunSessionEpoch;
            }
            if (!frame.newTracers.empty() || !activeTracers.empty()) {
                const float pitch = glm::radians(frame.cameraPitch), yaw = glm::radians(frame.cameraYaw);
                const glm::vec3 right{-std::cos(yaw), 0.f, -std::sin(yaw)};
                const glm::vec3 up{-std::sin(yaw)*std::sin(pitch), std::cos(pitch), std::cos(yaw)*std::sin(pitch)};
                const glm::mat3 cameraToWorld{right, up, glm::cross(right, up)};
                const auto worldToCamera = glm::transpose(cameraToWorld);
                const float worldFov = std::clamp(frame.worldFov, 6.f, 140.f);
                const glm::mat4 tracerProj = glm::perspective(glm::radians(worldFov), aspect, 0.006f, 32768.f);
                for (const auto& req : frame.newTracers) {
                    if (activeTracers.size() >= 48) activeTracers.erase(activeTracers.begin());
                    ActiveTracer tr;
                    static_cast<RenderFrame3D::TracerRequest&>(tr) = req;
                    tr.muzzleOffset = cameraToWorld * gun::tracer::viewOffset(glm::vec3(muzzle[3]), fov, worldFov);
                    activeTracers.push_back(tr);
                }
                std::erase_if(activeTracers, [&](const ActiveTracer& tr) {
                    return frame.nowMs - tr.startMs >= tr.lifeTicks * 50;
                });
                if (!activeTracers.empty() && laserProg && laserVao && laserIndexCount > 0) {
                    glUseProgram(laserProg);
                    glBindVertexArray(laserVao);
                    glEnable(GL_BLEND);
                    glBlendFuncSeparate(GL_ONE, GL_ONE, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
                    glDepthMask(GL_FALSE);
                    for (auto& tr : activeTracers) {
                        const float age = std::max(0.f, static_cast<float>(frame.nowMs - tr.startMs) * 0.02f);
                        tr.advance(static_cast<int>(age));
                        const auto head = tr.sample(age);
                        const float distance = glm::length(head);
                        const float speed = glm::length(tr.velocity);
                        const auto b = gun::tracer::beam(tr.tick, distance, speed, true, tr.size);
                        if (!b.visible || speed < 0.0001f) continue;
                        const auto tail = tr.sample(std::max(0.f, age - static_cast<float>(b.length) / speed));
                        const auto viewPoint = [&](glm::vec3 point) {
                            const float weight = static_cast<float>(gun::tracer::offsetReducer(glm::length(point)));
                            return worldToCamera * ((tr.origin - frame.cameraPosition) + point + tr.muzzleOffset * weight);
                        };
                        const auto headPos = viewPoint(head);
                        const auto tailPos = viewPoint(tail);
                        if (headPos.z >= -0.01f || tailPos.z >= -0.01f) continue;

                        const glm::vec3 seg = tailPos - headPos;
                        const float segLen = glm::length(seg);
                        if (segLen < 0.05f) continue;

                        const glm::vec3 back = seg / segLen;
                        const glm::vec3 fwd = -back;
                        const glm::vec3 upRef = (std::fabs(fwd.y) > 0.95f) ? glm::vec3(1.0f, 0.0f, 0.0f) : glm::vec3(0.0f, 1.0f, 0.0f);
                        const glm::vec3 right = glm::normalize(glm::cross(upRef, fwd));
                        const glm::vec3 up = glm::cross(fwd, right);

                        glm::mat4 orient(1.0f);
                        orient[0] = glm::vec4(right, 0.0f);
                        orient[1] = glm::vec4(up, 0.0f);
                        orient[2] = glm::vec4(fwd, 0.0f);
                        orient[3] = glm::vec4(headPos, 1.0f);

                        const float lifeFade = std::clamp((tr.lifeTicks - age) * 0.5f, 0.f, 1.f);
                        const float distFade = std::clamp((distance - 0.65f) / 2.2f, 0.25f, 1.0f);
                        const float alpha = lifeFade * distFade;
                        const float baseW = std::clamp(static_cast<float>(b.width) * 1.45f, 0.009f, 0.32f);

                        {
                            const glm::mat4 tMvp = tracerProj * glm::scale(orient, glm::vec3(baseW * 2.1f, baseW * 2.1f, segLen));
                            glUniformMatrix4fv(uLaserMvp, 1, GL_FALSE, glm::value_ptr(tMvp));
                            glUniform3f(uLaserColor, tr.color.r, tr.color.g, tr.color.b);
                            glUniform1f(uLaserStrength, 0.72f * alpha);
                            glDrawElements(GL_TRIANGLES, laserIndexCount, GL_UNSIGNED_SHORT, nullptr);
                            draws++;
                            tris += static_cast<uint32_t>(laserIndexCount / 3);
                        }

                        {
                            const glm::vec3 coreCol = glm::mix(tr.color, glm::vec3(1.0f, 0.98f, 0.92f), 0.55f);
                            const glm::mat4 cMvp = tracerProj * glm::scale(orient, glm::vec3(baseW * 0.68f, baseW * 0.68f, segLen * 0.92f));
                            glUniformMatrix4fv(uLaserMvp, 1, GL_FALSE, glm::value_ptr(cMvp));
                            glUniform3f(uLaserColor, coreCol.r, coreCol.g, coreCol.b);
                            glUniform1f(uLaserStrength, 1.15f * alpha);
                            glDrawElements(GL_TRIANGLES, laserIndexCount, GL_UNSIGNED_SHORT, nullptr);
                            draws++;
                            tris += static_cast<uint32_t>(laserIndexCount / 3);
                        }
                    }
                    glDepthMask(GL_TRUE);
                }
            }
        }

        if (flashVisible &&
            asset.muzzleBone >= 0 && static_cast<size_t>(asset.muzzleBone) < boneFrame.world.size()) {
            const float fScale = std::max(
                0.10f,
                model::muzzle::scale(asset.muzzleScale, frame.muzzleAgeMs) * frame.muzzleFlashScaleMul
            );
            const float intensity = std::clamp(1.0f - (frame.muzzleAgeMs / 55.0f) * 0.65f, 0.0f, 1.0f);
            const glm::vec3 muzzlePos(muzzle[3]);
            glm::mat4 fMv(1.0f);
            fMv = glm::translate(fMv, muzzlePos);
            fMv = glm::rotate(fMv, glm::radians(frame.muzzleRotationDeg), glm::vec3(0.0f, 0.0f, 1.0f));
            fMv = glm::scale(fMv, glm::vec3(fScale, fScale, 1.0f));
            const glm::mat4 fMvp = proj * fMv;

            glUseProgram(flashProg);
            glBindVertexArray(flashVao);
            glBindTexture(GL_TEXTURE_2D, activeGun.flashTex ? activeGun.flashTex : defaultFlashTex);
            glUniform1i(uFlashTex, 0);
            glUniformMatrix4fv(uFlashMvp, 1, GL_FALSE, glm::value_ptr(fMvp));
            glUniform1f(uFlashIntensity, intensity);
            glEnable(GL_BLEND);
            glBlendFuncSeparate(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
            glDepthMask(GL_FALSE);
            glDrawArrays(GL_TRIANGLES, 0, 6);
            draws++;
            tris += 2;
        }

        if (optic.valid && fboHasStencil && !optic.att->oculars.empty()) {

            glUseProgram(gunProg);
            glActiveTexture(GL_TEXTURE0);
            glBindSampler(0, 0);
            glBindTexture(GL_TEXTURE_2D, activeAtts[0].tex);
            glBindVertexArray(activeAtts[0].vao);
            glUniform1i(uGunTex, 0);
            glUniform1f(uGunAlphaCut, 0.0f);
            glUniform1f(uGunAlphaMul, 1.0f);
            glEnable(GL_DEPTH_TEST);
            glDepthFunc(GL_LEQUAL);
            glDepthMask(GL_FALSE);
            glDisable(GL_BLEND);
            glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
            glEnable(GL_STENCIL_TEST);

            for (const auto& o : optic.att->oculars) {
                if (o.slot < 0 || o.slot >= 6) continue;
                const bool isScopeOc = optic.att->isScope && (!optic.att->isSight || o.isScopeOcular);
                if (isScopeOc) continue;

                const GLuint bit = static_cast<GLuint>(1u << o.slot);
                glStencilMask(bit);
                glStencilFunc(GL_ALWAYS, static_cast<GLint>(bit), 0xFF);
                glStencilOp(GL_KEEP, GL_KEEP, GL_REPLACE);

                bool wroteAny = false;
                for (const auto& grp : activeAtts[0].groups) {
                    if (!model::drawableRigidBone(opticFrame, grp.bone)) continue;
                    if (model::scope::part(optic.att->geo, grp.bone) != model::scope::Part::Ocular) continue;
                    const auto gSlot = model::scope::ocularSlot(optic.att->geo, optic.att->oculars, grp.bone);
                    if (gSlot.value_or(0) != o.slot) continue;
                    drawAttGroup(activeAtts[0], opticFrame, optic.mountMv, grp, 1.0f);
                    wroteAny = true;
                }
                if (wroteAny) {
                    optic.sightMask |= bit;
                }
            }
            glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
            glStencilMask(0x00);

            if (optic.scopeCutMask != 0u) {
                const auto& lcfg = optic.att->scopeLens;
                const bool edgeEffects = expScopeLensEnabled.load(std::memory_order_relaxed);
                const float vignetteWidth = std::clamp(lcfg.vignetteWidth, 0.16f, 0.65f);
                if (scopeBgValid) {
                    const float gain = std::max(lcfg.visionGain, 3.0f);
                    const float noise = std::clamp(lcfg.visionNoise, 0.02f, 0.14f);
                    glDisable(GL_DEPTH_TEST);
                    glDepthMask(GL_FALSE);

                    glDisable(GL_BLEND);
                    glStencilFunc(GL_NOTEQUAL, 0, optic.scopeCutMask);
                    glStencilOp(GL_KEEP, GL_KEEP, GL_KEEP);

                    glUseProgram(scopeVisionProg);
                    glBindVertexArray(blitVao);
                    glActiveTexture(GL_TEXTURE0);
                    glBindSampler(0, 0);
                    glBindTexture(GL_TEXTURE_2D, scopeBgTex);
                    glUniform1i(uSvSceneTex, 0);
                    glUniform1i(uSvMode, visionMode);
                    glUniform1f(uSvGain, gain);
                    glUniform1f(uSvNoise, noise);
                    glUniform1f(uSvTime, frame.idleTime);
                    glUniform1f(uSvAspect, aspect);
                    glUniform2f(uSvTexel, 1.0f / std::max(1.0f, static_cast<float>(scopeBgW)),
                                          1.0f / std::max(1.0f, static_cast<float>(scopeBgH)));
                    glUniform2f(uSvVignette, std::max(lcfg.vignetteStrength, 0.72f), vignetteWidth);
                    const bool thermal = visionMode >= 3 && visionMode <= 5;
                    float heatBlobs[24 * 4];
                    const int nHeat = thermal ? copyHeatBlobs(heatBlobs, 24) : 0;
                    glUniform1i(uSvHeatCount, nHeat);
                    glUniform1f(uSvTanHalf, std::tan(glm::radians(frame.worldFov) * 0.5f));
                    if (nHeat > 0) glUniform4fv(uSvHeat[0], nHeat, heatBlobs);
                    gThermalViewActive.store(thermal, std::memory_order_relaxed);
                    glDrawArrays(GL_TRIANGLES, 0, 6);
                    draws++;
                    tris += 2;
                } else if (lensProg) {
                    glDisable(GL_DEPTH_TEST);
                    glDepthMask(GL_FALSE);
                    glEnable(GL_BLEND);
                    glBlendEquationSeparate(GL_FUNC_ADD, GL_FUNC_ADD);
                    glBlendFuncSeparate(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
                    glUseProgram(lensProg);
                    glBindVertexArray(blitVao);
                    glUniform2f(uLensCenter, 0.5f, 0.5f);
                    glUniform1f(uLensAspect, aspect);
                    glUniform1f(uLensRadius, -1.0f);
                    const float vignette = edgeEffects ? lcfg.vignetteStrength * 0.55f : 0.0f;
                    glUniform2f(uLensVignette, vignette, vignetteWidth);
                    const float tr = static_cast<float>((lcfg.tintRgb >> 16) & 0xFFu) / 255.0f;
                    const float tg = static_cast<float>((lcfg.tintRgb >> 8) & 0xFFu) / 255.0f;
                    const float tb = static_cast<float>(lcfg.tintRgb & 0xFFu) / 255.0f;
                    const float ta = std::clamp(lcfg.tintStrength * 0.35f, 0.0f, 0.14f);
                    if (ta > 0.005f || vignette > 0.005f) {
                        glStencilFunc(GL_NOTEQUAL, 0, optic.scopeCutMask);
                        glStencilOp(GL_KEEP, GL_KEEP, GL_KEEP);
                        glUniform4f(uLensColor, tr, tg, tb, ta);
                        glDrawArrays(GL_TRIANGLES, 0, 6);
                        draws++;
                        tris += 2;
                    }
                }
            }
            if (lensProg && optic.sightMask != 0u) {
                glDisable(GL_DEPTH_TEST);
                glDepthMask(GL_FALSE);
                glEnable(GL_BLEND);
                glBlendEquationSeparate(GL_FUNC_ADD, GL_FUNC_ADD);
                glBlendFuncSeparate(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
                glUseProgram(lensProg);
                glBindVertexArray(blitVao);
                glUniform2f(uLensCenter, 0.5f, 0.5f);
                glUniform1f(uLensAspect, aspect);
                glUniform1f(uLensRadius, -1.0f);
                glUniform2f(uLensVignette, 0.0f, 0.0f);
                glStencilFunc(GL_NOTEQUAL, 0, optic.sightMask);
                glStencilOp(GL_KEEP, GL_KEEP, GL_KEEP);
                glUniform4f(uLensColor, 0.45f, 0.68f, 0.88f, 0.045f);
                glDrawArrays(GL_TRIANGLES, 0, 6);
                draws++;
                tris += 2;
            }

            const uint32_t anyOpticMask = optic.scopeCutMask | optic.sightMask;
            if (anyOpticMask != 0u) {
                glUseProgram(gunProg);
                glActiveTexture(GL_TEXTURE0);
                glBindSampler(0, 0);
                glBindTexture(GL_TEXTURE_2D, activeAtts[0].tex);
                glBindVertexArray(activeAtts[0].vao);
                glUniform1i(uGunTex, 0);
                glUniform1f(uGunAlphaCut, 0.02f);
                glUniform1f(uGunAlphaMul, 1.0f);
                glUniform1f(uGunFlashGlow, 0.0f);
                glUniform1f(uGunDynamicLight, 0.0f);
                glDisable(GL_DEPTH_TEST);
                glDepthMask(GL_FALSE);
                glEnable(GL_BLEND);
                glBlendEquationSeparate(GL_FUNC_ADD, GL_FUNC_ADD);
                glBlendFuncSeparate(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
                glEnable(GL_STENCIL_TEST);
                glStencilOp(GL_KEEP, GL_KEEP, GL_KEEP);
                glStencilMask(0x00);

                for (int sub = 0; sub < 2; ++sub) {
                    const bool wantIllum = (sub == 1);
                    for (const auto& grp : activeAtts[0].groups) {
                        if (!model::drawableRigidBone(opticFrame, grp.bone)) continue;
                        if (model::scope::part(optic.att->geo, grp.bone) != model::scope::Part::Division) continue;
                        const auto dSlotOpt = model::scope::divisionSlot(optic.att->geo, grp.bone);
                        int slotIdx = optic.att->oculars.front().slot;
                        if (dSlotOpt) {
                            const int wantOrder = *dSlotOpt + 1;
                            bool matched = false;
                            for (const auto& oe : optic.att->oculars) {
                                if (oe.order == wantOrder) { slotIdx = oe.slot; matched = true; break; }
                            }
                            if (!matched && *dSlotOpt >= 0 && *dSlotOpt < static_cast<int>(optic.att->oculars.size())) {
                                slotIdx = optic.att->oculars[static_cast<size_t>(*dSlotOpt)].slot;
                            }
                        }
                        if (slotIdx < 0 || slotIdx >= 6) continue;
                        const GLuint bit = static_cast<GLuint>(1u << slotIdx);
                        if ((anyOpticMask & bit) == 0u) continue;

                        const bool isScopeDiv = isSlotScopeOcular(*optic.att, optic.att->oculars, slotIdx);
                        if (isScopeDiv && !optic.scopeActive) continue;

                        const bool grpIllum = grp.illuminated ||
                            model::scope::isIlluminatedBone(optic.att->geo, grp.bone) ||
                            !isScopeDiv;
                        if (grpIllum != wantIllum) continue;

                        glStencilFunc(GL_NOTEQUAL, 0, bit);
                        drawAttGroup(activeAtts[0], opticFrame, optic.mountMv, grp, wantIllum ? 1.0f : 2.0f);
                    }
                }
            }
        }

        glDisable(GL_STENCIL_TEST);
        glStencilMask(0xFF);

        if (frame.bgBlurEnabled && refitOpenEase > 0.01f) {
            applyBackgroundBlur(targetFbo, surfW, surfH, refitOpenEase, 0.80f);
        }

        glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(targetFbo));

        bool linearTarget = false;
        {
            const GLenum att = (targetFbo == 0) ? GL_BACK : GL_COLOR_ATTACHMENT0;
            GLint enc = GL_LINEAR;
            GLint ctype = GL_UNSIGNED_NORMALIZED;
            glGetFramebufferAttachmentParameteriv(GL_DRAW_FRAMEBUFFER, att, GL_FRAMEBUFFER_ATTACHMENT_COLOR_ENCODING, &enc);
            glGetFramebufferAttachmentParameteriv(GL_DRAW_FRAMEBUFFER, att, GL_FRAMEBUFFER_ATTACHMENT_COMPONENT_TYPE, &ctype);
            drainGlErrors();
            linearTarget = (enc == GL_SRGB) || (ctype == GL_FLOAT);
        }
        glViewport(0, 0, surfW, surfH);
        glDisable(GL_DEPTH_TEST);
        glDepthMask(GL_FALSE);
        glEnable(GL_BLEND);
        glBlendEquationSeparate(GL_FUNC_ADD, GL_FUNC_ADD);
        glBlendFuncSeparate(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);

        glUseProgram(blitProg);
        glBindVertexArray(blitVao);
        glActiveTexture(GL_TEXTURE0);
        glBindSampler(0, 0);
        glBindTexture(GL_TEXTURE_2D, fboColor);
        glUniform1i(uBlitTex, 0);
        if (uBlitLinear >= 0) glUniform1f(uBlitLinear, linearTarget ? 1.0f : 0.0f);
        glDrawArrays(GL_TRIANGLES, 0, 6);

        framesDrawn.fetch_add(1, std::memory_order_relaxed);
        lastDrawCalls.store(draws, std::memory_order_relaxed);
        lastTriangles.store(tris, std::memory_order_relaxed);
        activeShellsCount.store(drawnShells, std::memory_order_relaxed);
        drawnAttachmentsCount.store(drawnAtts, std::memory_order_relaxed);

        state.restore();
        return true;
    }
};

namespace {

std::atomic<GunRenderer3D::Impl*> gActiveImpl{nullptr};

void detourGlClear(GLbitfield mask) {
    if (!tInOurGl) {
        if (auto* impl = gActiveImpl.load(std::memory_order_acquire)) {
            impl->beforeClear(mask);
        }
    }
    if (gOrigGlClear) gOrigGlClear(mask);
}

void detourGlClearBufferfv(GLenum buffer, GLint drawbuffer, const GLfloat* value) {
    if (!tInOurGl && drawbuffer == 0) {
        GLbitfield mask = 0;
        if (buffer == GL_DEPTH) mask = GL_DEPTH_BUFFER_BIT;
        else if (buffer == GL_COLOR) mask = GL_COLOR_BUFFER_BIT;
        if (mask != 0) {
            if (auto* impl = gActiveImpl.load(std::memory_order_acquire)) {
                impl->beforeClear(mask);
            }
        }
    }
    if (gOrigGlClearBufFv) gOrigGlClearBufFv(buffer, drawbuffer, value);
}

void detourGlClearBufferfi(GLenum buffer, GLint drawbuffer, GLfloat depth, GLint stencil) {
    if (!tInOurGl && buffer == GL_DEPTH_STENCIL) {
        if (auto* impl = gActiveImpl.load(std::memory_order_acquire)) {
            impl->beforeClear(GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
        }
    }
    if (gOrigGlClearBufFi) gOrigGlClearBufFi(buffer, drawbuffer, depth, stencil);
}

EGLBoolean detourEglSwapBuffers(EGLDisplay dpy, EGLSurface surface) {
    if (auto* impl = gActiveImpl.load(std::memory_order_acquire)) {
        impl->onSwapBuffers(dpy, surface);
    }
    return gOrigEglSwap ? gOrigEglSwap(dpy, surface) : EGL_FALSE;
}

}

GunRenderer3D::GunRenderer3D() : mImpl(std::make_unique<Impl>()) {}

GunRenderer3D::~GunRenderer3D() {
    removeHook();
}

bool GunRenderer3D::installHook(SnapshotFn provider, MuzzleFn muzzle) {
    std::lock_guard lock(gHookMutex);
    mImpl->snapshotFn = std::move(provider);
    mImpl->muzzleFn = std::move(muzzle);
    gActiveImpl.store(mImpl.get(), std::memory_order_release);

    void* glesLib = dlopen("libGLESv2.so", RTLD_NOLOAD);
    if (!glesLib) glesLib = dlopen("libGLESv2.so", RTLD_NOW);
    if (glesLib) {
        if (!gGlClearTarget) {
            if (void* s = dlsym(glesLib, "glClear")) {
                void* orig = nullptr;
                if (pl::memory::hook(s, reinterpret_cast<void*>(&detourGlClear), &orig, pl::memory::HookPriority::Normal) == 0 && orig) {
                    gGlClearTarget = s;
                    gOrigGlClear = reinterpret_cast<GlClearFn>(orig);
                }
            }
        }
        if (!gGlClearBufFvTarget) {
            if (void* s = dlsym(glesLib, "glClearBufferfv")) {
                void* orig = nullptr;
                if (pl::memory::hook(s, reinterpret_cast<void*>(&detourGlClearBufferfv), &orig, pl::memory::HookPriority::Normal) == 0 && orig) {
                    gGlClearBufFvTarget = s;
                    gOrigGlClearBufFv = reinterpret_cast<GlClearBufferfvFn>(orig);
                }
            }
        }
        if (!gGlClearBufFiTarget) {
            if (void* s = dlsym(glesLib, "glClearBufferfi")) {
                void* orig = nullptr;
                if (pl::memory::hook(s, reinterpret_cast<void*>(&detourGlClearBufferfi), &orig, pl::memory::HookPriority::Normal) == 0 && orig) {
                    gGlClearBufFiTarget = s;
                    gOrigGlClearBufFi = reinterpret_cast<GlClearBufferfiFn>(orig);
                }
            }
        }
    }
    const bool preUiOk = (gGlClearTarget != nullptr || gGlClearBufFvTarget != nullptr || gGlClearBufFiTarget != nullptr);
    mImpl->preUiHookInstalled.store(preUiOk, std::memory_order_relaxed);
    __android_log_print(
        ANDROID_LOG_INFO, kTag,
        "Pre-UI pass hooks: glClear=%d clearBufFv=%d clearBufFi=%d",
        gGlClearTarget ? 1 : 0, gGlClearBufFvTarget ? 1 : 0, gGlClearBufFiTarget ? 1 : 0
    );

    if (gEglSwapTarget) {
        mImpl->hookInstalled.store(true, std::memory_order_relaxed);
        return true;
    }

    void* sym = dlsym(RTLD_DEFAULT, "eglSwapBuffers");
    if (!sym) {
        void* eglLib = dlopen("libEGL.so", RTLD_NOW);
        if (eglLib) sym = dlsym(eglLib, "eglSwapBuffers");
    }
    if (!sym) {
        __android_log_print(ANDROID_LOG_WARN, kTag, "eglSwapBuffers symbol not found; 3D gun renderer disabled");
        return false;
    }

    void* orig = nullptr;
    const int rc = pl::memory::hook(
        sym,
        reinterpret_cast<void*>(&detourEglSwapBuffers),
        &orig,
        pl::memory::HookPriority::Normal
    );
    if (rc == 0 && orig) {
        gEglSwapTarget = sym;
        gOrigEglSwap = reinterpret_cast<EglSwapBuffersFn>(orig);
        mImpl->hookInstalled.store(true, std::memory_order_relaxed);
        __android_log_print(ANDROID_LOG_INFO, kTag, "Hooked eglSwapBuffers @ %p for M3 3D gun viewmodel", sym);
        return true;
    }

    __android_log_print(ANDROID_LOG_ERROR, kTag, "hook(eglSwapBuffers) failed rc=%d", rc);
    return false;
}

void GunRenderer3D::removeHook() {
    std::lock_guard lock(gHookMutex);
    gActiveImpl.store(nullptr, std::memory_order_release);
    if (gGlClearBufFiTarget) {
        pl::memory::unhook(gGlClearBufFiTarget, reinterpret_cast<void*>(&detourGlClearBufferfi));
        gGlClearBufFiTarget = nullptr;
        gOrigGlClearBufFi = nullptr;
    }
    if (gGlClearBufFvTarget) {
        pl::memory::unhook(gGlClearBufFvTarget, reinterpret_cast<void*>(&detourGlClearBufferfv));
        gGlClearBufFvTarget = nullptr;
        gOrigGlClearBufFv = nullptr;
    }
    if (gGlClearTarget) {
        pl::memory::unhook(gGlClearTarget, reinterpret_cast<void*>(&detourGlClear));
        gGlClearTarget = nullptr;
        gOrigGlClear = nullptr;
    }
    if (gEglSwapTarget) {
        pl::memory::unhook(gEglSwapTarget, reinterpret_cast<void*>(&detourEglSwapBuffers));
        gEglSwapTarget = nullptr;
        gOrigEglSwap = nullptr;
    }
    mImpl->hookInstalled.store(false, std::memory_order_relaxed);
    mImpl->preUiHookInstalled.store(false, std::memory_order_relaxed);
    { std::lock_guard frameLock(mImpl->frameMutex); mImpl->snapshotFn = nullptr; mImpl->muzzleFn = nullptr; }
}

void GunRenderer3D::setEnabled(bool enabled) {
    mImpl->enabled.store(enabled, std::memory_order_relaxed);
}

void GunRenderer3D::setArmsEnabled(bool enabled) {
    mImpl->armsEnabled.store(enabled, std::memory_order_relaxed);
}

void GunRenderer3D::setShellsEnabled(bool enabled) {
    mImpl->shellsEnabled.store(enabled, std::memory_order_relaxed);
}

void GunRenderer3D::setTurnInertiaEnabled(bool enabled) {
    mImpl->turnInertiaEnabled.store(enabled, std::memory_order_relaxed);
}

void GunRenderer3D::setLaserEnabled(bool enabled) {
    mImpl->laserEnabled.store(enabled, std::memory_order_relaxed);
}

void GunRenderer3D::setSyncArmSkinEnabled(bool enabled) {
    mImpl->syncArmSkinEnabled.store(enabled, std::memory_order_relaxed);
}

void GunRenderer3D::setDynamicLightingEnabled(bool enabled) {
    mImpl->dynamicLightingEnabled.store(enabled, std::memory_order_relaxed);
}

void GunRenderer3D::setScopeThermalEnabled(bool enabled) {
    mImpl->scopeThermalEnabled.store(enabled, std::memory_order_relaxed);
}

void GunRenderer3D::setThermalModeOverride(int mode) {
    mImpl->thermalModeOverride.store(std::clamp(mode, 0, 5), std::memory_order_relaxed);
}

void GunRenderer3D::markWorldPass() { gWorldPass.store(true, std::memory_order_release); }

bool GunRenderer3D::thermalViewActive() {
    return gThermalViewActive.load(std::memory_order_relaxed);
}

void GunRenderer3D::setLaserColorOverride(int rgb24) {
    mImpl->laserColorOverride.store(rgb24 >= 0 ? (rgb24 & 0xFFFFFF) : -1, std::memory_order_relaxed);
}

void GunRenderer3D::setExperimentalScopeLensEnabled(bool enabled) {
    mImpl->expScopeLensEnabled.store(enabled, std::memory_order_relaxed);
}

void GunRenderer3D::setPlayerSkin(int width, int height, std::vector<uint8_t> rgba) {
    if (width <= 0 || height <= 0 || rgba.size() != static_cast<size_t>(width) * static_cast<size_t>(height) * 4u) {
        return;
    }
    std::lock_guard slock(mImpl->skinMutex);
    mImpl->pendingPlayerSkin.width = width;
    mImpl->pendingPlayerSkin.height = height;
    mImpl->pendingPlayerSkin.rgba = std::move(rgba);
    mImpl->pendingPlayerSkinDirty = true;
}

bool GunRenderer3D::hasSyncedPlayerSkin() const {
    return mImpl->hasPlayerSkin.load(std::memory_order_acquire);
}

void GunRenderer3D::setInMenu(bool inMenu) {
    mImpl->inMenu.store(inMenu, std::memory_order_relaxed);
}

void GunRenderer3D::setInWorld(bool inWorld) {
    mImpl->inWorld.store(inWorld, std::memory_order_relaxed);
    if (!inWorld) gWorldPass.store(false, std::memory_order_release);
}

void GunRenderer3D::setFirstPerson(bool firstPerson) {
    mImpl->firstPerson.store(firstPerson, std::memory_order_relaxed);
}

Renderer3DStats GunRenderer3D::stats() const {
    Renderer3DStats s;
    s.hookInstalled = mImpl->hookInstalled.load(std::memory_order_relaxed);
    s.preUiHookInstalled = mImpl->preUiHookInstalled.load(std::memory_order_relaxed);
    s.drewPreUi = mImpl->drewPreUi.load(std::memory_order_relaxed);
    s.enabled = mImpl->enabled.load(std::memory_order_relaxed);
    s.armsEnabled = mImpl->armsEnabled.load(std::memory_order_relaxed);
    s.shellsEnabled = mImpl->shellsEnabled.load(std::memory_order_relaxed);
    s.turnInertiaEnabled = mImpl->turnInertiaEnabled.load(std::memory_order_relaxed);
    s.laserEnabled = mImpl->laserEnabled.load(std::memory_order_relaxed);
    s.glReady = mImpl->glReady.load(std::memory_order_relaxed);
    s.viewportW = mImpl->viewportW.load(std::memory_order_relaxed);
    s.viewportH = mImpl->viewportH.load(std::memory_order_relaxed);
    s.framesDrawn = mImpl->framesDrawn.load(std::memory_order_relaxed);
    s.lastDrawCalls = mImpl->lastDrawCalls.load(std::memory_order_relaxed);
    s.lastTriangles = mImpl->lastTriangles.load(std::memory_order_relaxed);
    s.activeShells = mImpl->activeShellsCount.load(std::memory_order_relaxed);
    s.drawnAttachments = mImpl->drawnAttachmentsCount.load(std::memory_order_relaxed);
    {
        std::lock_guard lock(mImpl->infoMutex);
        s.loadedModel = mImpl->loadedModel;
    }
    return s;
}

}
