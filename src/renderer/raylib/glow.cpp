#include "gl.hpp"
#include "glow.hpp"
#include <rlgl.h>
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace renderer {

namespace {

constexpr int kSamples  = 4;   // as the window
constexpr int kMaxWaves = 8;
constexpr int kFormat   = GL_R11F_G11F_B10F;   // half the size of 16 bit floats, which matters at 4K

const char* kVS = R"(#version 330
out vec2 uv;
void main() {
    uv = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
    gl_Position = vec4(uv*2.0 - 1.0, 0.0, 1.0);
}
)";

// Only what is brighter than white glows.
const char* kBright = R"(#version 330
in vec2 uv;
uniform sampler2D tex;
out vec4 o;
vec3 over(vec2 p) { vec3 c = max(texture(tex, p).rgb - 1.0, 0.0); return c/(1.0 + 0.02*max(c.r, max(c.g, c.b))); }
void main() {
    vec2 t = 1.0/vec2(textureSize(tex, 0));
    o = vec4(0.25*(over(uv + t*vec2(-1, -1)) + over(uv + t*vec2(1, -1)) + over(uv + t*vec2(-1, 1)) + over(uv + t*vec2(1, 1))), 1.0);
}
)";

// The two halves of a dual filter blur.
const char* kShrink = R"(#version 330
in vec2 uv;
uniform sampler2D tex;
out vec4 o;
void main() {
    vec2 t = 1.0/vec2(textureSize(tex, 0));
    o = (texture(tex, uv)*4.0 + texture(tex, uv + t*vec2(-1, -1)) + texture(tex, uv + t*vec2(1, -1))
       + texture(tex, uv + t*vec2(-1, 1)) + texture(tex, uv + t*vec2(1, 1)))/8.0;
}
)";
const char* kGrow = R"(#version 330
in vec2 uv;
uniform sampler2D tex;     // the next smaller level, already gathered
uniform sampler2D same;    // this level
uniform float keep;
out vec4 o;
void main() {
    vec2 t = 0.5/vec2(textureSize(tex, 0));
    vec4 s = texture(tex, uv + t*vec2(-2, 0)) + texture(tex, uv + t*vec2(2, 0)) + texture(tex, uv + t*vec2(0, -2)) + texture(tex, uv + t*vec2(0, 2))
           + 2.0*(texture(tex, uv + t*vec2(-1, -1)) + texture(tex, uv + t*vec2(1, -1)) + texture(tex, uv + t*vec2(-1, 1)) + texture(tex, uv + t*vec2(1, 1)));
    o = texture(same, uv) + s*(keep/12.0);
}
)";

const char* kFinal = R"(#version 330
in vec2 uv;
uniform sampler2D tex;
uniform sampler2D glow;
uniform vec3 eye, ahead, right, up;   // right and up reach the edges of the picture
uniform vec4 wave[8];                 // centre (view), radius
uniform float power[8];
uniform int waves;
uniform float dim;
out vec4 o;

// How far a blast wave shifts what is behind it: hardest just inside its rim, and less
// the smaller it is on screen.
vec2 bend(vec3 ray) {
    vec2 s = vec2(0.0);
    for (int i = 0; i < waves; ++i) {
        vec3 c = wave[i].xyz - eye;
        float along = dot(c, ray), R = wave[i].w;
        if (along < 0.0 || dot(c, c) < R*R) continue;
        vec3 off = ray*along - c;
        float b = length(off), x = (R - b)/R;
        if (x < 0.0 || x > 0.5) continue;
        s += vec2(dot(off, right)/dot(right, right), dot(off, up)/dot(up, up))/b*length(up)
             *power[i]*min(1.0, R/(along*length(up)))*smoothstep(0.0, 0.05, x)*exp(-x*11.0);
    }
    return s;
}

void main() {
    vec2 q = uv*2.0 - 1.0, s = waves > 0 ? bend(normalize(ahead + right*q.x + up*q.y)) : vec2(0.0);
    vec3 c = dot(s, s) > 1e-9 ? vec3(texture(tex, uv - s*0.94).r, texture(tex, uv - s).g, texture(tex, uv - s*1.06).b)
                              : texelFetch(tex, ivec2(gl_FragCoord.xy), 0).rgb;
    vec3 g = texture(glow, uv - s).rgb;
    c = c*dim + g*0.17;
    // Past full brightness a colour burns out toward white.
    float m = max(c.r, max(c.g, c.b));
    if (m > 1.0) c = mix(c/m, vec3(1.0), 1.0 - 1.0/(1.0 + 0.16*(m - 1.0)));
    // The glow fades over so many pixels that 8 bits would show as bands.
    float n = fract(52.9829189*fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715)))) - 0.5;
    if (g.r > 0.0005) c += n/255.0;
    o = vec4(c, 1.0);
}
)";

