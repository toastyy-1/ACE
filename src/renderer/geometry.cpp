#include "geometry.hpp"
#include "rmath.hpp"
#include "../sim_constants.hpp"
#include <algorithm>
#include <cmath>
#include <map>
#include <utility>

namespace renderer::geom {

namespace {

// Triangle-fan cap on a circle of radius r in the plane z=zc, facing ±Z per
// `nz`. Wound so the visible face matches the outward normal.
void appendCap(Mesh& m, float zc, float r, int sides, float nz, RColor col) {
    uint32_t center = (uint32_t)m.verts.size();
    m.verts.push_back({ {0, 0, zc}, {0, 0, nz}, 0, 0, col });
    uint32_t ring = (uint32_t)m.verts.size();
    for (int j = 0; j <= sides; ++j) {
        float a = (float)(consts::TAU * j / sides);
        m.verts.push_back({ {r*cosf(a), r*sinf(a), zc}, {0, 0, nz}, 0, 0, col });
    }
    for (int j = 0; j < sides; ++j) {
        if (nz < 0) { // faces -Z: reverse winding
            m.idx.push_back(center); m.idx.push_back(ring + j + 1); m.idx.push_back(ring + j);
        } else {       // faces +Z
            m.idx.push_back(center); m.idx.push_back(ring + j); m.idx.push_back(ring + j + 1);
        }
    }
}

} // namespace

void appendFrustum(Mesh& m, float z0, float z1, float r0, float r1,
                   int sides, RColor col, bool cap0, bool cap1) {
    uint32_t base = (uint32_t)m.verts.size();
    float dr = r1 - r0, dz = z1 - z0;

    // Side: two stacked rings, smooth radial normals (with the profile slope).
    for (int j = 0; j <= sides; ++j) {
        float a = (float)(consts::TAU * j / sides), c = cosf(a), s = sinf(a);
        RVec3 nrm = rmath::normalize({ dz*c, dz*s, -dr });
        m.verts.push_back({ {r0*c, r0*s, z0}, nrm, 0, 0, col });   // base + 2j
        m.verts.push_back({ {r1*c, r1*s, z1}, nrm, 0, 0, col });   // base + 2j + 1
    }
    for (int j = 0; j < sides; ++j) {
        uint32_t lo0 = base + 2*j,     hi0 = base + 2*j + 1;
        uint32_t lo1 = base + 2*(j+1), hi1 = base + 2*(j+1) + 1;
        m.idx.push_back(lo0); m.idx.push_back(lo1); m.idx.push_back(hi1);
        m.idx.push_back(lo0); m.idx.push_back(hi1); m.idx.push_back(hi0);
    }

    if (cap0 && r0 > 1e-6f) appendCap(m, z0, r0, sides, dz > 0 ? -1.0f : 1.0f, col);
    if (cap1 && r1 > 1e-6f) appendCap(m, z1, r1, sides, dz > 0 ? 1.0f : -1.0f, col);
}

void appendTriangle(Mesh& m, const RVec3& a, const RVec3& b, const RVec3& c,
                    RColor col, bool doubleSided) {
    RVec3 n = rmath::normalize(rmath::cross(rmath::sub(b, a), rmath::sub(c, a)));
    uint32_t base = (uint32_t)m.verts.size();
    m.verts.push_back({ a, n, 0, 0, col });
    m.verts.push_back({ b, n, 0, 0, col });
    m.verts.push_back({ c, n, 0, 0, col });
    m.idx.push_back(base); m.idx.push_back(base + 1); m.idx.push_back(base + 2);
    if (doubleSided) {
        RVec3 nb = { -n.x, -n.y, -n.z };
        uint32_t b2 = (uint32_t)m.verts.size();
        m.verts.push_back({ a, nb, 0, 0, col });
        m.verts.push_back({ c, nb, 0, 0, col });
        m.verts.push_back({ b, nb, 0, 0, col });
        m.idx.push_back(b2); m.idx.push_back(b2 + 1); m.idx.push_back(b2 + 2);
    }
}

Mesh buildFin(const FinShape& f, RColor col) {
    Mesh m;
    const float s = (float)f.s, c_t = (float)f.c_t, x_t = (float)f.x_t;
    const float le = 0.5f * (float)f.c_r;   // root leading edge
    const float y  = 0.5f * fmaxf((float)f.t, 0.01f * (float)f.c_r);

    // The planform's corners on each face, from the root leading edge round to the root trailing edge.
    const RVec3 p[2][4] = {
        { { 0, -y, le }, { s, -y, le - x_t }, { s, -y, le - x_t - c_t }, { 0, -y, -le } },
        { { 0,  y, le }, { s,  y, le - x_t }, { s,  y, le - x_t - c_t }, { 0,  y, -le } },
    };

    auto tri = [&](const RVec3& a, const RVec3& b, const RVec3& c) {
        if (rmath::length(rmath::cross(rmath::sub(b, a), rmath::sub(c, a))) > 1e-9f) appendTriangle(m, a, b, c, col);
    };
    // The wireframe can only hide the longer diagonal.
    auto quad = [&](const RVec3& a, const RVec3& b, const RVec3& c, const RVec3& d) {
        RVec3 ac = rmath::sub(c, a), bd = rmath::sub(d, b);
        if (rmath::dot(ac, ac) >= rmath::dot(bd, bd)) { tri(a, b, c); tri(a, c, d); }
        else                                          { tri(a, b, d); tri(b, c, d); }
    };

    quad(p[1][0], p[1][1], p[1][2], p[1][3]);
    quad(p[0][0], p[0][3], p[0][2], p[0][1]);
    for (int k = 0; k < 4; ++k) {
        const int j = (k + 1) % 4;
        if (k == 1 && c_t <= 0.0f) continue;   // a delta comes to a point
        quad(p[0][k], p[0][j], p[1][j], p[1][k]);
    }
    return m;
}

void appendRevolve(Mesh& m, const std::vector<RVec3>& profile,
                   int sides, RColor col, bool capBase) {
    const int rings = (int)profile.size();
    if (rings < 2) return;
    uint32_t base = (uint32_t)m.verts.size();
    const int stride = sides + 1;

    for (int i = 0; i < rings; ++i) {
        float z = profile[i].x, r = profile[i].y;
        // Profile slope for the (radial) normal, central-differenced.
        float dz, dr;
        if (i == 0)            { dz = profile[1].x - profile[0].x;       dr = profile[1].y - profile[0].y; }
        else if (i == rings-1) { dz = profile[i].x - profile[i-1].x;     dr = profile[i].y - profile[i-1].y; }
        else                   { dz = profile[i+1].x - profile[i-1].x;   dr = profile[i+1].y - profile[i-1].y; }
        for (int j = 0; j <= sides; ++j) {
            float a = (float)(consts::TAU * j / sides), c = cosf(a), s = sinf(a);
            RVec3 nrm = rmath::normalize({ dz*c, dz*s, -dr });
            m.verts.push_back({ {r*c, r*s, z}, nrm, 0, 0, col });
        }
    }
    for (int i = 0; i < rings - 1; ++i) {
        for (int j = 0; j < sides; ++j) {
            uint32_t a = base + i*stride + j,     b = a + 1;
            uint32_t c = base + (i+1)*stride + j, d = c + 1;
            m.idx.push_back(a); m.idx.push_back(b); m.idx.push_back(d);
            m.idx.push_back(a); m.idx.push_back(d); m.idx.push_back(c);
        }
    }
    if (capBase && profile[0].y > 1e-6f)
        appendCap(m, profile[0].x, profile[0].y, sides, -1.0f, col);
}

Mesh buildCone(int sides) {
    Mesh m;
    appendFrustum(m, 0.0f, 1.0f, 1.0f, 0.0f, sides, kWhite, /*cap0=*/true, /*cap1=*/false);
    return m;
}

Mesh buildSphere(float radius, int rings, int sectors, float lonOffset) {
    Mesh m;
    for (int i = 0; i <= rings; ++i) {
        float phi = (float)(M_PI/2.0 - M_PI * i / rings);   // +90 (north) -> -90 (south)
        float cp = cosf(phi), sp = sinf(phi);
        for (int j = 0; j <= sectors; ++j) {
            float lam = (float)(consts::TAU * j / sectors);
            RVec3 n = { cp*cosf(lam), cp*sinf(lam), sp };   // ECI, +Z = north pole
            m.verts.push_back({ {n.x*radius, n.y*radius, n.z*radius}, n,
                                (float)j/sectors + lonOffset, (float)i/rings, kWhite });
        }
    }
    int stride = sectors + 1;
    for (int i = 0; i < rings; ++i) {
        for (int j = 0; j < sectors; ++j) {
            uint32_t a = i*stride + j,     b = a + 1;
            uint32_t c = (i+1)*stride + j, d = c + 1;
            // Outward-facing winding (verified against the +X equator).
            m.idx.push_back(a); m.idx.push_back(c); m.idx.push_back(b);
            m.idx.push_back(b); m.idx.push_back(c); m.idx.push_back(d);
        }
    }
    return m;
}

Mesh buildIcosphere(int level, RColor col) {
    const float g = 1.618034f;
    std::vector<RVec3> p;
    for (float a : { -1.0f, 1.0f })
        for (float b : { -g, g }) { p.push_back({ 0, a, b }); p.push_back({ a, b, 0 }); p.push_back({ b, 0, a }); }

    // Its faces are the triples of corners that all sit one edge (length 2) apart.
    Mesh m;
    for (const RVec3& v : p) { const RVec3 n = rmath::normalize(v); m.verts.push_back({ n, n, 0, 0, col }); }
    auto near = [&](size_t i, size_t j) { return rmath::length(rmath::sub(p[i], p[j])) < 2.1f; };
    for (uint32_t i = 0; i < 12; ++i)
        for (uint32_t j = i + 1; j < 12; ++j)
            for (uint32_t k = j + 1; k < 12; ++k) {
                if (!near(i, j) || !near(j, k) || !near(i, k)) continue;
                const bool out = rmath::dot(rmath::cross(rmath::sub(p[j], p[i]), rmath::sub(p[k], p[i])), p[i]) > 0;
                m.idx.insert(m.idx.end(), { i, out ? j : k, out ? k : j });
            }

    for (; level > 0; --level) {
        std::vector<uint32_t> split;
        std::map<std::pair<uint32_t, uint32_t>, uint32_t> mids;
        auto mid = [&](uint32_t a, uint32_t b) {
            auto [it, fresh] = mids.try_emplace(std::minmax(a, b), (uint32_t)m.verts.size());
            if (fresh) {
                const RVec3 n = rmath::normalize(rmath::add(m.verts[a].pos, m.verts[b].pos));
                m.verts.push_back({ n, n, 0, 0, col });
            }
            return it->second;
        };
        for (size_t t = 0; t < m.idx.size(); t += 3) {
            const uint32_t a = m.idx[t], b = m.idx[t + 1], c = m.idx[t + 2];
            const uint32_t ab = mid(a, b), bc = mid(b, c), ca = mid(c, a);
            split.insert(split.end(), { a, ab, ca, ab, b, bc, ca, bc, c, ab, bc, ca });
        }
        m.idx = std::move(split);
    }
    return m;
}

Mesh buildGrid(int n, bool skirt) {
    Mesh m;
    for (int i = 0; i <= n; ++i) {
        float gy = (float)i / n * 2.0f - 1.0f;
        for (int j = 0; j <= n; ++j) {
            float gx = (float)j / n * 2.0f - 1.0f;
            m.verts.push_back({ {gx, gy, 0.0f}, {0,0,1}, 0.0f, 0.0f, kWhite });
        }
    }
    int stride = n + 1;
    for (int i = 0; i < n; ++i) {
        for (int j = 0; j < n; ++j) {
            uint32_t a = i*stride + j,     b = a + 1;
            uint32_t c = (i+1)*stride + j, d = c + 1;
            m.idx.push_back(a); m.idx.push_back(c); m.idx.push_back(b);
            m.idx.push_back(b); m.idx.push_back(c); m.idx.push_back(d);
        }
    }
    if (!skirt) return m;

    // Border indices in one loop around the grid, then a copy of each at z = 1
    // and a quad strip joining the two rings.
    std::vector<uint32_t> border;
    for (int j = 0; j < n; ++j) border.push_back(j);                          // bottom, left -> right
    for (int i = 0; i < n; ++i) border.push_back(i*stride + n);               // right, bottom -> top
    for (int j = n; j > 0; --j) border.push_back(n*stride + j);               // top, right -> left
    for (int i = n; i > 0; --i) border.push_back(i*stride);                   // left, top -> bottom
    uint32_t ring = (uint32_t)m.verts.size();
    for (uint32_t b : border) {
        Vertex v = m.verts[b];
        v.pos.z = 1.0f;
        m.verts.push_back(v);
    }
    const uint32_t k = (uint32_t)border.size();
    for (uint32_t i = 0; i < k; ++i) {
        uint32_t a = border[i], b = border[(i + 1) % k];
        uint32_t sa = ring + i, sb = ring + (i + 1) % k;
        m.idx.push_back(a); m.idx.push_back(sa); m.idx.push_back(b);
        m.idx.push_back(b); m.idx.push_back(sa); m.idx.push_back(sb);
    }
    return m;
}

} // namespace renderer::geom
