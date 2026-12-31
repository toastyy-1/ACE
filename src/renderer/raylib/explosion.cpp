#include "gl.hpp"
#include "explosion.hpp"
#include "../geometry.hpp"
#include <rlgl.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

namespace renderer {

namespace {

const char* kNoise = R"(
// Rounded lumps with sharp creases between them, 0 in a crease to about 1.
float puff(vec3 p) { return abs(dot(sin(p), cos(p.yzx)))*0.8; }
const mat3 kTurn = mat3(0.00, 0.80, 0.60, -0.80, 0.36, -0.48, -0.60, -0.48, 0.64);

vec3 fire(float h) {
    vec3 c = mix(vec3(0.0), vec3(0.26, 0.035, 0.01), smoothstep(0.02, 0.20, h));
    c = mix(c, vec3(0.85, 0.20, 0.03), smoothstep(0.16, 0.36, h));
    c = mix(c, vec3(1.0, 0.44, 0.07),  smoothstep(0.32, 0.54, h));
    c = mix(c, vec3(1.0, 0.70, 0.24),  smoothstep(0.52, 0.76, h));
    c = mix(c, vec3(1.0, 0.92, 0.74),  smoothstep(0.78, 1.0, h));
    return c*(1.0 + 1.0*smoothstep(0.35, 0.7, h) + 6.0*smoothstep(0.72, 1.15, h));   // over 1 glows
}
)";

// Billows: a sphere pushed out into lumps. The lumps drift away from the middle of the
// fire, so the skin looks like it rolls over.
const char* kGasVS = R"(
layout(location = 0) in vec3 ball;
layout(location = 1) in vec4 place;    // centre (view), radius
layout(location = 2) in vec4 inside;   // way to the middle of the fire, heat
layout(location = 3) in vec4 look;     // seed, roll, burnt, dust
uniform mat4 mvp;
uniform vec3 up;
out vec3 lump;      // where on the billow, for the noise
out vec3 dome;
out vec3 at;
out vec3 corner;    // barycentric
flat out vec3 inward;
flat out vec4 state;   // heat, burnt, dust, size
void main() {
    lump = ball*1.9 + vec3(look.x, look.x*1.7, look.x*0.6) + inside.xyz*look.y;
    float a = puff(lump), b = puff(kTurn*lump*2.3);
    vec3 p = ball*(0.74 + 0.42*a + 0.16*b);
    p -= up*dot(p, up)*0.45*look.w;    // dust lies flat
    at = place.xyz + p*place.w;
    dome = ball;
    inward = inside.xyz;
    state = vec4(inside.w, look.z, look.w, place.w);
    corner = vec3(equal(ivec3(gl_VertexID % 3), ivec3(0, 1, 2)));
    gl_Position = mvp*vec4(at, 1.0);
    // Triangles are small, so the depth can be set here, and the GPU can skip hidden ones.
    gl_Position.z = (logDepth(max(gl_Position.w*1000.0, 0.0))*2.0 - 1.0)*gl_Position.w;
}
)";