unsigned program(const char* fs) {
    const unsigned p = rlLoadShaderCode(kVS, fs);
    if (p == 0) std::fprintf(stderr, "raylib: glow shader failed to compile\n");
    return p;
}

void setInt(unsigned p, const char* name, int v) { rlSetUniform(rlGetLocationUniform(p, name), &v, RL_SHADER_UNIFORM_INT, 1); }
void setFloat(unsigned p, const char* name, float v) { rlSetUniform(rlGetLocationUniform(p, name), &v, RL_SHADER_UNIFORM_FLOAT, 1); }
void setVec3(unsigned p, const char* name, const RVec3& v) { rlSetUniform(rlGetLocationUniform(p, name), &v, RL_SHADER_UNIFORM_VEC3, 1); }

// The scene's multisampled buffers are the one thing rlgl has no call for, and
// Windows' GL library only exports what GL 1.1 had.
struct Renderbuffers {
#ifdef _WIN32
    void (APIENTRY* gen)(GLsizei, GLuint*) = (decltype(gen))(void*)wglGetProcAddress("glGenRenderbuffers");
    void (APIENTRY* del)(GLsizei, const GLuint*) = (decltype(del))(void*)wglGetProcAddress("glDeleteRenderbuffers");
    void (APIENTRY* bind)(GLenum, GLuint) = (decltype(bind))(void*)wglGetProcAddress("glBindRenderbuffer");
    void (APIENTRY* storage)(GLenum, GLsizei, GLenum, GLsizei, GLsizei) = (decltype(storage))(void*)wglGetProcAddress("glRenderbufferStorageMultisample");
#else
    decltype(&glGenRenderbuffers)               gen     = &glGenRenderbuffers;
    decltype(&glDeleteRenderbuffers)            del     = &glDeleteRenderbuffers;
    decltype(&glBindRenderbuffer)               bind    = &glBindRenderbuffer;
    decltype(&glRenderbufferStorageMultisample) storage = &glRenderbufferStorageMultisample;
#endif
};
const Renderbuffers& renderbuffers() { static const Renderbuffers r; return r; }

unsigned renderbuffer(int w, int h, GLenum format) {
    unsigned id = 0;
    renderbuffers().gen(1, &id);
    renderbuffers().bind(GL_RENDERBUFFER, id);
    renderbuffers().storage(GL_RENDERBUFFER, kSamples, format, w, h);
    renderbuffers().bind(GL_RENDERBUFFER, 0);
    return id;
}

} // namespace

void Glow::Init() {
    vao_    = rlLoadVertexArray();
    bright_ = program(kBright);
    shrink_ = program(kShrink);
    grow_   = program(kGrow);
    final_  = program(kFinal);
}

void Glow::Shutdown() {
    release();
    for (unsigned p : { bright_, shrink_, grow_, final_ }) if (p) rlUnloadShaderProgram(p);
    if (vao_) rlUnloadVertexArray(vao_);
}

void Glow::release() {
    if (!fbo_) return;
    rlUnloadFramebuffer(fbo_);   // takes the depth buffer with it
    renderbuffers().del(1, &color_);
    auto drop = [](Target& t) { rlUnloadTexture(t.tex); rlUnloadFramebuffer(t.fbo); t = {}; };
    drop(scene_);
    for (Target& t : down_) drop(t);
    for (Target& t : up_) drop(t);
    fbo_ = color_ = depth_ = 0;
}

void Glow::resize(int w, int h) {
    if (w == w_ && h == h_ && fbo_) return;
    release();
    w_ = w;
    h_ = h;
    color_ = renderbuffer(w, h, kFormat);
    depth_ = renderbuffer(w, h, GL_DEPTH_COMPONENT24);
    fbo_   = rlLoadFramebuffer();
    rlFramebufferAttach(fbo_, color_, RL_ATTACHMENT_COLOR_CHANNEL0, RL_ATTACHMENT_RENDERBUFFER, 0);
    rlFramebufferAttach(fbo_, depth_, RL_ATTACHMENT_DEPTH, RL_ATTACHMENT_RENDERBUFFER, 0);

    auto target = [](int tw, int th) {
        Target t{ rlLoadFramebuffer(), 0, tw, th };
        glGenTextures(1, &t.tex);
        glBindTexture(GL_TEXTURE_2D, t.tex);
        glTexImage2D(GL_TEXTURE_2D, 0, kFormat, tw, th, 0, GL_RGB, GL_FLOAT, nullptr);
        for (int wrap : { RL_TEXTURE_WRAP_S, RL_TEXTURE_WRAP_T }) rlTextureParameters(t.tex, wrap, RL_TEXTURE_WRAP_CLAMP);
        for (int filter : { RL_TEXTURE_MIN_FILTER, RL_TEXTURE_MAG_FILTER }) rlTextureParameters(t.tex, filter, RL_TEXTURE_FILTER_LINEAR);
        rlFramebufferAttach(t.fbo, t.tex, RL_ATTACHMENT_COLOR_CHANNEL0, RL_ATTACHMENT_TEXTURE2D, 0);
        return t;
    };
    scene_ = target(w, h);
    for (int i = 0; i < kLevels; ++i) {
        const int tw = std::max(w >> (i + 1), 1), th = std::max(h >> (i + 1), 1);
        down_[i] = target(tw, th);
        up_[i]   = target(tw, th);
    }
}

