#include "gl_scene.h"

#include <android/log.h>
#include <cmath>
#include <cstring>
#include <vector>

#define LOG_TAG "avplayvr"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, LOG_TAG, __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, __VA_ARGS__)

namespace av {
namespace {

const char* kQuadVS = R"(#version 300 es
layout(location=0) in vec3 aPos;
layout(location=1) in vec2 aUv;
uniform mat4 uMVP;
out vec2 vUv;
void main() {
    vUv = aUv;
    gl_Position = uMVP * vec4(aPos, 1.0);
}
)";

const char* kMeshFS = R"(#version 300 es
precision highp float;
in vec2 vUv;
uniform sampler2D uTex;
uniform int   uUseTex;
uniform vec4  uTint;
uniform float uRound;
uniform float uHighlight;
uniform vec2  uSize;
uniform vec2  uUvOffset;
uniform vec2  uUvScale;
out vec4 o;
float sdRoundBox(vec2 p, vec2 b, float r) {
    vec2 q = abs(p) - b + r;
    return min(max(q.x, q.y), 0.0) + length(max(q, 0.0)) - r;
}
void main() {
    vec2 uv = vUv * uUvScale + uUvOffset;
    uv.y = 1.0 - uv.y;   // Android Bitmap 自上而下，GL 纹理原点在左下
    vec4 base = (uUseTex == 1) ? texture(uTex, uv) : vec4(1.0);
    vec4 col = base * uTint;
    if (uRound > 0.0) {
        vec2 p = (vUv - 0.5) * uSize;
        vec2 b = uSize * 0.5;
        float d = sdRoundBox(p, b, min(uRound, min(b.x, b.y)));
        float aa = max(fwidth(d) * 1.5, 0.0008);
        col.a *= 1.0 - smoothstep(-aa, aa, d);
        float edge = smoothstep(-aa * 4.0, 0.0, -abs(d));
        col.rgb += edge * uHighlight * vec3(0.30, 0.72, 1.0) * 0.75;
    }
    col.rgb += uHighlight * 0.05;
    o = col;
}
)";

const char* kMeshExtFS = R"(#version 300 es
#extension GL_OES_EGL_image_external_essl3 : require
precision highp float;
in vec2 vUv;
uniform samplerExternalOES uTex;
uniform vec4  uTint;
uniform vec2  uUvOffset;
uniform vec2  uUvScale;
out vec4 o;
void main() {
    vec2 uv = vUv * uUvScale + uUvOffset;
    uv.y = 1.0 - uv.y;   // SurfaceTexture 默认竖直翻转
    vec3 rgb = texture(uTex, uv).rgb;
    o = vec4(rgb * uTint.rgb, 1.0);
}
)";

const char* kSkyVS = R"(#version 300 es
layout(location=0) in vec3 aPos;
out vec2 vNdc;
void main() {
    vNdc = aPos.xy;
    gl_Position = vec4(aPos.xy, 0.999999, 1.0);
}
)";

const char* kSkyFS = R"(#version 300 es
precision highp float;
in vec2 vNdc;
uniform mat4 uInvVP;
uniform float uBrightness;
out vec4 o;
float hash(vec2 p) { return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453); }
void main() {
    vec4 p = uInvVP * vec4(vNdc, 1.0, 1.0);
    vec3 dir = normalize(p.xyz / p.w);
    float y = dir.y;
    vec3 bot = vec3(0.014, 0.016, 0.026);
    vec3 mid = vec3(0.035, 0.062, 0.115);
    vec3 top = vec3(0.008, 0.022, 0.058);
    vec3 col = mix(bot, mid, smoothstep(-0.7, 0.05, y));
    col = mix(col, top, smoothstep(0.05, 0.9, y));
    vec2 sp = vec2(atan(dir.z, dir.x), asin(clamp(y, -1.0, 1.0)));
    vec2 cell = floor(sp * 46.0);
    float h = hash(cell);
    float star = step(0.9965, h) * (0.35 + 0.65 * hash(cell + 7.31));
    col += star * vec3(0.75, 0.86, 1.0) * smoothstep(-0.15, 0.35, y);
    col += vec3(0.05, 0.16, 0.30) * exp(-abs(y) * 9.0) * 0.35;
    o = vec4(col * uBrightness, 1.0);
}
)";