const char* kGasFS = R"(
in vec3 lump;
in vec3 dome;
in vec3 at;
in vec3 corner;
flat in vec3 inward;
flat in vec4 state;
uniform vec3 eye;
uniform vec4 sun;     // direction, how much of it there is
out vec4 o;
void main() {
    float heat = state.x, burnt = state.y;
    float a = puff(lump), b = puff(kTurn*lump*2.3), c = puff(kTurn*kTurn*lump*5.1 + 0.7*b), d = puff(kTurn*lump.zxy*10.7 + c);
    float crust = 0.34*a + 0.29*b + 0.22*c + 0.15*d;    // height: 0 deep in a crease

    vec3 facet = normalize(cross(dFdx(at), dFdy(at)));
    vec3 view = normalize(eye - at);
    if (dot(facet, view) < 0.0) facet = -facet;
    vec3 n = normalize(facet*0.6 + dome*1.2 + (kTurn*vec3(c, d, b) - 0.35)*0.3);

    // The wire, as strong as there is room for it.
    vec3 w = fwidth(corner);
    vec3 e = smoothstep(vec3(0.0), w*1.35, corner);
    float room = 1.0 - smoothstep(0.08, 0.28, max(w.x, max(w.y, w.z)));
    float wire = (1.0 - min(e.x, min(e.y, e.z)))*room;

    // Burning through: the skin opens up in patches and leaves the wire, which then fades.
    float hold = 0.10 + 1.45*(0.55*a + 0.45*b);
    bool gone = hold < burnt*1.4;
    wire *= gone ? 1.0 - smoothstep(0.55, 1.0, burnt) : 1.0;
    if (gone && wire < 0.12) discard;

    // Fire shows in the creases and on the side facing the middle, soot sits on the lumps.
    float open = 1.0 - smoothstep(0.05, 0.62, crust);
    float inner = 0.5 + 0.5*dot(dome, inward);
    float h = heat*(0.44 + 0.78*open + 0.32*inner) - (1.0 - min(heat, 1.0))*0.45*smoothstep(0.10, 0.48, crust);
    h += 0.25*heat*smoothstep(0.12, 0.0, hold - burnt*1.4)*step(0.01, burnt);   // the edge of a hole
    vec3 glow = fire(max(h, 0.0));

    // Cold smoke is black with a wire that takes the light, like the rockets.
    vec3 light = vec3(0.26, 0.30, 0.38)*(1.0 + sun.w) + vec3(3.9, 3.6, 3.2)*max(0.12 + 0.88*dot(n, sun.xyz), 0.0)*sun.w;
    vec3 near = firelight(at, n);
    vec3 lit = light*(0.018 + 0.020*crust) + near*0.11;
    vec3 skin = glow + lit*(1.0 - smoothstep(0.15, 0.6, h));

    // The wire runs brighter than the skin, except where that is white already.
    vec3 line = fire(h*0.9 + 0.16*smoothstep(0.05, 0.3, h))*1.25 + (light*0.14 + 0.06 + near*0.22)*(1.0 - smoothstep(0.2, 0.6, h));
    line = mix(line, vec3(1.0, 0.42, 0.08)*1.1, smoothstep(0.75, 1.0, h));
    o = gone ? vec4(line, wire) : vec4(mix(skin, line, wire*0.75), 1.0);
}
)";

// Thin bubbles: all rim, with a wire.
const char* kShellVS = R"(
layout(location = 0) in vec3 ball;
uniform mat4 mvp;
uniform vec4 place;    // centre (view), radius
uniform vec4 axis;     // direction it is drawn out in, by how much
uniform vec4 look;     // power, heat, seed, 1 for gas
out vec3 dome;
out vec3 at;
out vec3 corner;
void main() {
    vec3 p = ball;
    if (look.w > 0.5) p *= 0.80 + 0.34*puff(ball*2.1 + look.z) + 0.10*puff(kTurn*ball*5.0 + look.z);
    p += axis.xyz*axis.w*(0.45 + 0.55*dot(ball, axis.xyz))*(0.6 + 0.4*dot(ball, axis.xyz));
    at = place.xyz + p*place.w;
    dome = ball;
    corner = vec3(equal(ivec3(gl_VertexID % 3), ivec3(0, 1, 2)));
    gl_Position = mvp*vec4(at, 1.0);
    gl_Position.z = (logDepth(max(gl_Position.w*1000.0, 0.0))*2.0 - 1.0)*gl_Position.w;
}
)";
const char* kShellFS = R"(
in vec3 dome;
in vec3 at;
in vec3 corner;
uniform vec3 eye;
uniform vec4 look;
out vec4 o;
void main() {
    vec3 facet = normalize(cross(dFdx(at), dFdy(at)));
    float rim = 1.0 - abs(dot(mix(facet, dome, look.w > 0.5 ? 0.35 : 1.0), normalize(eye - at)));
    vec3 w = fwidth(corner), e = smoothstep(vec3(0.0), w*1.3, corner);
    float wire = (1.0 - min(e.x, min(e.y, e.z)))*(1.0 - smoothstep(0.06, 0.30, max(w.x, max(w.y, w.z))));
    if (look.w > 0.5) {
        vec3 p = dome*3.1 + look.z;
        float veins = 1.0 - smoothstep(0.0, 0.34, puff(p + puff(kTurn*p*1.9)));
        float fine = 1.0 - smoothstep(0.0, 0.30, puff(kTurn*p*3.7 + veins));
        float body = 0.015 + 0.30*rim*rim*rim + rim*(0.30*veins + 0.16*fine);
        vec3 c = mix(vec3(0.30, 0.42, 1.0)*0.55, fire(look.y), smoothstep(0.05, 0.45, look.y));
        o = vec4(c*(body + 0.30*wire*(0.10 + rim))*look.x, 1.0);
    } else {
        o = vec4(vec3(0.62, 0.80, 1.0)*(pow(rim, 7.0)*0.55 + wire*(0.035 + 0.5*rim*rim*rim))*look.x, 1.0);
    }
}
)";

