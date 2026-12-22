#pragma once

#include <bgfx/bgfx.h>
#include <vector>
#include <cstdint>

namespace renderer {

// The terrain heights, for drawing only: the sim flies over a plain sphere.
class EarthBumpMap {
public:
    static constexpr double kMaxElevation = 8849.0;

    static EarthBumpMap& Get() { static EarthBumpMap s; return s; }

    EarthBumpMap() = default;
    EarthBumpMap(const EarthBumpMap&) = delete;
    EarthBumpMap& operator=(const EarthBumpMap&) = delete;

    void Load(const char* path);
    void Destroy();

    bgfx::TextureHandle Texture() const { return tex_; }
    // Height map size in texels (equirectangular: width spans longitude).
    uint32_t Width() const  { return w_; }
    uint32_t Height() const { return h_; }
    // Size of Texture()'s level 0: smaller than the map when the GPU can't hold it.
    uint32_t TextureWidth() const  { return texW_; }
    uint32_t TextureHeight() const { return texH_; }

private:
    void   uploadHeights();   // heights_ -> tex_ (R8 + mips)

    bgfx::TextureHandle  tex_ = BGFX_INVALID_HANDLE;
    std::vector<uint8_t> heights_;   // only while loading
    uint32_t w_ = 0, h_ = 0;
    uint32_t texW_ = 0, texH_ = 0;
};

}