const char* kFloorVS = R"(#version 300 es
layout(location=0) in vec3 aPos;
uniform mat4 uMVP;
out vec3 vWorld;
void main() {
    vWorld = aPos;
    gl_Position = uMVP * vec4(aPos, 1.0);
}
)";

const char* kFloorFS = R"(#version 300 es
precision highp float;
in vec3 vWorld;
uniform vec3 uCam;
out vec4 o;
float grid(vec2 p, float s) {
    vec2 g = abs(fract(p / s - 0.5) - 0.5) / fwidth(p / s);
    return 1.0 - min(min(g.x, g.y), 1.0);
}
void main() {
    float d = length(vWorld.xz - uCam.xz);
    float fade = smoothstep(16.0, 2.5, d);
    float major = grid(vWorld.xz, 1.0) * 0.22;
    float minor = grid(vWorld.xz, 0.25) * 0.06;
    float glow = exp(-d * d * 0.02) * 0.09;
    vec3 col = vec3(0.30, 0.62, 1.0) * (major + minor) + vec3(0.12, 0.36, 0.78) * glow;
    o = vec4(col, (major + minor + glow) * fade);
}
)";

GLuint compileShader(GLenum type, const char* src) {
    GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &src, nullptr);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[1024];
        glGetShaderInfoLog(s, sizeof(log), nullptr, log);
        LOGE("shader compile failed: %s", log);
        glDeleteShader(s);
        return 0;
    }
    return s;
}

GLuint linkProgram(const char* vs, const char* fs) {
    GLuint v = compileShader(GL_VERTEX_SHADER, vs);
    GLuint f = compileShader(GL_FRAGMENT_SHADER, fs);
    if (!v || !f) return 0;
    GLuint p = glCreateProgram();
    glAttachShader(p, v);
    glAttachShader(p, f);
    glLinkProgram(p);
    glDeleteShader(v);
    glDeleteShader(f);
    GLint ok = 0;
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[1024];
        glGetProgramInfoLog(p, sizeof(log), nullptr, log);
        LOGE("program link failed: %s", log);
        glDeleteProgram(p);
        return 0;
    }
    return p;
}

Mat4 quadModel(const QuadFrame& f, float w, float h) {
    Mat4 m;
    m.m[0] = f.right.x * w;  m.m[1] = f.right.y * w;  m.m[2] = f.right.z * w;
    m.m[4] = f.up.x * h;     m.m[5] = f.up.y * h;     m.m[6] = f.up.z * h;
    m.m[8] = f.normal.x;     m.m[9] = f.normal.y;     m.m[10] = f.normal.z;
    m.m[12] = f.center.x; m.m[13] = f.center.y; m.m[14] = f.center.z; m.m[15] = 1.f;
    return m;
}

constexpr float kCardRadius = 2.45f;
constexpr float kCardElevation = 1.55f;
constexpr float kCardArcStep = 0.125f;
constexpr float kCardW = 0.50f;
constexpr float kCardH = 0.72f;

constexpr float kBtnRadius = 2.0f;
constexpr float kBtnElevation = 0.80f;
constexpr float kBtnArcStep = 0.105f;
constexpr float kBtnSize = 0.17f;

}  // namespace