// Sparks, streamers and embers. Each works out its own flight from the burst's starting
// values and its number: thrown out, slowed by the air, pulled down, stopped by the ground.
const char* kSparksVS = R"(
uniform mat4 mvp;
uniform vec4 b[9];
uniform ivec2 parts;    // streamers, sparks
uniform int links;      // lines per streamer
out vec4 color;

uint seed;
float rnd() {
    seed = seed*747796405u + 2891336453u;
    uint x = ((seed >> ((seed >> 28u) + 4u)) ^ seed)*277803737u;
    return float((x >> 22u) ^ x)*(1.0/4294967296.0);
}
vec3 way() {
    float z = rnd()*2.0 - 1.0, a = rnd()*6.2831853, r = sqrt(max(1.0 - z*z, 0.0));
    return vec3(r*cos(a), z, r*sin(a));
}

void main() {
    vec3 at = b[0].xyz, v = b[1].xyz, kick = b[2].xyz, fall = b[3].xyz, up = b[4].xyz, vCore = b[5].xyz, core = b[6].xyz, axis = b[7].xyz;
    float age = b[0].w, R = b[1].w, life = b[2].w, g = b[3].w, height = b[4].w, air = b[5].w, focus = b[6].w, splash = b[7].w;
    int perStream = links*2, line, link;
    bool stream = gl_VertexID < parts.x*perStream;
    int rest = gl_VertexID - parts.x*perStream;
    if (stream) { line = gl_VertexID/perStream; link = (gl_VertexID % perStream + 1)/2; }
    else        { line = parts.x + rest/2; link = rest % 2; }
    bool ember = line >= parts.x + parts.y;
    seed = uint(line)*2654435761u + floatBitsToUint(b[8].x);
    rnd();

    if (ember) {
        // Flakes that hang in the smoke and drift up with it.
        float born = rnd()*0.35*life, q = (age - born)/(life*(0.8 + 1.4*rnd()));
        vec3 p = way()*R*(0.35 + 0.95*rnd()), wob = way()*R*0.10;
        float f = 0.8 + rnd()*1.6, s = rnd()*6.28;
        float t = age - float(link)*0.05;
        p += up*(R*0.045*(t - born)) + wob*vec3(sin(t*f + s), cos(t*f*0.8 + s), sin(t*f*1.3)) + axis*focus*R*rnd();
        float h = b[8].y + dot(p, up);
        if (h < 0.0) p -= up*h;
        gl_Position = mvp*vec4(core + p*0.001, 1.0);
        float lit = (q > 0.0 && q < 1.0) ? min(q*8.0, 1.0)*(1.0 - q) : 0.0;
        lit *= (0.55 + 0.45*sin(age*(7.0 + 9.0*rnd()) + s))*(1.0 - 0.7*float(link));
        color = vec4(fire(0.72 - 0.3*q)*1.3, lit);
    } else {
        // Thrown along the momentum, square to it, or anywhere.
        float n = rnd() + rnd() + rnd() + rnd() - 2.0, pick = rnd();
        vec3 dir = way();
        float fast = exp(n*0.95);
        if (pick < splash) {
            dir = normalize(dir - axis*dot(dir, axis) + axis*(0.10 + 0.15*n));
            fast *= 1.5;
        } else if (rnd() < focus) {
            dir = normalize(dir*0.42 + axis);
            fast *= 1.0 + 0.9*focus;
        }
        float beta = stream ? 90.0 + 260.0*rnd() : 12.0 + 90.0*rnd();
        vec3 V = v + kick*min(rnd()*2.0, 1.0) + dir*(fast*R*(stream ? 1.7 : 3.0) + b[8].z*rnd());
        float speed = length(V), L = min(1.63*beta/air, 1e9);
        float ends = life*(stream ? 0.45 + 0.75*rnd() : 0.10 + 0.5*rnd()*rnd());
        float trail = stream ? 0.10 + 0.45*min(age, 1.0)*(0.6 + 0.8*rnd()) : 0.045;
        float back = trail*float(link)/float(stream ? links : 1);
        float t = max(age - back, 0.0);

        float x = speed*t/L;
        vec3 p = V*(x < 1e-3 ? t*(1.0 - 0.5*x) : L*log(1.0 + x)/max(speed, 1e-6));
        float k = t*sqrt(g/L);   // falls freely at first, then at its terminal velocity
        float free = k < 0.1 ? 1.0 : 2.0*(k + log(1.0 + exp(-2.0*k)) - 0.6931472)/(k*k);
        p += fall*(free*(t*t)/max(age*age, 1e-6));
        // In thin air a trail is drawn as seen from the wreck, or its own speed would stretch it.
        p += vCore*back*(stream ? 1.0 - smoothstep(0.02, 0.3, air) : 1.0);
        float h = height + dot(p, up);
        if (h < 0.0) p -= up*h;

        float q = age/ends, tail = float(link)/float(stream ? links : 1);
        float lit = q < 1.0 ? (stream ? pow(1.0 - tail, 1.5)*(1.0 - q*q) : (1.0 - tail)*(1.0 - q)) : 0.0;
        color = vec4(fire(1.02 - 0.62*q - 0.3*tail), lit*min(1.0, age*30.0)*(0.25 + 0.75*rnd()));
        gl_Position = mvp*vec4(at + p*0.001, 1.0);
    }
    gl_Position.z = (logDepth(max(gl_Position.w*1000.0, 0.0))*2.0 - 1.0)*gl_Position.w;
}
)";
const char* kSparksFS = R"(
in vec4 color;
out vec4 o;
void main() { o = color; }
)";

