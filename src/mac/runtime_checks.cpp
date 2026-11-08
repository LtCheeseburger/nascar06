#include "kernel/kernel.h"
#include "cpu/x86_ops.h"
#include "xdk/d3d8.h"
#include "reference_renderer.h"
#include "mac/metal_renderer.h"
#include <cstring>
#include <cstdio>
#include <atomic>
#include <chrono>
#include <thread>

namespace dispatch { void Init(); uint32_t HostThunk(X86Func*); }
namespace {
uint32_t seen[3];
kernel::ObjectRef wait_event;
std::atomic<bool> waiter_ready{false}, waiter_done{false};
void SuspendedWaiter(X86Context& ctx, uint8_t*) {
    waiter_ready = true;
    kernel::Wait({wait_event}, false, INT64_MAX, false);
    waiter_done = true;
    kernel::Return(ctx, 0, 1);
}
void Completion(X86Context& ctx, uint8_t*) {
    kernel::Args args{ctx};
    for (int i = 0; i < 3; ++i) seen[i] = args[i];
    ctx.ecx = 0xDEADBEEF;
    kernel::Return(ctx, 0, 3);
}
}

int CheckSuspendedWaiter() {
    using namespace std::chrono_literals;
    if (!mem::Init()) return 1;
    kernel::g_base = mem::Base();
    dispatch::Init();
    wait_event = std::make_shared<kernel::Object>(kernel::ObjType::Event);
    auto worker = kernel::CreateThread(0x10000, 0, 0, dispatch::HostThunk(SuspendedWaiter), 0, false);
    kernel::StartThread(worker);
    for (int i = 0; i < 100 && !waiter_ready; ++i) std::this_thread::sleep_for(1ms);
    std::this_thread::sleep_for(20ms);
    kernel::Suspend(*worker);
    kernel::SetEvent(*wait_event);
    std::this_thread::sleep_for(100ms);
    // A suspended waiter must leave a synchronization-event token available to
    // other threads, instead of consuming it and blocking after acquisition.
    bool available = kernel::Wait({wait_event}, false, 0, false) == kernel::kWait0;
    kernel::Resume(*worker);
    kernel::SetEvent(*wait_event);
    const bool finished = kernel::Wait({worker}, false, -10000000, false) == kernel::kWait0;
    if (!available || !finished || !waiter_done) {
        std::fprintf(stderr, "suspended waiter consumed a token: available=%d finished=%d\n", available, finished);
        return 1;
    }
    std::puts("suspended waiters preserve synchronization-event tokens");
    return 0;
}

int CheckIoApc() {
    if (!mem::Init()) return 1;
    kernel::g_base = mem::Base();
    dispatch::Init();
    if (!mem::Commit(0x100000, 0x10000)) return 1;
    const uint32_t callback = dispatch::HostThunk(Completion);
    const uint32_t statuses[] = {0, kernel::kAccessDenied, 0x40000000};
    const uint32_t errors[] = {0, 5, 0};
    for (int i = 0; i < 3; ++i) {
        X86Context ctx{};
        ctx.esp = 0x108000;
        ctx.ecx = 0x12345678;
        kernel::W32(0x100000, statuses[i]);
        kernel::W32(0x100004, 1234);
        kernel::W32(ctx.esp, 0xFFFFFFF0);
        kernel::W32(ctx.esp + 4, callback);
        kernel::W32(ctx.esp + 8, 0x100000);
        kernel::W32(ctx.esp + 12, 0);
        x86_kernel(ctx, kernel::g_base, 232);
        if (seen[0] != errors[i] || seen[1] != (i == 1 ? 0u : 1234u) || seen[2] != 0x100000 ||
            ctx.ecx != 0x12345678 || ctx.esp != 0x108010) {
            std::fprintf(stderr, "I/O APC callback test %d failed\n", i);
            return 1;
        }
    }
    std::puts("I/O APC success, error, informational status and calling convention passed");
    return 0;
}