bool Renderer::init() {
    progMesh_ = linkProgram(kQuadVS, kMeshFS);
    progMeshExt_ = linkProgram(kQuadVS, kMeshExtFS);
    progSky_ = linkProgram(kSkyVS, kSkyFS);
    progFloor_ = linkProgram(kFloorVS, kFloorFS);
    if (!progMesh_ || !progMeshExt_ || !progSky_ || !progFloor_) {
        LOGE("renderer init failed (program)");
        return false;
    }

    const float qv[] = {
        -0.5f, -0.5f, 0.f, 0.f, 0.f,
         0.5f, -0.5f, 0.f, 1.f, 0.f,
         0.5f,  0.5f, 0.f, 1.f, 1.f,
        -0.5f,  0.5f, 0.f, 0.f, 1.f,
    };
    const unsigned short qi[] = {0, 1, 2, 0, 2, 3};
    glGenVertexArrays(1, &quadVao_);
    glGenBuffers(1, &quadVbo_);
    glGenBuffers(1, &quadIbo_);
    glBindVertexArray(quadVao_);
    glBindBuffer(GL_ARRAY_BUFFER, quadVbo_);
    glBufferData(GL_ARRAY_BUFFER, sizeof(qv), qv, GL_STATIC_DRAW);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, quadIbo_);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(qi), qi, GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 5 * sizeof(float), (void*)0);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 5 * sizeof(float), (void*)(3 * sizeof(float)));

    // 全屏三角形（天空盒）
    const float fv[] = {-1.f, -1.f, 0.f, 3.f, -1.f, 0.f, -1.f, 3.f, 0.f};
    glGenVertexArrays(1, &fullVao_);
    glGenBuffers(1, &fullVbo_);
    glBindVertexArray(fullVao_);
    glBindBuffer(GL_ARRAY_BUFFER, fullVbo_);
    glBufferData(GL_ARRAY_BUFFER, sizeof(fv), fv, GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 3 * sizeof(float), (void*)0);

    // 弧形屏幕：半径 1，弧角 0.9rad，高度 -1..1
    {
        const int N = 48;
        const float arc = 0.9f;
        std::vector<float> verts;
        std::vector<unsigned short> idx;
        for (int i = 0; i <= N; ++i) {
            float t = float(i) / N;
            float a = -arc * 0.5f + arc * t;
            float x = std::sin(a), z = -std::cos(a);
            verts.insert(verts.end(), {x, -1.f, z, t, 0.f});
            verts.insert(verts.end(), {x,  1.f, z, t, 1.f});
        }
        for (int i = 0; i < N; ++i) {
            unsigned short b = (unsigned short)(i * 2);
            idx.insert(idx.end(), {b, (unsigned short)(b + 1), (unsigned short)(b + 2),
                                   (unsigned short)(b + 2), (unsigned short)(b + 1), (unsigned short)(b + 3)});
        }
        glGenVertexArrays(1, &arcVao_);
        glGenBuffers(1, &arcVbo_);
        glGenBuffers(1, &arcIbo_);
        glBindVertexArray(arcVao_);
        glBindBuffer(GL_ARRAY_BUFFER, arcVbo_);
        glBufferData(GL_ARRAY_BUFFER, verts.size() * sizeof(float), verts.data(), GL_STATIC_DRAW);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, arcIbo_);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, idx.size() * sizeof(unsigned short), idx.data(), GL_STATIC_DRAW);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 5 * sizeof(float), (void*)0);
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 5 * sizeof(float), (void*)(3 * sizeof(float)));
        arcIndexCount_ = (int)idx.size();
    }

    // 内视球体/半球
    auto buildSphere = [&](GLuint* vao, GLuint* vbo, GLuint* ibo, int* count, float lonSpan) {
        const int SEG = 64, RING = 32;
        std::vector<float> verts;
        std::vector<unsigned int> idx;
        for (int r = 0; r <= RING; ++r) {
            float v = float(r) / RING;
            float phi = v * float(M_PI);
            for (int s = 0; s <= SEG; ++s) {
                float u = float(s) / SEG;
                float theta = -lonSpan * 0.5f + lonSpan * u;
                float x = std::sin(phi) * std::sin(theta);
                float y = std::cos(phi);
                float z = -std::sin(phi) * std::cos(theta);
                verts.insert(verts.end(), {x, y, z, u, 1.f - v});
            }
        }
        for (int r = 0; r < RING; ++r) {
            for (int s = 0; s < SEG; ++s) {
                unsigned int a = r * (SEG + 1) + s;
                unsigned int b = a + SEG + 1;
                idx.insert(idx.end(), {a, a + 1, b, b, a + 1, b + 1});
            }
        }
        glGenVertexArrays(1, vao);
        glGenBuffers(1, vbo);
        glGenBuffers(1, ibo);
        glBindVertexArray(*vao);
        glBindBuffer(GL_ARRAY_BUFFER, *vbo);
        glBufferData(GL_ARRAY_BUFFER, verts.size() * sizeof(float), verts.data(), GL_STATIC_DRAW);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, *ibo);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, idx.size() * sizeof(unsigned int), idx.data(), GL_STATIC_DRAW);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 5 * sizeof(float), (void*)0);
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 5 * sizeof(float), (void*)(3 * sizeof(float)));
        *count = (int)idx.size();
    };
    buildSphere(&sphereVao_, &sphereVbo_, &sphereIbo_, &sphereIndexCount_, float(2.0 * M_PI));
    buildSphere(&domeVao_, &domeVbo_, &domeIbo_, &domeIndexCount_, float(M_PI));

    unsigned char px[4] = {255, 255, 255, 255};
    glGenTextures(1, &emptyTex_);
    glBindTexture(GL_TEXTURE_2D, emptyTex_);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, px);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);

    glBindVertexArray(0);
    LOGI("renderer ready");
    return true;
}

