#pragma once

#include "../mesh.hpp"
#include "../rmath.hpp"
#include "../scene.hpp"
#include <cstddef>
#include <cstdint>
#include <vector>

// The raylib backend's 3D pipeline: everything is drawn as lines. A solid mesh
// is reduced to its outline (FeatureEdges) and drawn "hidden-line": its
// triangles are first filled in the background colour, pushed slightly back in
// depth, so whatever is behind the surface is hidden and only its visible edges
// show. Transparent meshes (the plume) draw just their edges. The shader
// writes its own log-scale depth (see wire.cpp) so the Earth's horizon and an
// 11 m rocket share one depth buffer.
//
// Resources and state go through rlgl; the only raw GL calls are the few GL 1.1
// entry points rlgl doesn't wrap (line draws and 32-bit index draws), which
// every platform's GL library exports. They come from gl.hpp.

namespace renderer::wire {

// A mesh on the GPU. One vertex buffer (the Vertex layout from mesh.hpp) and one
// index buffer holding the fill triangles followed by the edge lines.
struct GpuMesh {
    unsigned vao = 0, vbo = 0, ebo = 0;
    int  tris  = 0;           // triangle index count, at the start of ebo
    int  lines = 0;           // line index count, right after the triangles
    bool ownsEbo = true;      // false when ebo is shared (the Earth chunks)
};

GpuMesh Upload(const std::vector<Vertex>& verts, const std::vector<uint32_t>& tris,
               const std::vector<uint32_t>& lines);
// Upload vertices that index into an existing buffer from UploadIndices().
GpuMesh UploadShared(const std::vector<Vertex>& verts, unsigned ebo, int tris, int lines);
unsigned UploadIndices(const std::vector<uint32_t>& tris, const std::vector<uint32_t>& lines);
void     Destroy(GpuMesh& m);
void     DestroyIndices(unsigned ebo);

// The outline of a triangle mesh, as pairs of vertex indices: open borders and
// creases, plus edges between flat triangles unless they are the diagonal that
// splits a quad (so a flat cap shows its rim, not its fan).
std::vector<uint32_t> FeatureEdges(const Mesh& m);

// Shared shader source: the log depth every program must write to fit into the scene
// (metres in), and the light of burning gas on a surface.
inline constexpr const char* kDepthGlsl = R"(
float logDepth(float d) { return log2(1.0 + d)*(1.0/log2(1.0 + 1e12)); }
)";
inline constexpr const char* kFireLightGlsl = R"(
uniform vec4 lampAt[8];      // xyz: centre (view), w: size
uniform vec3 lampColor[8];
uniform int lamps;
vec3 firelight(vec3 p, vec3 n) {
    vec3 sum = vec3(0.0);
    for (int i = 0; i < lamps; ++i) {
        vec3 to = lampAt[i].xyz - p;
        float d2 = dot(to, to), s2 = lampAt[i].w*lampAt[i].w;
        sum += lampColor[i]*(s2/(d2 + 0.5*s2)*max(0.75*dot(n, to)/sqrt(d2 + 1e-12) + 0.25, 0.0));
    }
    return sum;
}
)";
inline constexpr int kMaxLamps = 8;
int  SendLamps(unsigned program, const std::vector<ExplosionFrame::Light>& lights);   // returns how many
void SetMatrix(int loc, const RMat4& m);

// Per-draw colouring.
struct Shading {
    RColor tint = kWhite;       // multiplies the vertex colour
    // Aerodynamic heating: edges whose normal faces `heatDir` (the direction of
    // travel, view space) glow by `heat` in [0, 1]. 0 = off.
    RVec3  heatDir { 0, 0, 1 };
    float  heat = 0.0f;
    // Fade edges whose surface faces away from `eye` (view space) toward the
    // horizon. Needs vertex normals that point out of the surface.
    bool   grazeFade = false;
    RVec3  eye { 0, 0, 0 };
    // Sunlight: edges whose surface faces away from `light` (unit, view space)
    // dim to `night` of their colour. 0 = unlit.
    RVec3  light { 0, 1, 0 };
    float  night = 0.0f;
    float  gain = 1.0f;         // brightness of the tint, over 1 glows (see glow.hpp)
};

class Pipeline {
public:
    void Init();              // after the window (GL context) exists
    void Shutdown();

    // Per frame, inside BeginMode3D: the camera's projection * view.
    void Begin(const RMat4& viewProj, RColor background);
    // Unbind everything so raylib's own drawing starts clean. Call before EndMode3D.
    void End();
    // Rotate the streamed line buffers. Call once per frame after the swap.
    void NextFrame();

    // Hidden-line occluder: the mesh's triangles in the background colour, or in
    // `color` when it isn't fully transparent (a solid shape, see-through below 255). `s` shades it like
    // Edges(), except that `color` replaces the tint.
    void Fill(const GpuMesh& m, const RMat4& model, RColor color = { 0, 0, 0, 0 }, const Shading& s = {});
    // The mesh's outline. Blend mode and depth writes are left to the caller.
    void Edges(const GpuMesh& m, const RMat4& model, const Shading& s);
    // Transient view-space line list (pairs), streamed to the GPU.
    void Lines(const LineVertex* v, size_t count, float gain = 1.0f);

    // The light and blast waves on everything drawn until the next call, null for none.
    void SetExplosions(const ExplosionFrame* f);

    // Call before drawing with another program, so the next draw here sets its state again.
    void Pause() { use(Mode::None); }
    const RMat4& ViewProj() const { return viewProj_; }

private:
    enum class Mode { None, Fill, Edges, Lines };
    void use(Mode m);
    void setMatrices(const RMat4& model);
    void setLamps(int n);
    void setShading(const Shading& s, const float* fill);

    // Streamed lines go to a different buffer each frame, so a frame never
    // writes into one the GPU may still be reading.
    static constexpr int kStreamSlots = 3;
    struct Stream { unsigned vao = 0, vbo = 0; size_t capacity = 0, used = 0; };
    Stream streams_[kStreamSlots];
    int    slot_ = 0;

    unsigned prog_ = 0;
    int locMvp_ = -1, locModel_ = -1, locTint_ = -1, locFill_ = -1,
        locHeat_ = -1, locGraze_ = -1, locLight_ = -1, locLamps_ = -1;
    int lamps_ = 0, lampsSent_ = 0;

    Mode  mode_ = Mode::None;
    RMat4 viewProj_ = rmath::identity();
    float bg_[4] = { 0, 0, 0, 1 };
    // Last uniform values sent, so unchanged ones aren't re-sent every draw.
    float tint_[4] = {}, fill_[4] = {}, heat_[4] = {}, graze_[4] = {}, light_[4] = {};
};

}
