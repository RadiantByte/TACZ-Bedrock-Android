#include "BulletHoles3D.hpp"
#include "TaczHoleTexture.h"

#include <android/log.h>
#include <GLES3/gl3.h>

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>

#include <stb_image.h>

#include <array>
#include <atomic>
#include <chrono>
#include <vector>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <random>

namespace bholes {
namespace {

constexpr const char* kTag = "TaczHoles";

constexpr int kCap = 16384;
constexpr uint32_t kLifeTicksMin = 400;
constexpr uint32_t kLifeTicksRand = 200;
constexpr uint32_t kHotTicks = 30;
constexpr float kQuadHalf = 0.05f;
constexpr float kLiftMin = 0.005f;
constexpr float kLiftMax = 0.010f;

struct Hole {
    int dim = 0;
    int bx = 0, by = 0, bz = 0;
    int face = 0;
    uint64_t birthMs = 0;
    uint32_t lifeTicks = kLifeTicksMin;
    float rot = 0.0f;
    float lift = 0.0f;
    bool uvMirror = false;
    int uvRotate = 0;
};

std::mutex gMu;
std::array<Hole, kCap> gHoles{};
int gHoleCount = 0;
std::atomic<uint32_t> gNextSeed{0x9E3779B9u};

std::once_flag gFirstHoleLog;
std::once_flag gTexOnce;

std::mutex gCamMu;
glm::mat4 gView{1.0f};
glm::mat4 gProj{1.0f};
bool gCamValid = false;

GLuint gTex = 0;
GLuint gProg = 0;
GLuint gVao = 0;
GLuint gVbo = 0;
GLint uHoleMvp = -1, uHoleTint = -1, uHoleGlow = -1, uHoleTex = -1;

constexpr const char* kHoleVert = R"GLSL(#version 300 es
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec2 aUv;
uniform mat4 uMvp;
out vec2 vUv;
void main() {
    gl_Position = uMvp * vec4(aPos, 1.0);
    vUv = aUv;
}
)GLSL";

constexpr const char* kHoleFrag = R"GLSL(#version 300 es
precision mediump float;
in vec2 vUv;
uniform sampler2D uTex;
uniform vec3 uTint;
uniform float uGlow;
out vec4 fragColor;
void main() {
    vec4 c = texture(uTex, vUv);
    if (c.a < 0.01) discard;
    vec3 base = c.rgb * uTint;
    if (uGlow > 0.0) {
        // additive hot phase: orange emission fading over 30 ticks
        vec3 hot = vec3(1.0, 0.45, 0.10) * (c.a * uGlow);
        fragColor = vec4(hot, 0.0);
    } else {
        fragColor = vec4(base, c.a);
    }
}
)GLSL";

GLuint compile(GLenum type, const char* src) {
    GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &src, nullptr);
    glCompileShader(s);
    GLint ok = GL_FALSE;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[512] = {};
        glGetShaderInfoLog(s, sizeof(log), nullptr, log);
        __android_log_print(ANDROID_LOG_ERROR, kTag, "shader compile failed: %.500s", log);
        glDeleteShader(s);
        return 0;
    }
    return s;
}