int CheckScissors() {
    if (const char* metal = std::getenv("NASCAR_METAL"); metal && std::strcmp(metal,"0") && !macgpu::Available()) {
        std::fprintf(stderr,"Metal was requested but is unavailable; refusing a CPU-only rendering pass\n");
        return 1;
    }
    if (macgpu::Enabled() && (!macgpu::CheckTextureCache() || !macgpu::CheckUploads() || !macgpu::CheckPresentationFilter())) return 1;
    if (!mem::Init()) return 1;
    kernel::g_base = mem::Base();
    dispatch::Init();
    if (!mem::Commit(0x100000, 0x1000)) return 1;
    auto& s = d3d::State();
    s = gpu::State{};
    const uint32_t pixels = mem::AllocContiguous(512, 0, 0xFFFFFFFF, 4096);
    const uint32_t surface = mem::AllocSystem(24), vb = mem::AllocSystem(20);
    const uint32_t vertices = mem::AllocContiguous(4096, 0, 0xFFFFFFFF, 4096);
    kernel::W32(surface, 0x50001);
    kernel::W32(surface + 4, mem::PhysicalFromVirtual(pixels));
    kernel::W32(surface + 12, 0x10021 | (0x12 << 8));
    kernel::W32(surface + 16, 7 | (7 << 12));
    kernel::W32(vb + 4, mem::PhysicalFromVirtual(vertices));
    struct Vertex { float x, y, z, w; uint32_t colour; };
    const Vertex quad[] = {{0,0,0,1,0xFFFFFFFF}, {8,0,0,1,0xFFFFFFFF}, {8,8,0,1,0xFFFFFFFF},
        {0,0,0,1,0xFFFFFFFF}, {8,8,0,1,0xFFFFFFFF}, {0,8,0,1,0xFFFFFFFF}};
    std::memcpy(kernel::HostPtr(vertices), quad, sizeof(quad));
    s.rt = {surface, mem::PhysicalFromVirtual(pixels), 0x10021 | (0x12 << 8), 7 | (7 << 12)};
    s.viewport = {0, 0, 8, 8, 0, 1};
    s.vs_handle = 0x44; // XYZRHW + diffuse
    s.streams[0] = {vb, sizeof(Vertex)};
    s.simple[gpu::kMColorWriteEnable >> 2] = 0x1010101;
    for (int i = 0; i < 4; ++i) kernel::W32(0x100000 + i * 4, i < 2 ? 2 : 6);
    // A loading/cinematic pass may clear a sub-rectangle or only one color
    // channel; the rest of the existing frame must survive.
    for (bool use_rect : {true, false}) {
        s.viewport = {0,0,8,8,0,1};
        reference::Clear(s, 0, nullptr, 0xF0, 0xFFFFFFFF, 1, 0);
        const uint32_t area[] = {2,2,6,6};
        if (!use_rect) s.viewport = {2,2,4,4,0,1};
        reference::Clear(s, use_rect ? 1 : 0, use_rect ? reinterpret_cast<const uint8_t*>(area) : nullptr, 0x10, 0, 1, 0);
        std::vector<uint8_t> pixels;
        uint32_t width=0,height=0,cyan=0,white=0;
        if (!reference::ReadRgba(s.rt,pixels,width,height)) return 1;
        for (size_t i=0;i<pixels.size();i+=4) {
            if (pixels[i]==0 && pixels[i+1]==255 && pixels[i+2]==255 && pixels[i+3]==255) ++cyan;
            if (pixels[i]==255 && pixels[i+1]==255 && pixels[i+2]==255 && pixels[i+3]==255) ++white;
        }
        if (cyan!=16 || white!=48) {
            std::fprintf(stderr,"partial/masked clear rect=%d: cyan %u white %u, expected 16/48\n",use_rect,cyan,white);
            return 1;
        }
    }
    s.viewport = {0,0,8,8,0,1};
    X86Context ctx{};
    ctx.esp = 0x100800;
    for (uint32_t exclusive : {0u, 1u}) {
        reference::Clear(s, 0, nullptr, 0xF0, 0, 1, 0);
        kernel::CallGuest(ctx, 0x002AFE60, {1, exclusive, 0x100000});
        reference::BeginFrame();
        reference::Draw(s, 5, 0, 6, nullptr);
        std::vector<uint8_t> rgba;
        uint32_t width = 0, height = 0, count = 0;
        if (!reference::ReadRgba(s.rt, rgba, width, height)) return 1;
        for (size_t i = 0; i < rgba.size(); i += 4) if (rgba[i] == 255) ++count;
        const uint32_t expected = exclusive ? 48 : 16;
        if (count != expected) {
            std::fprintf(stderr, "scissors exclusive=%u: rendered %u pixels, expected %u\n", exclusive, count, expected);
            return 1;
        }
    }
    // A vertex shader's scalar fog output uses the low source lanes even
    // when its output mask is W. Match the hardware/HLSL translation.
    s.scissor_count = 0;
    s.vs_handle = 1;
    s.vs = std::make_shared<gpu::VertexShader>();
    s.vs->inputs[0] = {0, 0, 0x42};
    s.vs->stream_stride[0] = sizeof(Vertex);
    s.vsc[96] = {1,1,1,1};
    s.vsc[97] = {0.25f,0.25f,0.25f,0.25f};
    auto mov = [&](uint32_t source, uint32_t constant, uint32_t dest, uint32_t mask, bool last) {
        const uint32_t words[] = {0, (1u << 21) | (constant << 13) | 0x1B,
            source << 26, (mask << 12) | (1u << 11) | (dest << 3) | uint32_t(last)};
        s.vs->program.insert(s.vs->program.end(), words, words + 4);
    };
    mov(2,0,0,15,false);
    mov(3,96,3,15,false);
    mov(3,97,5,1,true);
    s.rs[gpu::kRsFogEnable] = 1;
    s.rs[gpu::kRsFogTableMode] = 3;
    float end = 1;
    std::memcpy(&s.rs[gpu::kRsFogEnd], &end, sizeof(end));
    reference::Clear(s, 0, nullptr, 0xF0, 0, 1, 0);
    reference::BeginFrame();
    reference::Draw(s, 5, 0, 6, nullptr);
    std::vector<uint8_t> fogged;
    uint32_t fw = 0, fh = 0;
    if (!reference::ReadRgba(s.rt, fogged, fw, fh)) return 1;
    if (fogged[0] != 191) {
        std::fprintf(stderr, "scalar fog output rendered %u, expected 191\n", fogged[0]);
        return 1;
    }
    s.vs_handle = 0x44;
    s.vs.reset();
    s.rs[gpu::kRsFogEnable] = 0;
    uint32_t texture = mem::AllocSystem(24);
    uint32_t texels = mem::AllocContiguous(512, 0, 0xFFFFFFFF, 4096);
    kernel::W32(texture, 0x40001);
    kernel::W32(texture + 4, mem::PhysicalFromVirtual(texels));
    kernel::W32(texture + 12, 0x10021 | (0x12 << 8));
    kernel::W32(texture + 16, 0);
    kernel::W32(texels, 0xFF00FF00);
    s.textures[0] = texture;
    s.tss[0][gpu::kTssColorOp] = 2;
    s.tss[0][gpu::kTssColorArg1] = 2;
    s.tss[0][gpu::kTssAlphaOp] = 2;
    s.tss[0][gpu::kTssAlphaArg1] = 2;
    reference::Clear(s, 0, nullptr, 0xF0, 0, 1, 0);
    reference::BeginFrame();
    reference::Draw(s, 5, 0, 6, nullptr);
    if (!reference::ReadRgba(s.rt, fogged, fw, fh) || fogged[0] != 0 || fogged[1] != 255 || fogged[2] != 0) {
        std::fprintf(stderr, "textured quad did not render green\n");
        return 1;
    }
    kernel::W32(texels, 0xFFFF0000);
    reference::Clear(s, 0, nullptr, 0xF0, 0, 1, 0);
    reference::BeginFrame();
    reference::Draw(s, 5, 0, 6, nullptr);
    if (!reference::ReadRgba(s.rt, fogged, fw, fh) || fogged[0] != 255 || fogged[1] != 0) {
        std::fprintf(stderr, "texture cache did not observe guest texture write\n");
        return 1;
    }
    kernel::W32(texels, 0xFF00FF00);
    s.simple[gpu::kMAlphaTestEnable >> 2] = 1;
    s.simple[gpu::kMAlphaFunc >> 2] = 0x204;
    for (uint32_t alpha_ref : {255u, 254u}) {
        s.simple[gpu::kMAlphaRef >> 2] = alpha_ref;
        reference::Clear(s, 0, nullptr, 0xF0, 0, 1, 0);
        reference::BeginFrame();
        reference::Draw(s, 5, 0, 6, nullptr);
        if (!reference::ReadRgba(s.rt, fogged, fw, fh) || fogged[1] != (alpha_ref == 255 ? 0 : 255)) {
            std::fprintf(stderr, "alpha comparison failed for reference %u\n", alpha_ref);
            return 1;
        }
    }
    s.simple[gpu::kMAlphaTestEnable >> 2] = 0;
    uint32_t depth_surface = mem::AllocSystem(24);
    uint32_t depth_pixels = mem::AllocContiguous(512, 0, 0xFFFFFFFF, 4096);
    kernel::W32(depth_surface, 0x50001);
    kernel::W32(depth_surface + 4, mem::PhysicalFromVirtual(depth_pixels));
    kernel::W32(depth_surface + 12, 0x10021 | (0x2E << 8));
    kernel::W32(depth_surface + 16, 7 | (7 << 12));
    s.zs = {depth_surface, mem::PhysicalFromVirtual(depth_pixels), 0x10021 | (0x2E << 8), 7 | (7 << 12)};
    s.rs[gpu::kRsStencilEnable] = 1;
    s.rs[gpu::kRsStencilFail] = 0x1E00;
    s.simple[gpu::kMStencilFunc >> 2] = 0x202;
    s.simple[gpu::kMStencilRef >> 2] = 1;
    s.simple[gpu::kMStencilMask >> 2] = 255;
    s.simple[gpu::kMStencilWriteMask >> 2] = 255;
    s.simple[gpu::kMStencilPass >> 2] = 0x1E00;
    for (uint32_t stencil : {0u, 1u}) {
        reference::Clear(s, 0, nullptr, 0xF3, 0, 1, stencil);
        reference::BeginFrame();
        reference::Draw(s, 5, 0, 6, nullptr);
        if (!reference::ReadRgba(s.rt, fogged, fw, fh) || fogged[1] != (stencil ? 255 : 0)) {
            std::fprintf(stderr, "stencil equality test failed for value %u\n", stencil);
            return 1;
        }
    }
    // Switching color targets must preserve a shared depth/stencil surface;
    // switching depth surfaces on the same color target must change attachment.
    const auto original_rt = s.rt, original_zs = s.zs;
    uint32_t other_surface = mem::AllocSystem(24);
    uint32_t other_pixels = mem::AllocContiguous(512, 0, 0xFFFFFFFF, 4096);
    std::memcpy(kernel::HostPtr(other_surface), kernel::HostPtr(surface), 24);
    kernel::W32(other_surface+4, mem::PhysicalFromVirtual(other_pixels));
    gpu::Surface other_rt = {other_surface, mem::PhysicalFromVirtual(other_pixels), original_rt.format, original_rt.size};
    uint32_t other_depth = mem::AllocSystem(24);
    uint32_t other_depth_pixels = mem::AllocContiguous(512, 0, 0xFFFFFFFF, 4096);
    std::memcpy(kernel::HostPtr(other_depth), kernel::HostPtr(depth_surface), 24);
    kernel::W32(other_depth+4, mem::PhysicalFromVirtual(other_depth_pixels));
    gpu::Surface other_zs = {other_depth, mem::PhysicalFromVirtual(other_depth_pixels), original_zs.format, original_zs.size};
    reference::Clear(s,0,nullptr,3,0,1,1);
    s.rt=other_rt;
    reference::Clear(s,0,nullptr,0xF0,0,1,0);
    reference::Draw(s,5,0,6,nullptr);
    if (!reference::ReadRgba(s.rt,fogged,fw,fh) || fogged[1]!=255) {
        std::fprintf(stderr,"shared depth surface lost stencil across color targets\n"); return 1;
    }
    s.zs=other_zs;
    reference::Clear(s,0,nullptr,0xF3,0,1,0);
    reference::Draw(s,5,0,6,nullptr);
    if (!reference::ReadRgba(s.rt,fogged,fw,fh) || fogged[1]!=0) {
        std::fprintf(stderr,"distinct depth surface retained previous stencil\n"); return 1;
    }
    // Leave commands pending so switching depth must also restart the encoder.
    reference::Draw(s,5,0,6,nullptr);
    s.zs=original_zs;
    reference::Draw(s,5,0,6,nullptr);
    if (!reference::ReadRgba(s.rt,fogged,fw,fh) || fogged[1]!=255) {
        std::fprintf(stderr,"switching depth surface did not restore stencil\n"); return 1;
    }
    s.rt=original_rt;
    s.rs[gpu::kRsStencilEnable] = 0;
    s.textures = {};
    s.ps = std::make_shared<gpu::PixelShader>();
    s.ps->def[8] = 0x19; // final RGB D = texture register 1's alpha
    s.ps->def[9] = 0x2000; // final alpha = one
    s.rs[gpu::kRsPsTextureModes] = 0;
    reference::Clear(s, 0, nullptr, 0xF0, 0xFFFFFFFF, 1, 0);
    reference::BeginFrame();
    reference::Draw(s, 5, 0, 6, nullptr);
    if (!reference::ReadRgba(s.rt, fogged, fw, fh) || fogged[0] != 0) {
        std::fprintf(stderr, "disabled texture stage alpha rendered %u, expected zero\n", fogged[0]);
        return 1;
    }
    std::puts("scissors, fog, textures, alpha rejection, stencil, and disabled texture stages render expected pixels");
    return 0;
}