const char* kWreckVS = R"(
layout(location = 0) in vec3 pos;
layout(location = 1) in vec2 state;   // heat, alpha
uniform mat4 mvp;
out vec3 at;
out vec2 hot;
out float depthM;
void main() {
    at = pos;
    hot = state;
    gl_Position = mvp*vec4(pos, 1.0);
    depthM = gl_Position.w*1000.0;
}
)";
const char* kWreckFS = R"(
in vec3 at;
in vec2 hot;
in float depthM;
uniform vec3 eye;
uniform vec4 sun;
uniform int solid;
out vec4 o;
void main() {
    float d = max(depthM, 0.0);
    if (solid > 0) d += d*2e-5 + fwidth(d);
    gl_FragDepth = logDepth(d);
    vec3 glow = fire(hot.x);
    if (solid > 0) {
        vec3 n = normalize(cross(dFdx(at), dFdy(at)));
        if (dot(n, eye - at) < 0.0) n = -n;
        o = vec4(glow*0.35 + firelight(at, n)*0.10 + 0.10*sun.w*max(dot(n, sun.xyz), 0.0), 1.0);
    } else {
        float cool = 1.0 - smoothstep(0.05, 0.35, hot.x);
        o = vec4(glow*1.2 + vec3(0.62)*cool, hot.y);
    }
}
)";

unsigned program(const char* vs, const char* fs) {
    const std::string head = std::string("#version 330\n") + wire::kDepthGlsl + kNoise;
    const unsigned p = rlLoadShaderCode((head + vs).c_str(), (head + wire::kFireLightGlsl + fs).c_str());
    if (p == 0) std::fprintf(stderr, "raylib: explosion shader failed to compile\n");
    return p;
}

void setVec4(unsigned p, const char* name, const RVec3& v, float w) {
    const float x[4] = { v.x, v.y, v.z, w };
    rlSetUniform(rlGetLocationUniform(p, name), x, RL_SHADER_UNIFORM_VEC4, 1);
}
void setInt(unsigned p, const char* name, int v) { rlSetUniform(rlGetLocationUniform(p, name), &v, RL_SHADER_UNIFORM_INT, 1); }

} // namespace

