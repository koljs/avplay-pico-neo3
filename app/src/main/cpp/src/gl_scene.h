#pragma once
#include <GLES3/gl3.h>
#include <GLES2/gl2ext.h>
#include <vector>

#include "app.h"
#include "math3d.h"

namespace av {

// 沉浸式场景渲染器：环境天空 / 地面网格 / 弧形卡片货架 / 视频弧幕 / 工具栏 / 射线指针 / HUD。
class Renderer {
public:
    bool init();
    void shutdown();

    // eye: 0=左眼, 1=右眼（mono 场景传 0）
    void draw(const SceneState& state, const Mat4& view, const Mat4& proj,
              const Vec3& headPos, int eye, int viewportW, int viewportH,
              const AimRay& aim, Interaction* interaction);

    static std::vector<QuadFrame> cardFrames(const SceneState& s, int count);
    static QuadFrame buttonFrame(int index);
    static QuadFrame screenFrame(const SceneState& s);
    static bool rayQuad(const AimRay& aim, const QuadFrame& q, float* outU, float* outV);

private:
    struct UvXform { float uScale = 1.f, vScale = 1.f, uOff = 0.f, vOff = 0.f; };

    void drawSky(const Mat4& invVP, float brightness);
    void drawFloor(const Mat4& view, const Mat4& proj, const Vec3& headPos);
    void drawQuad(const QuadFrame& f, GLuint tex, bool useTex, float r, float g, float b, float a,
                  float roundRadius, float highlight, bool external, const UvXform& uv);
    void drawMesh(GLuint vao, int indexCount, const Mat4& model, GLuint tex, int eye, int stereo,
                  bool external, float roundRadius, const QuadFrame& approx);
    void drawPointer(const AimRay& aim, const Vec3& headPos);

    GLuint progMesh_ = 0;
    GLuint progMeshExt_ = 0;
    GLuint progSky_ = 0;
    GLuint progFloor_ = 0;

    GLuint quadVao_ = 0, quadVbo_ = 0, quadIbo_ = 0;
    GLuint fullVao_ = 0, fullVbo_ = 0;
    GLuint arcVao_ = 0, arcVbo_ = 0, arcIbo_ = 0;
    GLuint sphereVao_ = 0, sphereVbo_ = 0, sphereIbo_ = 0;
    GLuint domeVao_ = 0, domeVbo_ = 0, domeIbo_ = 0;

    int arcIndexCount_ = 0;
    int sphereIndexCount_ = 0;
    int domeIndexCount_ = 0;

    GLuint emptyTex_ = 0;
    Mat4 viewProj_;
};

}  // namespace av