bool ensureGl() {
    static bool tried = false;
    static bool ok = false;
    if (tried) return ok;
    tried = true;

    std::call_once(gTexOnce, [] {
        int w = 0, h = 0, comp = 0;
        unsigned char* px = stbi_load_from_memory(
            tacz_hole::kCraterPng, static_cast<int>(tacz_hole::kCraterPngLen),
            &w, &h, &comp, 4);
        if (!px) {
            __android_log_print(ANDROID_LOG_ERROR, kTag,
                                "hole crater png decode failed");
            return;
        }
        glGenTextures(1, &gTex);
        glBindTexture(GL_TEXTURE_2D, gTex);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA,
                     GL_UNSIGNED_BYTE, px);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glBindTexture(GL_TEXTURE_2D, 0);
        stbi_image_free(px);
        __android_log_print(ANDROID_LOG_INFO, kTag,
                            "native decal GL ready (%dx%d crater)", w, h);
    });
    if (!gTex) return false;

    if (!gProg) {
        GLuint vs = compile(GL_VERTEX_SHADER, kHoleVert);
        GLuint fs = compile(GL_FRAGMENT_SHADER, kHoleFrag);
        if (!vs || !fs) return false;
        gProg = glCreateProgram();
        glAttachShader(gProg, vs);
        glAttachShader(gProg, fs);
        glLinkProgram(gProg);
        glDeleteShader(vs);
        glDeleteShader(fs);
        GLint okLink = GL_FALSE;
        glGetProgramiv(gProg, GL_LINK_STATUS, &okLink);
        if (!okLink) {
            char log[512] = {};
            glGetProgramInfoLog(gProg, sizeof(log), nullptr, log);
            __android_log_print(ANDROID_LOG_ERROR, kTag, "program link failed");
            glDeleteProgram(gProg);
            gProg = 0;
            return false;
        }
        uHoleMvp = glGetUniformLocation(gProg, "uMvp");
        uHoleTint = glGetUniformLocation(gProg, "uTint");
        uHoleGlow = glGetUniformLocation(gProg, "uGlow");
        uHoleTex = glGetUniformLocation(gProg, "uTex");
    }
    if (!gVao) {
        glGenVertexArrays(1, &gVao);
        glGenBuffers(1, &gVbo);
        glBindVertexArray(gVao);
        glBindBuffer(GL_ARRAY_BUFFER, gVbo);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 5 * sizeof(float),
                              reinterpret_cast<void*>(0));
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 5 * sizeof(float),
                              reinterpret_cast<void*>(3 * sizeof(float)));
        glBindVertexArray(0);
    }
    ok = (gProg != 0 && gVao != 0);
    return ok;
}

void faceBasis(int face, glm::vec3& n, glm::vec3& u, glm::vec3& v) {
    switch (face) {
        case 0: n = {0, -1, 0}; u = {1, 0, 0}; v = {0, 0, 1}; break;
        case 1: n = {0, 1, 0};  u = {1, 0, 0}; v = {0, 0, 1}; break;
        case 2: n = {0, 0, -1}; u = {1, 0, 0}; v = {0, 1, 0}; break;
        case 3: n = {0, 0, 1};  u = {1, 0, 0}; v = {0, 1, 0}; break;
        case 4: n = {-1, 0, 0}; u = {0, 0, 1}; v = {0, 1, 0}; break;
        default: n = {1, 0, 0}; u = {0, 0, 1}; v = {0, 1, 0}; break;
    }
}

glm::vec3 tintForAge(uint64_t ageTicks) {
    const float light = static_cast<float>(
        ageTicks >= 30 ? 0 : (15 - static_cast<int>(ageTicks) / 2));
    const float l = light / 15.0f;
    const float c = l * l;
    return glm::vec3(1.0f, 0.42f, 0.08f) * c;
}

struct GlStateGuard {
    GLint prog = 0, tex = 0, activeTex = 0;
    GLint blendSrc = 0, blendDst = 0, blendSrcA = 0, blendDstA = 0;
    GLboolean blend = GL_FALSE, depthTest = GL_FALSE, depthMask = GL_FALSE;
    void save() {
        glGetIntegerv(GL_CURRENT_PROGRAM, &prog);
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &tex);
        glGetIntegerv(GL_ACTIVE_TEXTURE, &activeTex);
        glGetIntegerv(GL_BLEND_SRC_RGB, &blendSrc);
        glGetIntegerv(GL_BLEND_DST_RGB, &blendDst);
        glGetIntegerv(GL_BLEND_SRC_ALPHA, &blendSrcA);
        glGetIntegerv(GL_BLEND_DST_ALPHA, &blendDstA);
        blend = glIsEnabled(GL_BLEND);
        depthTest = glIsEnabled(GL_DEPTH_TEST);
        glGetBooleanv(GL_DEPTH_WRITEMASK, &depthMask);
    }
    void restore() {
        glUseProgram(static_cast<GLuint>(prog));
        glActiveTexture(static_cast<GLenum>(activeTex));
        glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(tex));
        glBlendFuncSeparate(static_cast<GLenum>(blendSrc),
                            static_cast<GLenum>(blendDst),
                            static_cast<GLenum>(blendSrcA),
                            static_cast<GLenum>(blendDstA));
        if (blend) glEnable(GL_BLEND); else glDisable(GL_BLEND);
        if (depthTest) glEnable(GL_DEPTH_TEST); else glDisable(GL_DEPTH_TEST);
        glDepthMask(depthMask);
    }
};

}