void ExplosionModel::Stream::Fill(const void* data, size_t bytes) {
    slot = (slot + 1) % 3;
    if (bytes > size[slot]) {
        if (vbo[slot]) rlUnloadVertexBuffer(vbo[slot]);
        size[slot] = std::max(bytes * 3 / 2, (size_t)65536);
        vbo[slot]  = rlLoadVertexBuffer(nullptr, (int)size[slot], true);
    }
    rlUpdateVertexBuffer(vbo[slot], data, (int)bytes, 0);
}

void ExplosionModel::Stream::Free() {
    for (unsigned& b : vbo) if (b) rlUnloadVertexBuffer(b);
    *this = {};
}

void ExplosionModel::Init() {
    gas_    = program(kGasVS, kGasFS);
    shell_  = program(kShellVS, kShellFS);
    sparks_ = program(kSparksVS, kSparksFS);
    wreck_  = program(kWreckVS, kWreckFS);
    empty_    = rlLoadVertexArray();
    wreckVao_ = rlLoadVertexArray();
    for (int level = 0; level < kLevels; ++level) {
        // Loose triangles, so the shader can tell the corners apart for the wire.
        const Mesh m = geom::buildIcosphere(level, kWhite);
        std::vector<RVec3> v;
        for (uint32_t i : m.idx) v.push_back(m.verts[i].pos);
        Ball& b = balls_[level];
        b.count = (int)v.size();
        b.vao   = rlLoadVertexArray();
        rlEnableVertexArray(b.vao);
        b.vbo   = rlLoadVertexBuffer(v.data(), (int)(v.size() * sizeof(RVec3)), false);
        rlSetVertexAttribute(0, 3, RL_FLOAT, false, 0, 0);
        rlEnableVertexAttribute(0);
        for (unsigned i = 1; i <= 3 && level < kLevels - 1; ++i) {   // the biggest is for shells only
            rlEnableVertexAttribute(i);
            rlSetVertexAttributeDivisor(i, 1);
        }
    }
    rlDisableVertexArray();
}

void ExplosionModel::Shutdown() {
    for (unsigned p : { gas_, shell_, sparks_, wreck_ }) if (p) rlUnloadShaderProgram(p);
    for (Ball& b : balls_) { rlUnloadVertexArray(b.vao); rlUnloadVertexBuffer(b.vbo); }
    rlUnloadVertexArray(empty_);
    rlUnloadVertexArray(wreckVao_);
    gasStream_.Free();
    wreckStream_.Free();
    shapes_.clear();
}

void ExplosionModel::Draw(wire::Pipeline& p, const ExplosionFrame& f, const RCamera& cam, int screen_h, const RVec3* sun) {
    const float focal = 0.5f * (float)screen_h / std::tan(cam.fovy * 0.00872665f);
    drawWreck(p, f, cam, focal, sun);
    drawGas(p, f, cam, focal, sun);
    rlDisableDepthMask();
    rlSetBlendMode(RL_BLEND_ADDITIVE);
    drawShells(p, f, cam);
    drawSparks(p, f);
    rlSetLineWidth(1.5f);
    p.Lines(glints_.data(), glints_.size(), 3.0f);
    p.Lines(f.lines.data(), f.lines.size(), 9.0f);
    rlSetBlendMode(RL_BLEND_ALPHA);
    rlEnableDepthMask();
}