// Run the actual recompiled title input routine, beyond SDL mapping.
#include "xbe/xbe.h"
#include "core/input.h"
#include <fstream>
#include <iterator>
namespace mac { void SetDiagnosticPad(input::Pad); }
namespace {
bool PrepareGuestImage(const char* path) {
    using namespace kernel;
    std::ifstream f(path, std::ios::binary);
    xbe::Image image;
    std::string error;
    if (!image.Parse(std::vector<uint8_t>((std::istreambuf_iterator<char>(f)), {}), error)) return false;
    if (!mem::Init()) return false;
    g_base = mem::Base();
    mem::ReserveImage(image.base, image.image_size);
    for (const auto& s : image.sections)
        std::memcpy(g_base + s.va, image.file.data() + s.raw, std::min(s.rsize, s.vsize));
    dispatch::Init();
    return true;
}
}
int CheckGameInput(const char* path) {
    using namespace kernel;
    if (!PrepareGuestImage(path)) return 1;
    X86Context ctx{};
    ctx.esp = mem::AllocSystem(0x10000) + 0xf000;
    mac::SetDiagnosticPad({});
    if (CallGuest(ctx, 0x0031F9CD, {0x00318F74, 0, 0, 0})) {
        std::fprintf(stderr, "Disconnected player 1 incorrectly opened\n");
        return 1;
    }
    input::Pad neutral;
    neutral.connected = true;
    mac::SetDiagnosticPad(neutral);
    for (uint32_t port = 1; port < 4; ++port) {
        uint32_t disconnected = CallGuest(ctx, 0x0031F9CD, {0x00318F74, port, 0, 0});
        if (disconnected) {
            std::fprintf(stderr, "Disconnected controller port %u incorrectly opened: %08X\n", port + 1, disconnected);
            return 1;
        }
    }
    const uint32_t handle = CallGuest(ctx, 0x0031F9CD, {0x00318F74, 0, 0, 0});
    const uint32_t device = mem::AllocSystem(0x100), state = mem::AllocSystem(0x100), report = mem::AllocSystem(0x100);
    W32(device + 8, state);
    W32(device + 0x1c, report);
    W32(state + 0xd4, handle);
    W32(0x4064d0, 0x20);
    W32(0x517f40, 16); // digital masks are at byte 16 of the title report payload
    bool passed = true;
    for (uint16_t buttons : {0, 2, 0, 1, 0}) {
        input::Pad pad;
        pad.connected = true;
        pad.buttons = buttons;
        mac::SetDiagnosticPad(pad);
        CallGuest(ctx, 0x00187570, {device});
        const uint8_t expected = buttons == 2 ? 8 : buttons == 1 ? 4 : 0;
        passed &= R16(state) == buttons && G<uint8_t>(report+24) == expected;
        for (int i = 0; i < 4; ++i) {
            passed &= G<uint8_t>(report+8+i) == 0;
            passed &= *reinterpret_cast<float*>(HostPtr(state+0x18+i*4)) == 0;
        }
        std::printf("guest input %04X: buttons %04X sticks %d %d %d %d normalized %f %f %f %f digital %02X\n",
            buttons, R16(state), int8_t(G<uint8_t>(report+8)), int8_t(G<uint8_t>(report+9)), int8_t(G<uint8_t>(report+10)), int8_t(G<uint8_t>(report+11)),
            *reinterpret_cast<float*>(HostPtr(state+0x18)), *reinterpret_cast<float*>(HostPtr(state+0x1c)),
            *reinterpret_cast<float*>(HostPtr(state+0x20)), *reinterpret_cast<float*>(HostPtr(state+0x24)), G<uint8_t>(report+24));
    }
    return passed ? 0 : 1;
}