void add(int dim, int x, int y, int z, int face) {
    std::call_once(gFirstHoleLog, [&] {
        __android_log_print(ANDROID_LOG_INFO, kTag,
            "first hole block=(%d,%d,%d) face=%d (native decal, source curves)",
            x, y, z, face);
    });
    if (face < 0 || face > 5) return;

    Hole h;
    h.dim = dim;
    h.bx = x; h.by = y; h.bz = z;
    h.face = face;
    h.birthMs = static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count());
    const uint32_t seed = gNextSeed.fetch_add(0x9E3779B9u, std::memory_order_relaxed);
    h.lifeTicks = kLifeTicksMin + (seed % kLifeTicksRand);
    h.rot = static_cast<float>((seed >> 8) % 360) * (3.14159265f / 180.0f);
    h.lift = kLiftMin + static_cast<float>((seed >> 16) % 1000) / 1000.0f *
                       (kLiftMax - kLiftMin);
    h.uvMirror = ((seed >> 3) & 1) != 0;
    h.uvRotate = static_cast<int>((seed >> 5) & 3);

    std::lock_guard<std::mutex> lock(gMu);
    if (gHoleCount < kCap) {
        gHoles[gHoleCount++] = h;
    } else {

        static int ringHead = 0;
        gHoles[ringHead] = h;
        ringHead = (ringHead + 1) % kCap;
    }
}

void captureCamera(const float* view16, const float* proj16) {
    if (!view16 || !proj16) return;
    std::lock_guard<std::mutex> lock(gCamMu);
    std::memcpy(glm::value_ptr(gView), view16, 16 * sizeof(float));
    std::memcpy(glm::value_ptr(gProj), proj16, 16 * sizeof(float));
    gCamValid = true;
}

void drawPreUiImpl();

std::atomic<bool> gDrewThisFrame{false};

void drawOnSwap() {
    if (gDrewThisFrame.exchange(false, std::memory_order_relaxed)) return;
    drawPreUiImpl();
}

void drawPreUi() {
    if (gDrewThisFrame.exchange(true, std::memory_order_relaxed)) return;
    drawPreUiImpl();
}