void ExplosionModel::drawWreck(wire::Pipeline& p, const ExplosionFrame& f, const RCamera& cam, float focal, const RVec3* sun) {
    for (auto& [id, s] : shapes_) s.used = false;
    glints_.clear();
    tris_.clear();
    edges_.clear();
    for (const ExplosionFrame::Piece& q : f.pieces) {
        auto [it, fresh] = shapes_.try_emplace(q.id);
        if (fresh) it->second.edges = wire::FeatureEdges(*q.mesh);
        it->second.used = true;
        const float px = focal / std::max(rmath::length(rmath::sub(q.center, cam.position)), 1e-6f);   // per km

        // A tumbling sheet flashes when it mirrors the sun at the camera.
        const RVec3 eye = rmath::normalize(rmath::sub(cam.position, q.center));
        const RVec3 half = rmath::normalize(rmath::add(eye, sun ? *sun : cam.up));
        const RVec3 face = rmath::normalize({ q.model.m[0], q.model.m[1], q.model.m[2] });
        const float shine = std::pow(std::fabs(rmath::dot(face, half)), 60.0f) * q.alpha;
        if (shine > 0.05f) {
            const float l = shine * 7.0f / px;
            const RVec3 side = rmath::normalize(rmath::cross(eye, cam.up)), up = rmath::cross(side, eye);
            const RColor on = { 255, 255, 255, (unsigned char)(255.0f * shine) }, off = { 255, 255, 255, 0 };
            for (const RVec3& d : { side, up })
                for (float k : { l, -l }) { glints_.push_back({ q.center, on }); glints_.push_back({ rmath::add(q.center, d, k), off }); }
        }

        if (px * q.size < 0.7f) continue;
        const float* m = q.model.m;
        corners_.clear();
        for (const Vertex& c : q.mesh->verts) {
            const RVec3& v = c.pos;
            corners_.push_back({ { m[0] * v.x + m[4] * v.y + m[8] * v.z + m[12], m[1] * v.x + m[5] * v.y + m[9] * v.z + m[13],
                                   m[2] * v.x + m[6] * v.y + m[10] * v.z + m[14] }, q.heat, q.alpha });
        }
        if (px * q.size > 2.0f && q.alpha == 1.0f) for (uint32_t i : q.mesh->idx) tris_.push_back(corners_[i]);
        for (uint32_t i : it->second.edges) edges_.push_back(corners_[i]);
    }
    std::erase_if(shapes_, [](auto& e) { return !e.second.used; });
    if (edges_.empty()) return;

    const size_t solid = tris_.size();
    tris_.insert(tris_.end(), edges_.begin(), edges_.end());
    p.Pause();
    rlEnableShader(wreck_);
    wire::SetMatrix(rlGetLocationUniform(wreck_, "mvp"), p.ViewProj());
    wire::SendLamps(wreck_, f.lights);
    setVec4(wreck_, "sun", sun ? *sun : cam.up, f.day);
    rlSetUniform(rlGetLocationUniform(wreck_, "eye"), &cam.position, RL_SHADER_UNIFORM_VEC3, 1);
    rlEnableVertexArray(wreckVao_);
    wreckStream_.Fill(tris_.data(), tris_.size() * sizeof(WreckVertex));
    rlSetVertexAttribute(0, 3, RL_FLOAT, false, sizeof(WreckVertex), 0);
    rlSetVertexAttribute(1, 2, RL_FLOAT, false, sizeof(WreckVertex), sizeof(RVec3));
    rlEnableVertexAttribute(0);
    rlEnableVertexAttribute(1);
    rlDisableBackfaceCulling();
    setInt(wreck_, "solid", 1);
    if (solid) glDrawArrays(GL_TRIANGLES, 0, (GLsizei)solid);
    rlEnableBackfaceCulling();
    setInt(wreck_, "solid", 0);
    rlSetLineWidth(1.5f);
    glDrawArrays(GL_LINES, (GLint)solid, (GLsizei)edges_.size());
}

