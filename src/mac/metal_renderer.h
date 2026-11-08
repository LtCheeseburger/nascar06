#pragma once
#include "gpu/shaders.h"
#include "gpu/vertex.h"
#include <array>
#include <vector>
namespace macgpu {
struct Vertex { float pos[4], attr[9][4]; };
struct Texture {
    uint32_t width=1,height=1,faces=1,address_u=1,address_v=1,mag=2,min=2;
    uint32_t guest_data=0;
    uint64_t hash=0;
    std::array<const float*,6> rgba{};
};
bool Enabled();
bool Available();
bool CheckTextureCache();
bool CheckUploads();
bool CheckPresentationFilter();
void FilterPresentation(std::vector<uint8_t>& pixels, uint32_t width, uint32_t height);
bool Program(const gpu::State&, uint16_t regs);
void Clear(const gpu::State&, uint32_t count, const uint8_t* rects, uint32_t flags, uint32_t color, float depth, uint32_t stencil);
bool Draw(const gpu::State&, const std::vector<Vertex>&, const std::vector<uint32_t>&,
          const gpu::PixelKey&, const gpu::DrawConstants&, const Texture textures[4], uint32_t width, uint32_t height, const gpu::Assembled* raw=nullptr);
bool Read(const gpu::Surface&, std::vector<uint8_t>&, uint32_t&, uint32_t&);
}