void Glow::Begin() {
    rlDrawRenderBatchActive();
    GLint view[4], bound = 0;
    glGetIntegerv(GL_VIEWPORT, view);
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &bound);
    window_ = (unsigned)bound;
    if (view[2] < 1 || view[3] < 1) return;   // minimised
    resize(view[2], view[3]);
    rlEnableFramebuffer(fbo_);
    rlClearColor(0, 0, 0, 255);
    rlClearScreenBuffers();
    on_ = true;
}

void Glow::pass(const Target& to, unsigned program, unsigned tex) {
    rlEnableFramebuffer(to.fbo);
    rlViewport(0, 0, to.w, to.h);
    rlEnableShader(program);
    rlActiveTextureSlot(0);
    rlEnableTexture(tex);
    setInt(program, "tex", 0);
    rlDrawVertexArray(0, 3);
}

void Glow::End(const ExplosionFrame& f, const RCamera& cam) {
    if (!on_) return;
    on_ = false;
    rlDrawRenderBatchActive();
    rlBindFramebuffer(RL_READ_FRAMEBUFFER, fbo_);
    rlBindFramebuffer(RL_DRAW_FRAMEBUFFER, scene_.fbo);
    rlBlitFramebuffer(0, 0, w_, h_, 0, 0, w_, h_, GL_COLOR_BUFFER_BIT);

    rlDisableDepthTest();
    rlDisableColorBlend();
    rlEnableVertexArray(vao_);
    pass(down_[0], bright_, scene_.tex);
    for (int i = 1; i < kLevels; ++i) pass(down_[i], shrink_, down_[i - 1].tex);
    for (int i = kLevels - 2; i >= 0; --i) {
        rlEnableShader(grow_);
        setInt(grow_, "same", 1);
        setFloat(grow_, "keep", 0.9f);
        rlActiveTextureSlot(1);
        rlEnableTexture(down_[i].tex);
        pass(up_[i], grow_, i == kLevels - 2 ? down_[i + 1].tex : up_[i + 1].tex);
    }

    rlEnableShader(final_);
    const RVec3 ahead = rmath::normalize(rmath::sub(cam.target, cam.position));
    const RVec3 right = rmath::normalize(rmath::cross(ahead, cam.up));
    const float tall  = std::tan(cam.fovy * 0.00872665f);
    setVec3(final_, "eye", cam.position);
    setVec3(final_, "ahead", ahead);
    setVec3(final_, "right", rmath::scaled(right, tall * (float)w_ / (float)h_));
    setVec3(final_, "up", rmath::scaled(rmath::cross(right, ahead), tall));
    float wave[kMaxWaves][4], power[kMaxWaves];
    const int n = std::min((int)f.waves.size(), kMaxWaves);
    for (int i = 0; i < n; ++i) {
        const ExplosionFrame::Wave& w = f.waves[i];
        wave[i][0] = w.center.x; wave[i][1] = w.center.y; wave[i][2] = w.center.z; wave[i][3] = w.radius;
        power[i] = 0.04f * w.power;
    }
    if (n) {
        rlSetUniform(rlGetLocationUniform(final_, "wave"), wave, RL_SHADER_UNIFORM_VEC4, n);
        rlSetUniform(rlGetLocationUniform(final_, "power"), power, RL_SHADER_UNIFORM_FLOAT, n);
    }
    setInt(final_, "waves", n);
    setFloat(final_, "dim", f.dim);
    setInt(final_, "glow", 1);
    rlActiveTextureSlot(1);
    rlEnableTexture(up_[0].tex);
    pass({ window_, 0, w_, h_ }, final_, scene_.tex);

    rlActiveTextureSlot(1);
    rlDisableTexture();
    rlActiveTextureSlot(0);
    rlDisableTexture();
    rlDisableVertexArray();
    rlDisableShader();
    rlEnableColorBlend();
}

}
