#pragma once
#include <raylib.h>
#include <vector>
#include "../render_backend.hpp"
#include "coastline.hpp"
#include "earth.hpp"
#include "explosion.hpp"
#include "glow.hpp"
#include "ground.hpp"
#include "hud.hpp"
#include "models.hpp"
#include "sky.hpp"
#include "wire.hpp"

namespace renderer {

// Lightweight raylib backend (`make`): no bgfx, no textures. Every solid is drawn as
// its hidden-line outline (wire.hpp), the Earth as an LOD grid over a solid, smooth
// sphere (earth.hpp), the sun and moon where they really are (sky.hpp), and the overlays
// the renderer submits as lines are streamed straight to the GPU. Explosions have their
// own shaders (explosion.hpp) and may be brighter than white (glow.hpp).
// Styled after aircraft displays (theme.hpp, hud.hpp).
class RaylibBackend : public RenderBackend {
public:
    void Init(int width, int height, const char* title) override;
    void Shutdown() override;
    bool ShouldClose() const override;

    FrameInput PollInput() override;
    float  FrameTime() const override;
    double Time() const override;

    TextureHandle LoadTexture(const char* path) override;
    MeshHandle    CreateMesh(const Mesh& m) override;
    void          DestroyMesh(MeshHandle h) override;

    void BeginFrame(RColor clear) override;
    void EndFrame() override;
    void SetClipPlanes(float near_plane, float far_plane) override;
    void Begin3D(const RCamera& cam) override;
    void End3D() override;

    ScreenPoint WorldToScreen(const RVec3& viewPos) const override;
    int ScreenWidth() const override;
    int ScreenHeight() const override;

    void DrawModel(MeshHandle h, const RMat4& model, const Material& mat) override;
    void DrawLines(const LineVertex* v, size_t count, float width, bool on_top) override;
    void DrawRocket(const RocketFrame& f) override;
    void DrawEarth(const EarthFrame& f) override;
    void SetExplosions(const ExplosionFrame& f) override;
    void DrawExplosions(const ExplosionFrame& f) override;
    void DrawSky(const SkyFrame& f) override;
    void DrawLabel(const RVec3& pos, const char* text, RColor c, bool left) override;

    void DrawRect(int x, int y, int w, int h, RColor c) override;
    void DrawRectLines(int x, int y, int w, int h, RColor c) override;
    void DrawText(const char* text, int x, int y, int font_size, RColor c) override;
    void DrawFPS(int x, int y) override;
    bool DrawHud(const HudFrame& hud) override;

private:
    wire::Pipeline             wire_;
    std::vector<wire::GpuMesh> meshes_;     // handle = index + 1
    std::vector<::Texture2D>   textures_;   // handle = index + 1 (unused by this backend's scene)

    RColor clear_ = kBlack;   // background, which is also the hidden-line fill colour

    // Aerodynamic heating for the rocket being drawn, applied to lit meshes
    // (set by DrawRocket around its hull draws).
    RVec3 heatDir_ { 0, 0, 1 };
    float heat_ = 0.0f;

    std::vector<LineVertex> remapped_;   // DrawLines input in the display palette
    std::vector<WorldLabel> labels_;     // 3D-anchored text for the HUD, per frame

    // Direction to the sun this frame (view space), once DrawSky has run.
    RVec3 sunDir_ { 0, 1, 0 };
    bool  haveSun_ = false;

    // Last camera handed to Begin3D, kept for the Earth's LOD and WorldToScreen.
    RCamera  cam_{};
    Camera3D cam3d_{};

    // Backend-owned scene objects.
    WireEarth   earth_;
    Sky         sky_;
    Coastline   coast_;
    GroundMarks ground_;
    RocketModel rocket_;
    ExplosionModel explosion_;
    Glow        glow_;
    const ExplosionFrame* blasts_ = nullptr;   // this frame's, null when nothing is exploding
    DisplayHud  hud_;
};

}