void Renderer::shutdown() {}

std::vector<QuadFrame> Renderer::cardFrames(const SceneState& s, int count) {
    std::vector<QuadFrame> out;
    for (int i = 0; i < count; ++i) {
        float a = (i - s.focus) * kCardArcStep;
        QuadFrame f;
        f.center = {kCardRadius * std::sin(a), kCardElevation, -kCardRadius * std::cos(a)};
        f.normal = Vec3(-std::sin(a), 0.f, std::cos(a)).normalized();
        f.up = {0, 1, 0};
        f.right = f.up.cross(f.normal).normalized();
        float scale = (i == s.focus) ? 1.14f : 1.f;
        f.hw = kCardW * 0.5f * scale;
        f.hh = kCardH * 0.5f * scale;
        f.center.y += (i == s.focus) ? 0.04f : 0.f;
        out.push_back(f);
    }
    return out;
}

QuadFrame Renderer::buttonFrame(int index) {
    float a = (index - 2) * kBtnArcStep;
    QuadFrame f;
    f.center = {kBtnRadius * std::sin(a), kBtnElevation, -kBtnRadius * std::cos(a)};
    f.normal = Vec3(-std::sin(a), 0.f, std::cos(a)).normalized();
    f.up = {0, 1, 0};
    f.right = f.up.cross(f.normal).normalized();
    f.hw = kBtnSize * 0.5f;
    f.hh = kBtnSize * 0.5f;
    return f;
}

QuadFrame Renderer::screenFrame(const SceneState& s) {
    QuadFrame f;
    f.center = {0.f, kCardElevation, -s.distance};
    f.normal = {0, 0, 1};
    f.up = {0, 1, 0};
    f.right = {1, 0, 0};
    float h = s.distance * 0.62f;
    float w = h * s.screenAspect;
    f.hw = w * 0.5f;
    f.hh = h * 0.5f;
    return f;
}

bool Renderer::rayQuad(const AimRay& aim, const QuadFrame& q, float* outU, float* outV) {
    float denom = aim.dir.dot(q.normal);
    if (std::fabs(denom) < 1e-5f) return false;
    float t = (q.center - aim.origin).dot(q.normal) / denom;
    if (t <= 0.02f) return false;
    Vec3 p = aim.origin + aim.dir * t;
    Vec3 d = p - q.center;
    float u = d.dot(q.right) / (q.hw * 2.f) + 0.5f;
    float v = d.dot(q.up) / (q.hh * 2.f) + 0.5f;
    if (outU) *outU = u;
    if (outV) *outV = v;
    return (u >= 0.f && u <= 1.f && v >= 0.f && v <= 1.f);
}

void Renderer::drawSky(const Mat4& invVP, float brightness) {
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glDisable(GL_BLEND);
    glUseProgram(progSky_);
    glUniformMatrix4fv(glGetUniformLocation(progSky_, "uInvVP"), 1, GL_FALSE, invVP.m);
    glUniform1f(glGetUniformLocation(progSky_, "uBrightness"), brightness);
    glBindVertexArray(fullVao_);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glDepthMask(GL_TRUE);
    glEnable(GL_DEPTH_TEST);
}

void Renderer::drawFloor(const Mat4& view, const Mat4& proj, const Vec3& headPos) {
    static GLuint floorVao = 0, floorVbo = 0;
    if (!floorVao) {
        const float v[] = {-14.f, 0.f, -14.f, 14.f, 0.f, -14.f, 14.f, 0.f, 14.f, -14.f, 0.f, 14.f};
        glGenVertexArrays(1, &floorVao);
        glGenBuffers(1, &floorVbo);
        glBindVertexArray(floorVao);
        glBindBuffer(GL_ARRAY_BUFFER, floorVbo);
        glBufferData(GL_ARRAY_BUFFER, sizeof(v), v, GL_STATIC_DRAW);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 3 * sizeof(float), (void*)0);
    }
    glUseProgram(progFloor_);
    Mat4 mvp = proj * view;
    glUniformMatrix4fv(glGetUniformLocation(progFloor_, "uMVP"), 1, GL_FALSE, mvp.m);
    glUniform3f(glGetUniformLocation(progFloor_, "uCam"), headPos.x, headPos.y, headPos.z);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glDepthMask(GL_FALSE);
    glBindVertexArray(floorVao);
    glDrawArrays(GL_TRIANGLE_FAN, 0, 4);
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
}

