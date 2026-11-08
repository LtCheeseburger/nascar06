#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#include "mac/metal_renderer.h"
#include "gpu/texture.h"
#include "core/log.h"
#include "app/app.h"
#include <map>
#include <list>
#include <chrono>
#include <fstream>
#include <sstream>
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <bit>

namespace macgpu {
namespace {
id<MTLDevice> device;
id<MTLCommandQueue> queue;
id<MTLCommandBuffer> commands;
id<MTLRenderCommandEncoder> encoder;
id<MTLTexture> encoded_target, encoded_depth;
id<MTLFunction> vertex, clear_vertex, clear_fragment;
id<MTLComputePipelineState> fxaa_pipeline;
id<MTLFunction> fxaa_function;
id<MTLTexture> fxaa_input, fxaa_output;
std::map<uint32_t,id<MTLRenderPipelineState>> clear_pipelines;
std::map<uint32_t,id<MTLDepthStencilState>> clear_depths;
struct Target { id<MTLTexture> color,depth; uint32_t w=0,h=0; bool dirty=false; };
std::map<uint32_t,Target> targets;
struct DepthTarget { id<MTLTexture> texture; uint32_t w=0,h=0; };
std::map<uint32_t,DepthTarget> depth_targets;
// Command buffers retain encoded resources until completion, so eviction only
// releases cache ownership; it cannot invalidate a pending GPU draw.
struct ImageCache {
 struct Entry { id<MTLTexture> texture; size_t bytes; std::list<uint64_t>::iterator recent; };
 size_t budget=256ull*1024*1024, limit=2048, bytes=0;
 std::list<uint64_t> recent;
 std::map<uint64_t,Entry> entries;
 id<MTLTexture> Find(uint64_t key) {
  auto it=entries.find(key);if(it==entries.end())return nil;
  recent.splice(recent.begin(),recent,it->second.recent);return it->second.texture;
 }
 void Insert(uint64_t key,id<MTLTexture> texture) {
  if(!texture)return;
  const size_t size=texture.allocatedSize;
  if(size>budget || !limit)return; // oversized textures are used without retention
  if(auto it=entries.find(key);it!=entries.end()) {
   bytes-=it->second.bytes;recent.erase(it->second.recent);entries.erase(it);
  }
  while(!recent.empty() && (bytes>budget-size || entries.size()>=limit)) {
   auto it=entries.find(recent.back());bytes-=it->second.bytes;
   entries.erase(it);recent.pop_back();
  }
  recent.push_front(key);entries.emplace(key,Entry{texture,size,recent.begin()});bytes+=size;
 }
};
ImageCache images;
std::map<uint64_t,id<MTLFunction>> shaders;
std::map<uint64_t,id<MTLRenderPipelineState>> pipelines;
std::map<uint64_t,id<MTLDepthStencilState>> depths;
std::map<uint64_t,id<MTLSamplerState>> samplers;
struct UploadSlice { id<MTLBuffer> buffer; size_t offset; };
struct UploadArena {
 struct Page { id<MTLBuffer> buffer; size_t used=0; };
 static constexpr size_t page_size=4*1024*1024, max_pages=16;
 std::vector<Page> pages;
 size_t current=0, allocations=0;
 void Reset() { for(auto& p:pages)p.used=0;current=0; }
 UploadSlice Copy(const void* data,size_t size) {
  const size_t aligned=(size+255)&~size_t(255);
  while(current<max_pages && aligned<=page_size) {
   if(current==pages.size()) {
    auto b=[device newBufferWithLength:page_size options:MTLResourceStorageModeShared];
    if(!b)break;
    pages.push_back({b,0});++allocations;
   }
   auto& p=pages[current];
   if(aligned<=page_size-p.used) {
    size_t offset=p.used;p.used+=aligned;
    std::memcpy(static_cast<uint8_t*>(p.buffer.contents)+offset,data,size);
    return {p.buffer,offset};
   }
   ++current;
  }
  // Unusually large frames may exceed the retained pool. Command-buffer
  // ownership keeps these one-use buffers alive without growing the pool.
  ++allocations;
  return {[device newBufferWithBytes:data length:size options:MTLResourceStorageModeShared],0};
 }
};
UploadArena uploads;
using PerfClock=std::chrono::steady_clock;
bool PerfEnabled() { static bool enabled=std::getenv("NASCAR_METAL_PERF")!=nullptr;return enabled; }
double Milliseconds(PerfClock::time_point start) { return std::chrono::duration<double,std::milli>(PerfClock::now()-start).count(); }
const char* vs = R"(
#include <metal_stdlib>
using namespace metal;
struct V { float4 p; float4 a[9]; };
struct O {
 float4 p [[position]];
 float4 d0 [[user(locn0)]],d1 [[user(locn1)]],b0 [[user(locn2)]],b1 [[user(locn3)]];
 float4 t0 [[user(locn4)]],t1 [[user(locn5)]],t2 [[user(locn6)]],t3 [[user(locn7)]];
 float fog [[user(locn8)]];
};
struct ClearParams { float4 color; float depth; };
struct ClearResult { float4 color [[color(0)]]; float depth [[depth(any)]]; };
vertex float4 clear_vs(uint n [[vertex_id]]) {
 const float2 p[3] = {float2(-1,-1),float2(3,-1),float2(-1,3)};
 return float4(p[n],0,1);
}
fragment ClearResult clear_fs(constant ClearParams& p [[buffer(0)]]) {
 ClearResult o; o.color=p.color; o.depth=p.depth; return o;
}
// Presentation-only edge filtering: never feed the filtered image back into
// guest render targets, texture sampling, screenshots or surface copies.
kernel void fxaa(texture2d<float,access::sample> input [[texture(0)]],
                 texture2d<float,access::write> output [[texture(1)]],
                 uint2 p [[thread_position_in_grid]]) {
 if(p.x>=output.get_width() || p.y>=output.get_height())return;
 constexpr sampler linear(coord::normalized,address::clamp_to_edge,filter::linear);
 float2 step=1.0/float2(input.get_width(),input.get_height());
 float2 uv=(float2(p)+0.5)*step;
 float4 center=input.sample(linear,uv);
 float3 nw=input.sample(linear,uv+float2(-1,-1)*step).rgb;
 float3 ne=input.sample(linear,uv+float2(1,-1)*step).rgb;
 float3 sw=input.sample(linear,uv+float2(-1,1)*step).rgb;
 float3 se=input.sample(linear,uv+float2(1,1)*step).rgb;
 const float3 luma=float3(0.299,0.587,0.114);
 float m=dot(center.rgb,luma),a=dot(nw,luma),b=dot(ne,luma),c=dot(sw,luma),d=dot(se,luma);
 float low=min(m,min(min(a,b),min(c,d))),high=max(m,max(max(a,b),max(c,d)));
 if(high-low<max(0.0312,high*0.125)) { output.write(center,p);return; }
 float2 direction=float2(-((a+b)-(c+d)),(a+c)-(b+d));
 float reduce=max((a+b+c+d)*0.03125,1.0/128.0);
 direction=clamp(direction/(min(abs(direction.x),abs(direction.y))+reduce),float2(-8),float2(8))*step;
 float3 rgbA=0.5*(input.sample(linear,uv+direction*(-1.0/6.0)).rgb+
                  input.sample(linear,uv+direction*(1.0/6.0)).rgb);
 float3 rgbB=rgbA*0.5+0.25*(input.sample(linear,uv-direction*0.5).rgb+
                           input.sample(linear,uv+direction*0.5).rgb);
 float y=dot(rgbB,luma);
 output.write(float4(y<low || y>high ? rgbA : rgbB,center.a),p);
}
vertex O pass(uint n [[vertex_id]],constant V* v [[buffer(0)]],constant float4& surf [[buffer(1)]]) {
 O o; V a=v[n]; float w=a.p.w;
 o.p=float4((a.p.x*2/surf.x-1)*w,(1-a.p.y*2/surf.y)*w,a.p.z*surf.z*w,w);
 o.d0=a.a[0];o.d1=a.a[1];o.b0=a.a[2];o.b1=a.a[3];
 o.t0=a.a[5];o.t1=a.a[6];o.t2=a.a[7];o.t3=a.a[8];o.fog=a.a[4].x;
 return o;
})";
void EndEncoder() { if (encoder) { [encoder endEncoding];encoder=nil;encoded_target=nil;encoded_depth=nil; } }
void Flush() {
 EndEncoder();
 if (!commands) return;
 auto started=PerfClock::now();
 [commands commit]; [commands waitUntilCompleted];
 if(PerfEnabled())LOGI("metal wait: %.3f ms, upload buffer allocations %zu",Milliseconds(started),uploads.allocations);
 if (commands.error) LOGE("metal command: %s", commands.error.localizedDescription.UTF8String);
 commands=nil;
 // Reuse upload memory only after all GPU readers have completed.
 uploads.Reset();uploads.allocations=0;
}
void Start() { if (!commands) commands=[queue commandBuffer]; }
bool Init() {
 if (device) return true;
 device=MTLCreateSystemDefaultDevice(); if (!device) return false;
 queue=[device newCommandQueue]; NSError* error=nil;
 auto options=[MTLCompileOptions new]; options.fastMathEnabled=NO;
 auto library=[device newLibraryWithSource:[NSString stringWithUTF8String:vs] options:options error:&error];
 if (!library) { LOGE("metal vertex: %s",error.localizedDescription.UTF8String);return false; }
 vertex=[library newFunctionWithName:@"pass"];
 fxaa_function=[library newFunctionWithName:@"fxaa"];
 clear_vertex=[library newFunctionWithName:@"clear_vs"];
 clear_fragment=[library newFunctionWithName:@"clear_fs"];
 LOGR("metal race renderer: %s",device.name.UTF8String);return true;
}
Target& GetTarget(const gpu::Surface& s) {
 auto& t=targets[s.data & 0x03FFFFFF];
 gpu::TextureDesc d; gpu::Describe(s.header,d);
 uint32_t w=d.width,h=d.height;
 if (!w || !h) {w=640;h=480;}
 if (t.w!=w || t.h!=h) {
  Flush();t={};t.w=w;t.h=h;
  auto desc=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm width:w height:h mipmapped:NO];
  desc.storageMode=MTLStorageModeShared;desc.usage=MTLTextureUsageRenderTarget|MTLTextureUsageShaderRead;
  t.color=[device newTextureWithDescriptor:desc];
  desc.pixelFormat=MTLPixelFormatDepth32Float_Stencil8;desc.storageMode=MTLStorageModePrivate;
  t.depth=[device newTextureWithDescriptor:desc];
 }
 return t;
}
// Depth/stencil belongs to the guest depth surface, independently of color.
// Keep the per-color attachment only as a disabled-depth fallback.
id<MTLTexture> GetDepth(const gpu::State& s, Target& color) {
 if (!s.zs.data) return color.depth;
 gpu::TextureDesc desc; gpu::Describe(s.zs.header,desc);
 if (desc.width!=color.w || desc.height!=color.h) return color.depth;
 auto& depth=depth_targets[s.zs.data & 0x03FFFFFF];
 if (depth.w!=desc.width || depth.h!=desc.height) {
  Flush();depth.w=desc.width;depth.h=desc.height;
  auto td=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatDepth32Float_Stencil8 width:depth.w height:depth.h mipmapped:NO];
  td.storageMode=MTLStorageModePrivate;td.usage=MTLTextureUsageRenderTarget;
  depth.texture=[device newTextureWithDescriptor:td];
 }
 return depth.texture;
}
bool Run(NSString* path,NSArray<NSString*>* args) {
 NSTask* task=[NSTask new];task.executableURL=[NSURL fileURLWithPath:path];task.arguments=args;
 task.standardOutput=[NSFileHandle fileHandleWithNullDevice];
 NSError* error=nil;
 if (![task launchAndReturnError:&error]) {LOGE("shader translator: %s",error.localizedDescription.UTF8String);return false;}
 [task waitUntilExit];return task.terminationStatus==0;
}
id<MTLFunction> Function(uint64_t h,const std::string& hlsl_source,bool is_vertex) {
 if (auto it=shaders.find(h);it!=shaders.end())return it->second;
 auto started=PerfClock::now();
 auto dir=app::ExeDir()/"metal-cache"/"v2";std::filesystem::create_directories(dir);
 auto base=dir/((is_vertex ? "v_" : "")+std::to_string(h));auto msl=base;msl+=".metal";
 if (!std::filesystem::exists(msl)) {
  auto hlsl=base;hlsl+=is_vertex?".vert.hlsl":".frag.hlsl";auto spv=base;spv+=".spv";
  std::ofstream(hlsl)<<hlsl_source;
  auto str=[](const std::filesystem::path& p){return [NSString stringWithUTF8String:p.c_str()];};
  if (!Run(@"/opt/homebrew/bin/glslang",@[@"-D",@"-V",@"-S",is_vertex?@"vert":@"frag",@"-e",@"main",str(hlsl),@"-o",str(spv)]) ||
      !Run(@"/opt/homebrew/bin/spirv-cross",@[str(spv),@"--msl",@"--msl-decoration-binding",@"--output",str(msl)])) return nil;
 }
 std::ifstream file(msl);std::stringstream source;source<<file.rdbuf();NSError* error=nil;
 auto options=[MTLCompileOptions new];options.fastMathEnabled=NO;
 auto library=[device newLibraryWithSource:[NSString stringWithUTF8String:source.str().c_str()] options:options error:&error];
 if (!library) {LOGE("metal shader %llu: %s",h,error.localizedDescription.UTF8String);return nil;}
 auto f=[library newFunctionWithName:@"main0"];shaders[h]=f;
 if(PerfEnabled())LOGI("metal shader: %s %llu %.3f ms",is_vertex?"vertex":"pixel",h,Milliseconds(started));
 return f;
}
id<MTLFunction> Fragment(const gpu::PixelKey& key) {
 auto h=gpu::Hash(&key,sizeof(key));
 if(auto it=shaders.find(h);it!=shaders.end())return it->second;
 return Function(h,gpu::PixelHlsl(key),false);
}
uint64_t VertexKey(const gpu::State& s,uint16_t regs) {
 return gpu::Hash(&regs,sizeof(regs),gpu::Hash(s.vs->program.data(),s.vs->program.size()*4)) ^ (1ull<<63);
}
id<MTLFunction> GuestVertex(const gpu::State& s,uint16_t regs) {
 auto h=VertexKey(s,regs);
 if(auto it=shaders.find(h);it!=shaders.end())return it->second;
 return Function(h,gpu::VertexProgramHlsl(s.vs->program,regs),true);
}
MTLBlendFactor Factor(uint32_t n) {
 switch(n){case 0:return MTLBlendFactorZero;case 1:return MTLBlendFactorOne;
 case 0x300:return MTLBlendFactorSourceColor;case 0x301:return MTLBlendFactorOneMinusSourceColor;
 case 0x302:return MTLBlendFactorSourceAlpha;case 0x303:return MTLBlendFactorOneMinusSourceAlpha;
 case 0x304:return MTLBlendFactorDestinationAlpha;case 0x305:return MTLBlendFactorOneMinusDestinationAlpha;
 case 0x306:return MTLBlendFactorDestinationColor;case 0x307:return MTLBlendFactorOneMinusDestinationColor;
 case 0x308:return MTLBlendFactorSourceAlphaSaturated;
 case 0x8001:return MTLBlendFactorBlendColor;case 0x8002:return MTLBlendFactorOneMinusBlendColor;
 case 0x8003:return MTLBlendFactorBlendAlpha;case 0x8004:return MTLBlendFactorOneMinusBlendAlpha;default:return MTLBlendFactorOne;}
}
MTLBlendOperation Operation(uint32_t n) {
 switch(n){case 0x800A:return MTLBlendOperationSubtract;case 0x800B:return MTLBlendOperationReverseSubtract;
 case 0x8007:return MTLBlendOperationMin;case 0x8008:return MTLBlendOperationMax;default:return MTLBlendOperationAdd;}
}
}
bool Enabled() { static bool enabled=std::getenv("NASCAR_METAL") && std::strcmp(std::getenv("NASCAR_METAL"),"0")!=0;return enabled; }
bool Available() { return Enabled() && Init(); }
bool Program(const gpu::State& s,uint16_t regs) {
 if (!Enabled() || (!std::getenv("NASCAR_METAL_VERTEX") || std::strcmp(std::getenv("NASCAR_METAL_VERTEX"),"0")==0) || !s.vs || !Init()) return false;
 @autoreleasepool {return GuestVertex(s,regs)!=nil;}
}
void Clear(const gpu::State& s,uint32_t count,const uint8_t* rects,uint32_t flags,uint32_t color,float z,uint32_t stencil) {
 if (!Enabled() || !Init() || !s.rt.data)return;
 @autoreleasepool {
 auto& t=GetTarget(s.rt);
 auto depth_texture=GetDepth(s,t);
 const bool whole=!count && s.viewport.x==0 && s.viewport.y==0 && s.viewport.w>=t.w && s.viewport.h>=t.h;
 if (!whole || ((flags&0xF0)!=0 && (flags&0xF0)!=0xF0)) {
  // Load actions clear an entire attachment. A masked or partial clear needs
  // a scissored draw so pixels and channels outside the request survive.
  auto& pipeline=clear_pipelines[flags&0xF0];
  if(!pipeline) {
   auto pd=[MTLRenderPipelineDescriptor new];pd.vertexFunction=clear_vertex;pd.fragmentFunction=clear_fragment;
   pd.depthAttachmentPixelFormat=MTLPixelFormatDepth32Float_Stencil8;pd.stencilAttachmentPixelFormat=MTLPixelFormatDepth32Float_Stencil8;
   pd.colorAttachments[0].pixelFormat=MTLPixelFormatRGBA8Unorm;
   pd.colorAttachments[0].writeMask=MTLColorWriteMask((flags&0x10?8:0)|(flags&0x20?4:0)|(flags&0x40?2:0)|(flags&0x80?1:0));
   NSError* error=nil;pipeline=[device newRenderPipelineStateWithDescriptor:pd error:&error];
   if(!pipeline){LOGE("metal partial clear: %s",error.localizedDescription.UTF8String);return;}
  }
  auto& depth=clear_depths[flags&3];
  if(!depth) {
   auto d=[MTLDepthStencilDescriptor new];d.depthCompareFunction=MTLCompareFunctionAlways;d.depthWriteEnabled=(flags&1)!=0;
   if(flags&2) {
    auto st=[MTLStencilDescriptor new];st.stencilCompareFunction=MTLCompareFunctionAlways;st.writeMask=255;
    st.depthStencilPassOperation=MTLStencilOperationReplace;d.frontFaceStencil=st;d.backFaceStencil=st;
   }
   depth=[device newDepthStencilStateWithDescriptor:d];
  }
  EndEncoder();Start();auto pass=[MTLRenderPassDescriptor renderPassDescriptor];
  pass.colorAttachments[0].texture=t.color;pass.colorAttachments[0].loadAction=MTLLoadActionLoad;pass.colorAttachments[0].storeAction=MTLStoreActionStore;
  pass.depthAttachment.texture=depth_texture;pass.depthAttachment.loadAction=MTLLoadActionLoad;pass.depthAttachment.storeAction=MTLStoreActionStore;
  pass.stencilAttachment.texture=depth_texture;pass.stencilAttachment.loadAction=MTLLoadActionLoad;pass.stencilAttachment.storeAction=MTLStoreActionStore;
  auto e=[commands renderCommandEncoderWithDescriptor:pass];[e setRenderPipelineState:pipeline];[e setDepthStencilState:depth];
  [e setStencilReferenceValue:stencil&255];[e setCullMode:MTLCullModeNone];
  [e setViewport:MTLViewport{0,0,double(t.w),double(t.h),0,1}];
  const float params[8]={float(color>>16&255)/255,float(color>>8&255)/255,float(color&255)/255,float(color>>24)/255,z,0,0,0};
  [e setFragmentBytes:params length:sizeof(params) atIndex:0];
  for(uint32_t i=0;i<(count&&rects?count:1);++i) {
   int32_t r[4];
   if(count&&rects)std::memcpy(r,rects+i*16,16);
   else {r[0]=s.viewport.x;r[1]=s.viewport.y;r[2]=s.viewport.x+s.viewport.w;r[3]=s.viewport.y+s.viewport.h;}
   int l=std::max(r[0],0),top=std::max(r[1],0),right=std::min(r[2],int(t.w)),bottom=std::min(r[3],int(t.h));
   if(l>=right||top>=bottom)continue;
   [e setScissorRect:MTLScissorRect{NSUInteger(l),NSUInteger(top),NSUInteger(right-l),NSUInteger(bottom-top)}];
   [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
  }
  [e endEncoding];t.dirty=true;return;
 }
 EndEncoder();Start();auto pass=[MTLRenderPassDescriptor renderPassDescriptor];
 pass.colorAttachments[0].texture=t.color;pass.colorAttachments[0].loadAction=(flags&0xF0)?MTLLoadActionClear:MTLLoadActionLoad;
 pass.colorAttachments[0].storeAction=MTLStoreActionStore;
 pass.colorAttachments[0].clearColor=MTLClearColorMake(float(color>>16&255)/255,float(color>>8&255)/255,float(color&255)/255,float(color>>24)/255);
 pass.depthAttachment.texture=depth_texture;pass.depthAttachment.loadAction=(flags&1)?MTLLoadActionClear:MTLLoadActionLoad;
 pass.depthAttachment.storeAction=MTLStoreActionStore;pass.depthAttachment.clearDepth=z;
 pass.stencilAttachment.texture=depth_texture;pass.stencilAttachment.loadAction=(flags&2)?MTLLoadActionClear:MTLLoadActionLoad;
 pass.stencilAttachment.storeAction=MTLStoreActionStore;pass.stencilAttachment.clearStencil=stencil;
 [[commands renderCommandEncoderWithDescriptor:pass] endEncoding];t.dirty=true;
 }
}
bool Draw(const gpu::State& s,const std::vector<Vertex>& vertices,const std::vector<uint32_t>& indices,
          const gpu::PixelKey& key,const gpu::DrawConstants& dc,const Texture textures[4],uint32_t width,uint32_t height,const gpu::Assembled* raw) {
 if (!Enabled() || !Init() || !s.rt.data)return false;
 @autoreleasepool {
 auto simple=[&](uint32_t m){return s.simple[m>>2];};
 auto fragment=Fragment(key);if (!fragment)return false;
 uint32_t settings[]={simple(gpu::kMBlendEnable),simple(gpu::kMSrcBlend),simple(gpu::kMDestBlend),simple(gpu::kMBlendOp),simple(gpu::kMColorWriteEnable)};
 uint64_t hash=gpu::Hash(settings,sizeof(settings),gpu::Hash(&key,sizeof(key)));
 if(raw) {auto vh=VertexKey(s,raw->regs);hash=gpu::Hash(&vh,sizeof(vh),hash);}
 auto& pipeline=pipelines[hash];
 if (!pipeline) {
  auto pd=[MTLRenderPipelineDescriptor new];pd.vertexFunction=raw?GuestVertex(s,raw->regs):vertex;pd.fragmentFunction=fragment;
  if(raw){
   auto vd=[MTLVertexDescriptor vertexDescriptor];uint32_t n=std::popcount(raw->regs);
   for(uint32_t i=0;i<n;++i){vd.attributes[i].format=MTLVertexFormatFloat4;vd.attributes[i].offset=i*16;vd.attributes[i].bufferIndex=2;}
   vd.layouts[2].stride=n*16;pd.vertexDescriptor=vd;
  }
  pd.depthAttachmentPixelFormat=MTLPixelFormatDepth32Float_Stencil8;pd.stencilAttachmentPixelFormat=MTLPixelFormatDepth32Float_Stencil8;
  auto c=pd.colorAttachments[0];c.pixelFormat=MTLPixelFormatRGBA8Unorm;c.blendingEnabled=settings[0]!=0;
  c.sourceRGBBlendFactor=Factor(settings[1]);c.sourceAlphaBlendFactor=Factor(settings[1]);
  c.destinationRGBBlendFactor=Factor(settings[2]);c.destinationAlphaBlendFactor=Factor(settings[2]);
  c.rgbBlendOperation=Operation(settings[3]);c.alphaBlendOperation=Operation(settings[3]);
  uint32_t cw=settings[4];c.writeMask=MTLColorWriteMask((cw&0x10000?8:0)|(cw&0x100?4:0)|(cw&1?2:0)|(cw&0x1000000?1:0));
  NSError* error=nil;pipeline=[device newRenderPipelineStateWithDescriptor:pd error:&error];
  if (!pipeline){LOGE("metal pipeline: %s",error.localizedDescription.UTF8String);return false;}
 }
 uint32_t depthkey[]={s.rs[gpu::kRsZEnable],simple(gpu::kMZWriteEnable),simple(gpu::kMZFunc),
  s.rs[gpu::kRsStencilEnable],simple(gpu::kMStencilFunc),simple(gpu::kMStencilMask),simple(gpu::kMStencilWriteMask),
  s.rs[gpu::kRsStencilFail],simple(gpu::kMStencilZFail),simple(gpu::kMStencilPass)};
 auto& depth=depths[gpu::Hash(depthkey,sizeof(depthkey))];
 if (!depth) {
  auto d=[MTLDepthStencilDescriptor new];d.depthCompareFunction=depthkey[0]?MTLCompareFunction(depthkey[2]&7):MTLCompareFunctionAlways;
  d.depthWriteEnabled=depthkey[0]&&depthkey[1];
  if(depthkey[3]){
   auto stencil=[MTLStencilDescriptor new];stencil.stencilCompareFunction=MTLCompareFunction(depthkey[4]&7);
   stencil.readMask=depthkey[5]&255;stencil.writeMask=depthkey[6]&255;
   auto op=[](uint32_t n){switch(n){case 0:return MTLStencilOperationZero;case 0x1E01:return MTLStencilOperationReplace;
    case 0x1E02:return MTLStencilOperationIncrementClamp;case 0x1E03:return MTLStencilOperationDecrementClamp;
    case 0x150A:return MTLStencilOperationInvert;case 0x8507:return MTLStencilOperationIncrementWrap;
    case 0x8508:return MTLStencilOperationDecrementWrap;default:return MTLStencilOperationKeep;}};
   stencil.stencilFailureOperation=op(depthkey[7]);stencil.depthFailureOperation=op(depthkey[8]);stencil.depthStencilPassOperation=op(depthkey[9]);
   d.frontFaceStencil=stencil;d.backFaceStencil=stencil;
  }
  depth=[device newDepthStencilStateWithDescriptor:d];
 }
 auto& target=GetTarget(s.rt);
 auto depth_texture=GetDepth(s,target);
 id<MTLTexture> bound[4]={nil,nil,nil,nil};
 for(int i=0;i<4;++i){
  const auto& t=textures[i];
  if(!key.tex[i].kind)continue;
  uint32_t physical=t.guest_data&0x03FFFFFF;
  auto it=targets.find(physical);
  if(it!=targets.end() && it->second.color!=target.color){bound[i]=it->second.color;continue;}
  uint64_t th=t.hash;
  id<MTLTexture> image=images.Find(th);
  if(!image){
   auto td=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA32Float width:t.width height:t.height mipmapped:NO];
   if(t.faces==6)td.textureType=MTLTextureTypeCube;
   td.storageMode=MTLStorageModeShared;td.usage=MTLTextureUsageShaderRead;image=[device newTextureWithDescriptor:td];
   for(uint32_t f=0;f<t.faces;++f){
    if(!t.rgba[f])continue;
    [image replaceRegion:MTLRegionMake2D(0,0,t.width,t.height) mipmapLevel:0 slice:f withBytes:t.rgba[f] bytesPerRow:t.width*16 bytesPerImage:t.width*t.height*16];
   }
   images.Insert(th,image);
  }
  bound[i]=image;
 }
 if (!encoder || encoded_target != target.color || encoded_depth != depth_texture) {
 EndEncoder();
 Start();auto pass=[MTLRenderPassDescriptor renderPassDescriptor];
 pass.colorAttachments[0].texture=target.color;pass.colorAttachments[0].loadAction=MTLLoadActionLoad;pass.colorAttachments[0].storeAction=MTLStoreActionStore;
 pass.depthAttachment.texture=depth_texture;pass.depthAttachment.loadAction=MTLLoadActionLoad;pass.depthAttachment.storeAction=MTLStoreActionStore;
 pass.stencilAttachment.texture=depth_texture;pass.stencilAttachment.loadAction=MTLLoadActionLoad;pass.stencilAttachment.storeAction=MTLStoreActionStore;
 encoder=[commands renderCommandEncoderWithDescriptor:pass];encoded_target=target.color;encoded_depth=depth_texture;
 }
 [encoder setRenderPipelineState:pipeline];[encoder setDepthStencilState:depth];
 [encoder setStencilReferenceValue:simple(gpu::kMStencilRef)&255];
 uint32_t cull=s.rs[gpu::kRsCullMode];
 [encoder setFrontFacingWinding:cull==0x900?MTLWindingCounterClockwise:MTLWindingClockwise];
 [encoder setCullMode:cull?MTLCullModeBack:MTLCullModeNone];
 [encoder setViewport:MTLViewport{0,0,double(width),double(height),0,1}];
 const void* vertex_bytes=raw?static_cast<const void*>(raw->vertices.data()):static_cast<const void*>(vertices.data());
 size_t vertex_size=raw?raw->vertices.size()*sizeof(float):vertices.size()*sizeof(Vertex);
 auto vb=uploads.Copy(vertex_bytes,vertex_size);
 auto ib=uploads.Copy(indices.data(),indices.size()*4);
 auto constants=uploads.Copy(&dc,sizeof(dc));
 if(raw){
  auto vsc=uploads.Copy(s.vsc.data(),sizeof(s.vsc));
  [encoder setVertexBuffer:vsc.buffer offset:vsc.offset atIndex:0];[encoder setVertexBuffer:vb.buffer offset:vb.offset atIndex:2];
  [encoder setVertexBuffer:constants.buffer offset:constants.offset atIndex:1];
 }else{
  [encoder setVertexBuffer:vb.buffer offset:vb.offset atIndex:0];[encoder setVertexBytes:dc.surf length:16 atIndex:1];
 }
 [encoder setFragmentBuffer:constants.buffer offset:constants.offset atIndex:1];
 uint32_t bc=simple(gpu::kMBlendColor);[encoder setBlendColorRed:float(bc>>16&255)/255 green:float(bc>>8&255)/255 blue:float(bc&255)/255 alpha:float(bc>>24)/255];
 for(int i=0;i<4;++i){
  if(!key.tex[i].kind)continue;
  [encoder setFragmentTexture:bound[i] atIndex:i];
  auto& t=textures[i];uint32_t sk[]={t.address_u,t.address_v,t.mag,t.min};auto& sampler=samplers[gpu::Hash(sk,sizeof(sk))];
  if(!sampler){
   auto sd=[MTLSamplerDescriptor new];auto addr=[](uint32_t a){return a==1?MTLSamplerAddressModeRepeat:a==2?MTLSamplerAddressModeMirrorRepeat:a==4?MTLSamplerAddressModeClampToZero:MTLSamplerAddressModeClampToEdge;};
   sd.sAddressMode=addr(t.address_u);sd.tAddressMode=addr(t.address_v);sd.rAddressMode=MTLSamplerAddressModeClampToEdge;
   sd.magFilter=t.mag<2?MTLSamplerMinMagFilterNearest:MTLSamplerMinMagFilterLinear;
   sd.minFilter=t.min<2?MTLSamplerMinMagFilterNearest:MTLSamplerMinMagFilterLinear;
   sampler=[device newSamplerStateWithDescriptor:sd];
  }
  [encoder setFragmentSamplerState:sampler atIndex:i];
 }
 struct Rect{int l,t,r,b;};std::vector<Rect> regions{{int(s.viewport.x),int(s.viewport.y),int(s.viewport.x+s.viewport.w),int(s.viewport.y+s.viewport.h)}};
 if(s.scissor_count){
  if(!s.scissor_exclusive){regions.clear();for(uint32_t i=0;i<s.scissor_count;++i){auto r=&s.scissors[i*4];regions.push_back({int(r[0]),int(r[1]),int(r[2]),int(r[3])});}}
  else for(uint32_t i=0;i<s.scissor_count;++i){
   auto r=&s.scissors[i*4];std::vector<Rect> split;
   for(auto a:regions){int l=std::max(a.l,int(r[0])),t=std::max(a.t,int(r[1])),rr=std::min(a.r,int(r[2])),b=std::min(a.b,int(r[3]));
    if(l>=rr||t>=b){split.push_back(a);continue;}
    split.push_back({a.l,a.t,a.r,t});split.push_back({a.l,b,a.r,a.b});split.push_back({a.l,t,l,b});split.push_back({rr,t,a.r,b});}
   regions=std::move(split);
  }
 }
 for(auto r:regions){r.l=std::max(r.l,0);r.t=std::max(r.t,0);r.r=std::min(r.r,int(width));r.b=std::min(r.b,int(height));if(r.l>=r.r||r.t>=r.b)continue;
  [encoder setScissorRect:MTLScissorRect{NSUInteger(r.l),NSUInteger(r.t),NSUInteger(r.r-r.l),NSUInteger(r.b-r.t)}];
  [encoder drawIndexedPrimitives:MTLPrimitiveTypeTriangle indexCount:indices.size() indexType:MTLIndexTypeUInt32 indexBuffer:ib.buffer indexBufferOffset:ib.offset];
 }
 target.dirty=true;return true;
 }
}
namespace {
bool ApplyFxaa(std::vector<uint8_t>& pixels,uint32_t w,uint32_t h) {
 if(!w || !h || pixels.size()!=size_t(w)*h*4 || !Init())return false;
 @autoreleasepool {
  if(!fxaa_pipeline) {
   NSError* error=nil;fxaa_pipeline=[device newComputePipelineStateWithFunction:fxaa_function error:&error];
   if(!fxaa_pipeline){LOGE("metal FXAA: %s",error.localizedDescription.UTF8String);return false;}
  }
  if(!fxaa_input || fxaa_input.width!=w || fxaa_input.height!=h) {
   auto desc=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm width:w height:h mipmapped:NO];
   desc.storageMode=MTLStorageModeShared;desc.usage=MTLTextureUsageShaderRead;
   fxaa_input=[device newTextureWithDescriptor:desc];
   desc.usage=MTLTextureUsageShaderWrite;fxaa_output=[device newTextureWithDescriptor:desc];
  }
  if(!fxaa_input || !fxaa_output)return false;
  auto started=PerfClock::now();
  [fxaa_input replaceRegion:MTLRegionMake2D(0,0,w,h) mipmapLevel:0 withBytes:pixels.data() bytesPerRow:w*4];
  auto command=[queue commandBuffer];auto e=[command computeCommandEncoder];
  [e setComputePipelineState:fxaa_pipeline];[e setTexture:fxaa_input atIndex:0];[e setTexture:fxaa_output atIndex:1];
  [e dispatchThreads:MTLSizeMake(w,h,1) threadsPerThreadgroup:MTLSizeMake(8,8,1)];
  [e endEncoding];[command commit];[command waitUntilCompleted];
  if(command.error){LOGE("metal FXAA: %s",command.error.localizedDescription.UTF8String);return false;}
  [fxaa_output getBytes:pixels.data() bytesPerRow:w*4 fromRegion:MTLRegionMake2D(0,0,w,h) mipmapLevel:0];
  if(PerfEnabled())LOGI("metal FXAA presentation: %.3f ms",Milliseconds(started));
  return true;
 }
}
}
void FilterPresentation(std::vector<uint8_t>& pixels,uint32_t w,uint32_t h) {
 static const bool enabled=[] {const char* value=std::getenv("NASCAR_FXAA");return value && std::strcmp(value,"1")==0;}();
 if(enabled && Enabled())ApplyFxaa(pixels,w,h);
}
bool CheckPresentationFilter() {
 if(!Available())return false;
 // Odd dimensions exercise compute-grid bounds and texture resize handling.
 const uint32_t w=65,h=63;
 std::vector<uint8_t> pixels(w*h*4,127),original=pixels;
 if(!ApplyFxaa(pixels,w,h) || pixels!=original)return false;
 for(uint32_t y=0;y<h;++y)for(uint32_t x=0;x<w;++x) {
  size_t at=(size_t(y)*w+x)*4;
  for(int c=0;c<3;++c)pixels[at+c]=x>y?255:0;
  pixels[at+3]=255;
 }
 original=pixels;
 FilterPresentation(pixels,w,h);
 const char* option=std::getenv("NASCAR_FXAA");
 const bool enabled=option && std::strcmp(option,"1")==0;
 if(enabled ? pixels==original : pixels!=original)return false;
 pixels=original;
 if(!ApplyFxaa(pixels,w,h))return false;
 size_t smoothed=0;
 for(uint32_t y=0;y<h;++y)for(uint32_t x=0;x<w;++x) {
  size_t at=(size_t(y)*w+x)*4;
  if(pixels[at]!=0 && pixels[at]!=255)++smoothed;
  if(pixels[at+3]!=255 || pixels[at]!=pixels[at+1] || pixels[at]!=pixels[at+2])return false;
  if(std::abs(int(x)-int(y))>8 && pixels[at]!=original[at])return false;
 }
 if(!smoothed)return false;
 std::vector<uint8_t> small(3*5*4,53),same=small;
 if(!ApplyFxaa(small,3,5) || small!=same)return false;
 // Include upload, compute, synchronization and readback in the cost estimate.
 std::vector<uint8_t> frame(640*480*4,127);
 if(!ApplyFxaa(frame,640,480))return false; // warm resources and pipeline
 auto started=PerfClock::now();
 for(int i=0;i<10;++i)if(!ApplyFxaa(frame,640,480))return false;
 std::printf("Metal FXAA: warm 640x480 presentation filter %.3f ms/frame (10 flat frames, not a race benchmark)\n",Milliseconds(started)/10);
 std::puts("Metal FXAA: diagonal edge smoothing, flat colors, alpha, odd sizes and resizing passed");
 return true;
}
bool CheckUploads() {
 if(!Available())return false;
 @autoreleasepool {
  UploadArena arena;
  std::vector<uint8_t> data(4096,0x5A);
  std::vector<UploadSlice> slices;
  auto started=PerfClock::now();
  for(int i=0;i<5000;++i) {
   data[0]=uint8_t(i);slices.push_back(arena.Copy(data.data(),data.size()));
  }
  double pooled=Milliseconds(started);
  for(size_t i=0;i<slices.size();++i) {
   auto a=slices[i];if(!a.buffer || a.offset%256)return false;
   auto bytes=static_cast<const uint8_t*>(a.buffer.contents)+a.offset;
   if(bytes[0]!=uint8_t(i) || bytes[4095]!=0x5A)return false;
  }
  if(arena.allocations!=5)return false;
  // GPU copies validate nonzero offsets and completion before arena reuse.
  auto result=[device newBufferWithLength:20000 options:MTLResourceStorageModeShared];
  auto command=[queue commandBuffer];auto blit=[command blitCommandEncoder];
  for(size_t i=0;i<slices.size();++i)
   [blit copyFromBuffer:slices[i].buffer sourceOffset:slices[i].offset toBuffer:result destinationOffset:i*4 size:4];
  [blit endEncoding];[command commit];[command waitUntilCompleted];
  if(command.error)return false;
  for(size_t i=0;i<slices.size();++i)if(static_cast<const uint8_t*>(result.contents)[i*4]!=uint8_t(i))return false;
  arena.Reset();auto reused=arena.Copy(data.data(),data.size());
  if(reused.buffer!=slices[0].buffer || reused.offset || arena.allocations!=5)return false;
  started=PerfClock::now();
  for(int i=0;i<5000;++i) { @autoreleasepool {
   auto buffer=[device newBufferWithBytes:data.data() length:data.size() options:MTLResourceStorageModeShared];
   if(!buffer)return false;
  } }
  double individual=Milliseconds(started);
  // Oversized and overflow uploads must not grow the retained 64 MiB pool.
  {
   UploadArena bounded;std::vector<uint8_t> large(UploadArena::page_size+256,0xA5);
   auto oversized=bounded.Copy(large.data(),large.size());
   if(!oversized.buffer || !bounded.pages.empty())return false;
   for(size_t i=0;i<UploadArena::max_pages+1;++i) {
    auto a=bounded.Copy(large.data(),UploadArena::page_size);
    if(!a.buffer || static_cast<const uint8_t*>(a.buffer.contents)[UploadArena::page_size-1]!=0xA5)return false;
   }
   if(bounded.pages.size()!=UploadArena::max_pages)return false;
  }
  std::printf("Metal upload benchmark: 5000 x 4 KiB, individual %.3f ms vs pooled %.3f ms; 5000 vs 5 allocations; GPU offsets/reuse passed\n",individual,pooled);
  return true;
 }
}
bool CheckTextureCache() {
 if(!Available())return false;
 @autoreleasepool {
  auto desc=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA32Float width:8 height:8 mipmapped:NO];
  desc.storageMode=MTLStorageModeShared;desc.usage=MTLTextureUsageShaderRead;
  auto texture=[device newTextureWithDescriptor:desc];if(!texture)return false;
  ImageCache cache;cache.budget=texture.allocatedSize*3;cache.limit=100;
  cache.Insert(1,texture);cache.Insert(2,texture);cache.Insert(3,texture);
  if(!cache.Find(1))return false;
  cache.Insert(4,texture);
  if(cache.Find(2) || !cache.Find(1) || !cache.Find(3) || !cache.Find(4))return false;
  // Simulate changing texture contents across a long session.
  for(uint64_t i=5;i<10005;++i) {
   cache.Insert(i,texture);
   if(cache.bytes>cache.budget || cache.entries.size()>3 || cache.recent.size()!=cache.entries.size())return false;
  }
  const size_t before=cache.bytes;
  cache.Insert(10004,texture);
  if(cache.bytes!=before || cache.entries.size()!=3)return false;
  cache.budget=texture.allocatedSize-1;
  ImageCache tiny;tiny.budget=cache.budget;tiny.Insert(1,texture);
  if(!tiny.entries.empty() || tiny.bytes)return false;
  ImageCache count_limited;count_limited.limit=2;
  for(uint64_t i=0;i<10;++i)count_limited.Insert(i,texture);
  if(count_limited.entries.size()!=2 || count_limited.Find(7) || !count_limited.Find(9))return false;
  std::puts("Metal texture cache: LRU eviction, byte/count limits, oversized bypass and 10000 updates passed");
  return true;
 }
}
bool Read(const gpu::Surface& s,std::vector<uint8_t>& out,uint32_t& w,uint32_t& h) {
 if(!Enabled()||!device)return false;
 auto it=targets.find(s.data&0x03FFFFFF);if(it==targets.end()||!it->second.dirty)return false;
 Flush();auto& t=it->second;w=t.w;h=t.h;out.resize(size_t(w)*h*4);
 [t.color getBytes:out.data() bytesPerRow:w*4 fromRegion:MTLRegionMake2D(0,0,w,h) mipmapLevel:0];
 t.dirty=false;return true;
}
}