void ExplosionModel::drawGas(wire::Pipeline& p, const ExplosionFrame& f, const RCamera& cam, float focal, const RVec3* sun) {
    if (f.gas.empty()) return;
    // Near to far, so what is hidden is skipped cheaply. Smaller ones on screen get simpler.
    order_.clear();
    for (uint32_t i = 0; i < f.gas.size(); ++i)
        order_.push_back({ rmath::length(rmath::sub(f.gas[i].center, cam.position)) - f.gas[i].radius, i });
    std::sort(order_.begin(), order_.end());
    for (auto& s : sorted_) s.clear();
    for (const auto& [gap, i] : order_) {
        const ExplosionFrame::Gas& g = f.gas[i];
        const float px = g.radius * focal / std::max(gap + g.radius, 1e-6f);
        if (px < 0.4f) continue;
        sorted_[px > 170.0f ? 3 : px > 50.0f ? 2 : px > 12.0f ? 1 : 0].push_back(g);
    }

    p.Pause();
    rlEnableShader(gas_);
    wire::SetMatrix(rlGetLocationUniform(gas_, "mvp"), p.ViewProj());
    wire::SendLamps(gas_, f.lights);
    setVec4(gas_, "sun", sun ? *sun : cam.up, f.day);
    rlSetUniform(rlGetLocationUniform(gas_, "eye"), &cam.position, RL_SHADER_UNIFORM_VEC3, 1);
    rlSetUniform(rlGetLocationUniform(gas_, "up"), &f.up, RL_SHADER_UNIFORM_VEC3, 1);
    rlDisableBackfaceCulling();   // the far side shows through the holes

    std::vector<ExplosionFrame::Gas>& all = sorted_[kLevels - 1];
    int first[kLevels] = {};
    for (int l = kLevels - 2; l >= 0; --l) {
        first[l] = (int)all.size();
        all.insert(all.end(), sorted_[l].begin(), sorted_[l].end());
    }
    if (!all.empty()) gasStream_.Fill(all.data(), all.size() * sizeof(all[0]));
    for (int l = kLevels - 2; l >= 0; --l) {
        if (sorted_[l].empty()) continue;
        rlEnableVertexArray(balls_[l].vao);
        rlEnableVertexBuffer(gasStream_.vbo[gasStream_.slot]);
        const int stride = sizeof(ExplosionFrame::Gas);
        for (int i = 0; i < 3; ++i) rlSetVertexAttribute(1 + i, 4, RL_FLOAT, false, stride, first[l] * stride + i * 16);
        rlDrawVertexArrayInstanced(0, balls_[l].count, (int)sorted_[l].size());
    }
    rlEnableBackfaceCulling();
}

void ExplosionModel::drawShells(wire::Pipeline& p, const ExplosionFrame& f, const RCamera& cam) {
    if (f.shells.empty()) return;
    p.Pause();
    rlEnableShader(shell_);
    wire::SetMatrix(rlGetLocationUniform(shell_, "mvp"), p.ViewProj());
    rlSetUniform(rlGetLocationUniform(shell_, "eye"), &cam.position, RL_SHADER_UNIFORM_VEC3, 1);
    rlDisableBackfaceCulling();
    for (const ExplosionFrame::Shell& s : f.shells) {
        const float d = rmath::length(rmath::sub(s.center, cam.position));
        const Ball& b = balls_[s.radius > 0.5f * d ? 4 : s.radius > 0.12f * d ? 3 : 2];
        setVec4(shell_, "place", s.center, s.radius);
        setVec4(shell_, "axis", s.axis, s.stretch);
        setVec4(shell_, "look", { s.power, s.heat, s.seed }, s.gas ? 1.0f : 0.0f);
        rlEnableVertexArray(b.vao);
        rlDrawVertexArray(0, b.count);
    }
    rlEnableBackfaceCulling();
}

void ExplosionModel::drawSparks(wire::Pipeline& p, const ExplosionFrame& f) {
    if (f.sparks.empty()) return;
    p.Pause();
    rlEnableShader(sparks_);
    wire::SetMatrix(rlGetLocationUniform(sparks_, "mvp"), p.ViewProj());
    rlEnableVertexArray(empty_);
    rlSetLineWidth(1.5f);
    constexpr int kLinks = 7;
    setInt(sparks_, "links", kLinks);
    const int locB = rlGetLocationUniform(sparks_, "b"), locParts = rlGetLocationUniform(sparks_, "parts");
    for (const ExplosionFrame::Sparks& s : f.sparks) {
        const float b[9][4] = {
            { s.at.x, s.at.y, s.at.z, s.age },             { s.v.x, s.v.y, s.v.z, s.R },
            { s.kick.x, s.kick.y, s.kick.z, s.life },      { s.fall.x, s.fall.y, s.fall.z, s.g },
            { s.up.x, s.up.y, s.up.z, s.height },          { s.v_core.x, s.v_core.y, s.v_core.z, std::max(s.air, 1e-8f) },
            { s.core.x, s.core.y, s.core.z, s.focus },     { s.axis.x, s.axis.y, s.axis.z, s.splash },
            { s.seed, s.core_height, s.scatter, 0 },
        };
        const int parts[2] = { s.streamers, s.sparks };
        rlSetUniform(locB, b, RL_SHADER_UNIFORM_VEC4, 9);
        rlSetUniform(locParts, parts, RL_SHADER_UNIFORM_IVEC2, 1);
        glDrawArrays(GL_LINES, 0, s.streamers * kLinks * 2 + (s.sparks + s.embers) * 2);
    }
}

}