void drawPreUiImpl() {
    glm::mat4 view, proj;
    {
        std::lock_guard<std::mutex> lock(gCamMu);
        if (!gCamValid) return;
        view = gView;
        proj = gProj;
    }
    if (!ensureGl()) return;

    const uint64_t nowMs = static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count());

    std::array<Hole, kCap> local;
    int n = 0;
    {
        std::lock_guard<std::mutex> lock(gMu);
        for (int i = 0; i < gHoleCount; ++i) {
            const Hole& h = gHoles[i];
            const uint64_t ageMs = nowMs > h.birthMs ? nowMs - h.birthMs : 0;
            const uint64_t ageTicks = ageMs / 50;
            if (ageTicks >= h.lifeTicks) continue;
            local[n++] = h;
        }
    }
    if (n == 0) return;

    GlStateGuard guard;
    guard.save();

    glUseProgram(gProg);
    glBindVertexArray(gVao);
    glBindBuffer(GL_ARRAY_BUFFER, gVbo);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, gTex);
    if (uHoleTex >= 0) glUniform1i(uHoleTex, 0);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    glDepthMask(GL_FALSE);

    const glm::mat4 mvp0 = proj * view;

    std::vector<float> verts;
    verts.reserve(static_cast<size_t>(n) * 6 * 5);

    auto pushQuad = [&](const Hole& h, const glm::mat4& mvp, float rotExtra) {
        glm::vec3 nn, tu, tv;
        faceBasis(h.face, nn, tu, tv);
        const float cr = std::cos(h.rot + rotExtra), sr = std::sin(h.rot + rotExtra);
        const glm::vec3 ru = tu * cr + tv * sr;
        const glm::vec3 rv = -tu * sr + tv * cr;
        const glm::vec3 centre = glm::vec3(h.bx + 0.5f, h.by + 0.5f, h.bz + 0.5f) +
                                 nn * h.lift;
        const glm::vec3 c[6] = {
            centre - ru * kQuadHalf - rv * kQuadHalf,
            centre + ru * kQuadHalf - rv * kQuadHalf,
            centre + ru * kQuadHalf + rv * kQuadHalf,
            centre - ru * kQuadHalf - rv * kQuadHalf,
            centre + ru * kQuadHalf + rv * kQuadHalf,
            centre - ru * kQuadHalf + rv * kQuadHalf,
        };
        const float u0 = h.uvMirror ? 1.0f : 0.0f;
        const float u1 = h.uvMirror ? 0.0f : 1.0f;
        const float v0 = 0.0f, v1 = 1.0f;
        const float uv[6][2] = {{u0, v1}, {u1, v1}, {u1, v0},
                                {u0, v1}, {u1, v0}, {u0, v0}};
        (void)mvp;
        for (int i = 0; i < 6; ++i) {
            verts.insert(verts.end(),
                         {c[i].x, c[i].y, c[i].z, uv[i][0], uv[i][1]});
        }
    };

    for (int i = 0; i < n; ++i) {
        const Hole& h = local[i];
        const uint64_t ageMs = nowMs > h.birthMs ? nowMs - h.birthMs : 0;
        const uint64_t ageTicks = ageMs / 50;
        const glm::vec3 tint = tintForAge(ageTicks);
        if (uHoleMvp >= 0) glUniformMatrix4fv(uHoleMvp, 1, GL_FALSE,
                                              glm::value_ptr(mvp0));
        if (uHoleTint >= 0) glUniform3fv(uHoleTint, 1, glm::value_ptr(tint));
        if (uHoleGlow >= 0) glUniform1f(uHoleGlow, 0.0f);
        verts.clear();
        pushQuad(h, mvp0, 0.0f);
        glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(verts.size() * sizeof(float)),
                     verts.data(), GL_STREAM_DRAW);
        glDrawArrays(GL_TRIANGLES, 0, 6);
    }

    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE);
    for (int i = 0; i < n; ++i) {
        const Hole& h = local[i];
        const uint64_t ageMs = nowMs > h.birthMs ? nowMs - h.birthMs : 0;
        const uint64_t ageTicks = ageMs / 50;
        if (ageTicks >= kHotTicks) continue;
        const float glow = 1.0f - static_cast<float>(ageTicks) / static_cast<float>(kHotTicks);
        if (uHoleMvp >= 0) glUniformMatrix4fv(uHoleMvp, 1, GL_FALSE,
                                              glm::value_ptr(mvp0));
        if (uHoleTint >= 0) glUniform3fv(uHoleTint, 1, glm::value_ptr(tintForAge(ageTicks)));
        if (uHoleGlow >= 0) glUniform1f(uHoleGlow, glow);
        verts.clear();
        pushQuad(h, mvp0, 0.0f);
        glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(verts.size() * sizeof(float)),
                     verts.data(), GL_STREAM_DRAW);
        glDrawArrays(GL_TRIANGLES, 0, 6);
    }

    glBindVertexArray(0);
    guard.restore();
}

}