void Renderer::drawQuad(const QuadFrame& f, GLuint tex, bool useTex, float r, float g, float b, float a,
                        float roundRadius, float highlight, bool external, const UvXform& uv) {
    GLuint prog = external ? progMeshExt_ : progMesh_;
    glUseProgram(prog);
    Mat4 model = quadModel(f, f.hw * 2.f, f.hh * 2.f);
    Mat4 mvp = viewProj_ * model;
    glUniformMatrix4fv(glGetUniformLocation(prog, "uMVP"), 1, GL_FALSE, mvp.m);
    glUniform2f(glGetUniformLocation(prog, "uUvOffset"), uv.uOff, uv.vOff);
    glUniform2f(glGetUniformLocation(prog, "uUvScale"), uv.uScale, uv.vScale);
    glUniform4f(glGetUniformLocation(prog, "uTint"), r, g, b, a);
    if (!external) {
        glUniform1i(glGetUniformLocation(prog, "uUseTex"), (useTex || tex) ? 1 : 0);
        glUniform1f(glGetUniformLocation(prog, "uRound"), roundRadius);
        glUniform1f(glGetUniformLocation(prog, "uHighlight"), highlight);
        glUniform2f(glGetUniformLocation(prog, "uSize"), f.hw * 2.f, f.hh * 2.f);
    }
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(external ? GL_TEXTURE_EXTERNAL_OES : GL_TEXTURE_2D, tex ? tex : emptyTex_);
    glUniform1i(glGetUniformLocation(prog, "uTex"), 0);
    glBindVertexArray(quadVao_);
    glDrawElements(GL_TRIANGLES, 6, GL_UNSIGNED_SHORT, nullptr);
}

void Renderer::drawMesh(GLuint vao, int indexCount, const Mat4& model, GLuint tex, int eye, int stereo,
                        bool external, float /*roundRadius*/, const QuadFrame& /*approx*/) {
    GLuint prog = external ? progMeshExt_ : progMesh_;
    glUseProgram(prog);
    Mat4 mvp = viewProj_ * model;
    glUniformMatrix4fv(glGetUniformLocation(prog, "uMVP"), 1, GL_FALSE, mvp.m);

    UvXform uv;
    if (stereo == 1) {           // SBS: 左半 / 右半
        uv.uScale = 0.5f;
        uv.uOff = (eye == 0) ? 0.f : 0.5f;
    } else if (stereo == 2) {    // TB: 上半 / 下半
        uv.vScale = 0.5f;
        uv.vOff = (eye == 0) ? 0.5f : 0.f;
    }
    glUniform2f(glGetUniformLocation(prog, "uUvOffset"), uv.uOff, uv.vOff);
    glUniform2f(glGetUniformLocation(prog, "uUvScale"), uv.uScale, uv.vScale);
    glUniform4f(glGetUniformLocation(prog, "uTint"), 1.f, 1.f, 1.f, 1.f);
    if (!external) {
        glUniform1i(glGetUniformLocation(prog, "uUseTex"), 1);
        glUniform1f(glGetUniformLocation(prog, "uRound"), 0.f);
        glUniform1f(glGetUniformLocation(prog, "uHighlight"), 0.f);
        glUniform2f(glGetUniformLocation(prog, "uSize"), 1.f, 1.f);
    }
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(external ? GL_TEXTURE_EXTERNAL_OES : GL_TEXTURE_2D, tex ? tex : emptyTex_);
    glUniform1i(glGetUniformLocation(prog, "uTex"), 0);
    glBindVertexArray(vao);
    glDrawElements(GL_TRIANGLES, indexCount, GL_UNSIGNED_SHORT, nullptr);
    // 注意：球体使用 GL_UNSIGNED_INT 索引，由调用方区分——见 draw() 内联实现
}

