#pragma once
// 场景状态：Kotlin 侧推送的 UI 描述 + native 侧渲染所需资源句柄
#include <GLES3/gl3.h>
#include <string>
#include <vector>

#include "math3d.h"

namespace av {

// 纹理注册表查询：id -> GL 纹理名（0 表示还没上传完）
GLuint texForId(int id);

struct SceneItem {
    int posterId = 0;    // 封面纹理 id
    int labelId = 0;     // 标题纹理 id
    bool selected = false;
    bool playable = true;
};

struct SceneState {
    int mode = 0;        // 0=home 1=player 2=browse 3=settings
    std::vector<SceneItem> items;
    int focus = 0;

    // 播放器
    int screenTexId = 0;
    bool screenExternal = false;   // true = GL_TEXTURE_EXTERNAL_OES (MediaCodec)
    float screenAspect = 16.f / 9.f;
    int projection = 0;            // 0=curved flat 1=dome180 2=sphere360
    int stereo = 0;                // 0=mono 1=sbs 2=tb
    bool playing = false;
    float distance = 3.0f;

    // HUD / 工具栏
    int hudId = 0;
    int buttonIds[5] = {0, 0, 0, 0, 0};
    int hoverItem = -1;
    int hoverButton = -1;
    float fade = 1.f;
    bool headTracking = true;
};

struct AimRay {
    bool valid = false;
    Vec3 origin;
    Vec3 dir;
};

struct Interaction {
    int item = -1;
    int button = -1;
};

struct QuadFrame {
    Vec3 center;
    Vec3 right;
    Vec3 up;
    Vec3 normal;
    float hw = 0.5f;
    float hh = 0.5f;
};

}  // namespace av