int CheckViewport(const char* path) {
    using namespace kernel;
    if (!PrepareGuestImage(path)) return 1;
    auto& s = d3d::State();
    s = gpu::State{};
    const uint32_t header = mem::AllocSystem(24);
    const uint32_t format = 0x10021 | (0x12 << 8), size = 639 | (479 << 12);
    W32(header + 12, format); W32(header + 16, size);
    s.rt = {header, 0, format, size};
    const uint32_t args = mem::AllocSystem(24);
    X86Context ctx{};
    ctx.esp = mem::AllocSystem(0x10000) + 0xf000;
    for (const auto& rect : {std::array<uint32_t,4>{0,0,854,480}, {100,50,854,600}, {0,0,320,240}}) {
        for (int i = 0; i < 4; ++i) W32(args+i*4, rect[i]);
        float z[] = {0,1}; std::memcpy(HostPtr(args+16),z,8);
        CallGuest(ctx, 0x002AF3C0, {args});
        uint32_t w = std::min(rect[2],640-rect[0]), h = std::min(rect[3],480-rect[1]);
        if (s.viewport.w != w || s.viewport.h != h || s.vsc[58][0] != w*.5f || s.vsc[59][0] != rect[0]+w*.5f) {
            std::fprintf(stderr,"viewport %u,%u %ux%u: got %ux%u, expected %ux%u\n",rect[0],rect[1],rect[2],rect[3],s.viewport.w,s.viewport.h,w,h);
            return 1;
        }
    }
    std::puts("Oversized/offset/in-bounds viewports and shader viewport constants passed");
    return 0;
}