void Renderer::drawPointer(const AimRay& aim, const Vec3& headPos) {
    if (!aim.valid) return;
    Vec3 dir = aim.dir.normalized();
    float len = 2.6f;
    Vec3 origin = aim.origin;
    // 光束：长轴沿射线方向，短轴取“朝向头显”的方向，避免变成一根横线
    Vec3 toHead = (headPos - origin).normalized();
    Vec3 width = dir.cross(toHead);
    if (width.length() < 1e-3f) width = Vec3{1, 0, 0};
    width = width.normalized();
    QuadFrame f;
    f.center = origin + dir * (len * 0.5f);
    f.right = dir;
    f.up = width;
    f.normal = f.right.cross(f.up).normalized();
    f.hw = len * 0.5f;
    f.hh = 0.0035f;
    drawQuad(f, 0, false, 0.45f, 0.78f, 1.0f, 0.5f, 0.f, 0.f, false, UvXform{});
    // 命中点光点
    QuadFrame dot;
    dot.center = origin + dir * len;
    dot.normal = -toHead;
    dot.right = width;
    dot.up = dot.normal.cross(dot.right).normalized();
    dot.hw = 0.015f;
    dot.hh = 0.015f;
    drawQuad(dot, 0, false, 0.8f, 0.95f, 1.0f, 0.9f, 0.f, 0.4f, false, UvXform{});
}

