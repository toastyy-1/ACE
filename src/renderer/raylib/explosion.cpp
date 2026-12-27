#include "explosion.hpp"
#include "../geometry.hpp"
#include <rlgl.h>
#include <algorithm>
#include <cmath>

namespace renderer {

void ExplosionModel::Init() {
    const Mesh m = geom::buildIcosphere(2, kWhite);
    ball_ = wire::Upload(m.verts, m.idx, wire::FeatureEdges(m));
}

void ExplosionModel::Shutdown() {
    wire::Destroy(ball_);
    for (auto& [id, s] : shapes_) wire::Destroy(s.mesh);
    shapes_.clear();
}

void ExplosionModel::Draw(wire::Pipeline& p, const ExplosionFrame& f, const RCamera& cam, int screen_h, const RVec3* sun) {
    const float focal = 0.5f * (float)screen_h / std::tan(cam.fovy * 0.00872665f);
    auto pixels = [&](const RVec3& c, float size) {   // radius on screen
        return size * focal / std::max(rmath::length(rmath::sub(c, cam.position)), 1e-6f);
    };

    for (auto& [id, s] : shapes_) s.used = false;
    glints_.clear();
    rlSetLineWidth(1.5f);
    for (const ExplosionFrame::Piece& q : f.pieces) {
        auto [it, fresh] = shapes_.try_emplace(q.id);
        if (fresh) it->second.mesh = wire::Upload(q.mesh->verts, q.mesh->idx, wire::FeatureEdges(*q.mesh));
        it->second.used = true;

        // A tumbling sheet flashes when it mirrors the sun at the camera.
        const RVec3 eye = rmath::normalize(rmath::sub(cam.position, q.center));
        const RVec3 half = rmath::normalize(rmath::add(eye, sun ? *sun : cam.up));
        const RVec3 face = rmath::normalize({ q.model.m[0], q.model.m[1], q.model.m[2] });
        const float shine = std::pow(std::fabs(rmath::dot(face, half)), 60.0f) * q.tint.a / 255.0f;
        if (shine > 0.05f) {
            const float l = shine * 7.0f / pixels(q.center, 1.0f);
            const RVec3 side = rmath::normalize(rmath::cross(eye, cam.up)), up = rmath::cross(side, eye);
            const RColor on = { 255, 255, 255, (unsigned char)(255.0f * shine) }, off = { 255, 255, 255, 0 };
            for (const RVec3& d : { side, up })
                for (float k : { l, -l }) { glints_.push_back({ q.center, on }); glints_.push_back({ rmath::add(q.center, d, k), off }); }
        }

        const float px = pixels(q.center, q.size);
        if (px < 0.7f) continue;
        wire::Shading s;
        s.tint = q.tint;
        if (px > 2.0f && q.tint.a == 255) p.Fill(it->second.mesh, q.model);
        p.Edges(it->second.mesh, q.model, s);
    }
    std::erase_if(shapes_, [](auto& e) {
        if (!e.second.used) wire::Destroy(e.second.mesh);
        return !e.second.used;
    });

    // Far to near, so the see-through ones blend over what they cover.
    rlSetLineWidth(1.0f);
    for (const ExplosionFrame::Cloud& c : f.clouds) {
        const float px = pixels(c.center, c.radius);
        const RMat4 model = rmath::placeSphere(c.center, c.radius);
        wire::Shading s;
        s.burn = true;
        s.heat = c.heat;
        s.seed = c.seed + 0.5f * c.age;
        s.light = sun ? *sun : RVec3{ 0, 1, 0 };
        const auto alpha = [](float a) { return (unsigned char)(255.0f * std::clamp(a, 0.0f, 1.0f)); };
        // Thin gas must not hide what is inside it.
        const bool solid = c.alpha > 0.6f;
        if (!solid) rlDisableDepthMask();
        p.Fill(ball_, model, { 0, 0, 0, std::max<unsigned char>(alpha(c.alpha), 1) }, s);
        // The wire is only as strong as there is room for it.
        s.tint.a = alpha(c.alpha * std::clamp((px - 6.0f) / 60.0f, 0.0f, 0.7f));
        if (s.tint.a > 3) p.Edges(ball_, model, s);
        if (!solid) rlEnableDepthMask();
    }

    rlSetLineWidth(1.5f);
    p.Lines(f.lines.data(), f.lines.size());
    p.Lines(glints_.data(), glints_.size());
}

}