void Renderer::draw(const SceneState& state, const Mat4& view, const Mat4& proj,
                    const Vec3& headPos, int eye, int viewportW, int viewportH,
                    const AimRay& aim, Interaction* interaction) {
    glViewport(0, 0, viewportW, viewportH);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    glDisable(GL_CULL_FACE);
    glClearColor(0.01f, 0.012f, 0.02f, 1.f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

    viewProj_ = proj * view;
    drawSky(viewProj_.inverse(), 1.0f);
    drawFloor(view, proj, headPos);

    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    // ---- 卡片货架 ----
    if (state.mode == 0 || state.mode == 2) {
        int count = (int)state.items.size();
        auto frames = cardFrames(state, count);
        for (int i = 0; i < count; ++i) {
            const auto& it = state.items[i];
            const auto& fr = frames[i];
            bool hover = (i == state.hoverItem);
            if (i == state.focus) {
                QuadFrame glow = fr;
                glow.hw *= 1.06f;
                glow.hh *= 1.04f;
                glow.center = fr.center - fr.normal * 0.01f;   // 光晕在卡片之后
                drawQuad(glow, 0, false, 0.20f, 0.60f, 1.0f, 0.85f, 0.03f, 1.0f, false, UvXform{});
            }
            drawQuad(fr, texForId(it.posterId), true, 1, 1, 1, 1, 0.018f, hover ? 0.9f : 0.f, false, UvXform{});
            if (i == state.focus && it.labelId) {
                QuadFrame lf;
                lf.center = fr.center + Vec3(0, -fr.hh - 0.075f, 0.005f);
                lf.normal = fr.normal;
                lf.right = fr.right;
                lf.up = fr.up;
                lf.hw = 0.30f;
                lf.hh = 0.048f;
                drawQuad(lf, texForId(it.labelId), true, 1, 1, 1, 1, 0.012f, 0.f, false, UvXform{});
            }
        }
    }

    // ---- 工具栏（各模式都在）----
    for (int i = 0; i < 5; ++i) {
        if (state.buttonIds[i] == 0) continue;
        QuadFrame bf = buttonFrame(i);
        bool hover = (i == state.hoverButton);
        drawQuad(bf, 0, false, 0.06f, 0.09f, 0.14f, 0.92f, 0.03f, 0.f, false, UvXform{});
        QuadFrame inner = bf;
        inner.hw *= 0.74f;
        inner.hh *= 0.74f;
        drawQuad(inner, texForId(state.buttonIds[i]), true, 1, 1, 1, 1, 0.02f, hover ? 1.0f : 0.f,
                 false, UvXform{});
    }

    // ---- 视频幕 ----
    if (state.mode == 1) {
        Mat4 model;
        GLuint vao = arcVao_;
        int idxCount = arcIndexCount_;
        GLuint tex = texForId(state.screenTexId);
        bool ext = state.screenExternal;
        if (state.projection == 0) {
            QuadFrame sf = screenFrame(state);
            float chord = 2.f * std::sin(0.45f);
            float sx = (sf.hw * 2.f) / chord;
            float sy = sf.hh * 2.f * 0.5f;
            model = Mat4::translate({0.f, kCardElevation, -state.distance}) *
                    Mat4::scale(sx, sy, sx);
        } else {
            float radius = state.distance;
            GLuint svao = (state.projection == 1) ? domeVao_ : sphereVao_;
            int scount = (state.projection == 1) ? domeIndexCount_ : sphereIndexCount_;
            model = Mat4::translate({0.f, kCardElevation, 0.f}) * Mat4::scale(radius, radius, radius);
            vao = svao;
            idxCount = scount;
            // 球体使用 32 位索引
            GLuint prog = ext ? progMeshExt_ : progMesh_;
            glUseProgram(prog);
            Mat4 mvp = viewProj_ * model;
            glUniformMatrix4fv(glGetUniformLocation(prog, "uMVP"), 1, GL_FALSE, mvp.m);
            UvXform uv;
            if (state.stereo == 1) { uv.uScale = 0.5f; uv.uOff = (eye == 0) ? 0.f : 0.5f; }
            else if (state.stereo == 2) { uv.vScale = 0.5f; uv.vOff = (eye == 0) ? 0.5f : 0.f; }
            glUniform2f(glGetUniformLocation(prog, "uUvOffset"), uv.uOff, uv.vOff);
            glUniform2f(glGetUniformLocation(prog, "uUvScale"), uv.uScale, uv.vScale);
            glUniform4f(glGetUniformLocation(prog, "uTint"), 1, 1, 1, 1);
            if (!ext) {
                glUniform1i(glGetUniformLocation(prog, "uUseTex"), 1);
                glUniform1f(glGetUniformLocation(prog, "uRound"), 0.f);
                glUniform1f(glGetUniformLocation(prog, "uHighlight"), 0.f);
                glUniform2f(glGetUniformLocation(prog, "uSize"), 1.f, 1.f);
            }
            glActiveTexture(GL_TEXTURE0);
            glBindTexture(ext ? GL_TEXTURE_EXTERNAL_OES : GL_TEXTURE_2D, tex ? tex : emptyTex_);
            glUniform1i(glGetUniformLocation(prog, "uTex"), 0);
            glBindVertexArray(vao);
            glDrawElements(GL_TRIANGLES, idxCount, GL_UNSIGNED_INT, nullptr);
            glBindVertexArray(0);
            glEnable(GL_BLEND);
            glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        }
        if (state.projection == 0) {
            drawMesh(vao, idxCount, model, tex, eye, state.stereo, ext, 0.f, QuadFrame{});
        }
    }

    // ---- 指针 / HUD ----
    if (state.mode != 1) {
        drawPointer(aim, headPos);
    }
    if (state.hudId) {
        Vec3 right = {view.m[0], view.m[4], view.m[8]};
        Vec3 up = {view.m[1], view.m[5], view.m[9]};
        Vec3 fwd = {-view.m[2], -view.m[6], -view.m[10]};
        QuadFrame hf;
        hf.center = headPos + fwd * 0.9f + up * (-0.32f) + right * (-0.44f);
        hf.normal = -fwd;
        hf.right = right;
        hf.up = up;
        hf.hw = 0.34f;
        hf.hh = 0.05f;
        drawQuad(hf, texForId(state.hudId), true, 1, 1, 1, 0.92f, 0.01f, 0.f, false, UvXform{});
    }

    // ---- 淡入淡出 ----
    if (state.fade < 0.999f) {
        Vec3 right = {view.m[0], view.m[4], view.m[8]};
        Vec3 up = {view.m[1], view.m[5], view.m[9]};
        Vec3 fwd = {-view.m[2], -view.m[6], -view.m[10]};
        QuadFrame ff;
        ff.center = headPos + fwd * 0.35f;
        ff.normal = -fwd;
        ff.right = right;
        ff.up = up;
        ff.hw = 1.2f;
        ff.hh = 0.9f;
        drawQuad(ff, 0, false, 0, 0, 0, 1.f - state.fade, 0.f, 0.f, false, UvXform{});
    }

    glDisable(GL_BLEND);
    glBindVertexArray(0);
    if (interaction) { *interaction = Interaction{}; }
}

}  // namespace av
