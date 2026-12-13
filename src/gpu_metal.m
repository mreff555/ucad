#import <AppKit/AppKit.h>
#import <Metal/Metal.h>
#import <QuartzCore/CAMetalLayer.h>
#import <CoreGraphics/CoreGraphics.h>
#import <objc/runtime.h>

#include "ucad.h"
#include "native.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { UCAD_FRAMES = 3, UCAD_FRAME_BYTES = 4 * 1024 * 1024 };

static const char *kShader =
    "#include <metal_stdlib>\n"
    "using namespace metal;\n"
    "struct PC { float4 fb; };\n"
    "struct VOut {\n"
    "    float4 pos [[position]];\n"
    "    float4 color;\n"
    "    float2 uv;\n"
    "};\n"
    "struct Quad { float4 box; float4 uv; float4 color; float4 edges; };\n"
    "struct LineV { float4 xy; float4 color; };\n"
    "static float2 corner_of(uint vid) {\n"
    "    float2 c[6] = { float2(0,0), float2(1,0), float2(0,1),\n"
    "                    float2(1,0), float2(1,1), float2(0,1) };\n"
    "    return c[vid];\n"
    "}\n"
    "static float2 to_ndc(float2 p, constant PC &pc) {\n"
    "    float x = p.x / pc.fb.x * 2.0 - 1.0;\n"
    "    float y = pc.fb.z * (1.0 - p.y / pc.fb.y * 2.0);\n"
    "    return float2(x, y);\n"
    "}\n"
    "vertex VOut vs_quad(uint vid [[vertex_id]], uint iid [[instance_id]],\n"
    "                    constant PC &pc [[buffer(0)]], const device Quad *quads [[buffer(1)]]) {\n"
    "    Quad q = quads[iid];\n"
    "    float2 corner = corner_of(vid);\n"
    "    float2 p = q.box.xy + corner.x * q.edges.xy + corner.y * q.edges.zw;\n"
    "    float2 uv = q.uv.xy + corner * (q.uv.zw - q.uv.xy);\n"
    "    VOut o;\n"
    "    o.pos = float4(to_ndc(p, pc), 0.0, 1.0);\n"
    "    o.color = q.color;\n"
    "    o.uv = uv;\n"
    "    return o;\n"
    "}\n"
    "vertex VOut vs_line(uint vid [[vertex_id]], constant PC &pc [[buffer(0)]],\n"
    "                    const device LineV *verts [[buffer(1)]]) {\n"
    "    LineV v = verts[vid];\n"
    "    VOut o;\n"
    "    o.pos = float4(to_ndc(v.xy.xy, pc), 0.0, 1.0);\n"
    "    o.color = v.color;\n"
    "    o.uv = float2(0.0);\n"
    "    return o;\n"
    "}\n"
    "fragment float4 fs_solid(VOut in [[stage_in]]) { return in.color; }\n"
    "fragment float4 fs_glyph(VOut in [[stage_in]], texture2d<float> font [[texture(0)]],\n"
    "                         sampler smp [[sampler(0)]]) {\n"
    "    float coverage = font.sample(smp, in.uv).r;\n"
    "    return float4(in.color.rgb, in.color.a * coverage);\n"
    "}\n";

typedef struct GpuQuad {
    float box[4];
    float uv[4];
    float color[4];
    float edges[4];
} GpuQuad;

typedef struct GpuLineV {
    float xy[4];
    float color[4];
} GpuLineV;

typedef struct Pc {
    float fb[4];
} Pc;

struct UcadGpu {
    id<MTLDevice> device;
    id<MTLCommandQueue> queue;
    id<MTLRenderPipelineState> solid;
    id<MTLRenderPipelineState> glyph;
    id<MTLRenderPipelineState> lines;
    id<MTLRenderPipelineState> tris;
    id<MTLSamplerState> sampler;
    id<MTLTexture> font;
    id<MTLBuffer> buffer;
    CAMetalLayer *layer;
    id<MTLTexture> target;
    id<MTLCommandBuffer> command;
    id<MTLRenderCommandEncoder> encoder;
    NSAutoreleasePool *pool;
    dispatch_semaphore_t semaphore;
    int frame;
    int reject;
    int is_offscreen;
    size_t bump;
    uint32_t width;
    uint32_t height;
    float y_sign;
    char device_name[128];
};

static id<MTLRenderPipelineState> make_pipeline(id<MTLDevice> device, id<MTLLibrary> library,
                                                NSString *vertex, NSString *fragment,
                                                MTLPrimitiveTopologyClass topology,
                                                MTLPixelFormat format)
{
    NSError *error = nil;
    MTLRenderPipelineDescriptor *desc = [[MTLRenderPipelineDescriptor alloc] init];
    desc.vertexFunction = [library newFunctionWithName:vertex];
    desc.fragmentFunction = [library newFunctionWithName:fragment];
    desc.colorAttachments[0].pixelFormat = format;
    desc.colorAttachments[0].blendingEnabled = YES;
    desc.colorAttachments[0].sourceRGBBlendFactor = MTLBlendFactorSourceAlpha;
    desc.colorAttachments[0].destinationRGBBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
    desc.colorAttachments[0].sourceAlphaBlendFactor = MTLBlendFactorOne;
    desc.colorAttachments[0].destinationAlphaBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
    desc.inputPrimitiveTopology = topology;
    id<MTLRenderPipelineState> pipeline = [device newRenderPipelineStateWithDescriptor:desc error:&error];
    if (!pipeline) {
        fprintf(stderr, "ucad metal: pipeline %s (%s)\n",
                error.localizedDescription.UTF8String, vertex.UTF8String);
    }
    [desc.vertexFunction release];
    [desc.fragmentFunction release];
    [desc release];
    return pipeline;
}

static int build_pipelines(UcadGpu *gpu, MTLPixelFormat format)
{
    NSError *error = nil;
    id<MTLLibrary> library = [gpu->device newLibraryWithSource:@(kShader) options:nil error:&error];
    if (!library) {
        fprintf(stderr, "ucad metal: shader compile failed: %s\n",
                error.localizedDescription.UTF8String);
        return 0;
    }
    gpu->solid = make_pipeline(gpu->device, library, @"vs_quad", @"fs_solid",
                               MTLPrimitiveTopologyClassTriangle, format);
    gpu->glyph = make_pipeline(gpu->device, library, @"vs_quad", @"fs_glyph",
                               MTLPrimitiveTopologyClassTriangle, format);
    gpu->lines = make_pipeline(gpu->device, library, @"vs_line", @"fs_solid",
                               MTLPrimitiveTopologyClassLine, format);
    gpu->tris = make_pipeline(gpu->device, library, @"vs_line", @"fs_solid",
                              MTLPrimitiveTopologyClassTriangle, format);
    [library release];
    return gpu->solid && gpu->glyph && gpu->lines && gpu->tris;
}

static int upload_font(UcadGpu *gpu)
{
    uint8_t *pixels = NULL;
    int width = 0;
    int height = 0;
    if (!ucad_font_atlas(&pixels, &width, &height)) {
        return 0;
    }
    MTLTextureDescriptor *desc = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatR8Unorm
                                                                                     width:(NSUInteger)width
                                                                                    height:(NSUInteger)height
                                                                                 mipmapped:NO];
    desc.usage = MTLTextureUsageShaderRead;
    /* Intel Macs reject shared textures. Managed is the CPU-upload path there. */
    desc.storageMode = gpu->device.hasUnifiedMemory ? MTLStorageModeShared : MTLStorageModeManaged;
    gpu->font = [gpu->device newTextureWithDescriptor:desc];
    if (gpu->font) {
        [gpu->font replaceRegion:MTLRegionMake2D(0, 0, (NSUInteger)width, (NSUInteger)height)
                     mipmapLevel:0
                       withBytes:pixels
                     bytesPerRow:(NSUInteger)width];
    }
    ucad_font_atlas_free(pixels);
    MTLSamplerDescriptor *sampler = [[MTLSamplerDescriptor alloc] init];
    sampler.minFilter = MTLSamplerMinMagFilterLinear;
    sampler.magFilter = MTLSamplerMinMagFilterLinear;
    sampler.sAddressMode = MTLSamplerAddressModeClampToEdge;
    sampler.tAddressMode = MTLSamplerAddressModeClampToEdge;
    gpu->sampler = [gpu->device newSamplerStateWithDescriptor:sampler];
    [sampler release];
    return gpu->font && gpu->sampler;
}

static UcadGpu *gpu_alloc(id<MTLDevice> device, MTLPixelFormat format)
{
    NSAutoreleasePool *pool = [[NSAutoreleasePool alloc] init];
    UcadGpu *gpu = calloc(1, sizeof(*gpu));
    if (!gpu) {
        [pool drain];
        return NULL;
    }
    /* MTLCreateSystemDefaultDevice returns an autoreleased device. Own one retain. */
    gpu->device = [device retain];
    gpu->y_sign = 1.0f;
    NSString *name = device.name;
    snprintf(gpu->device_name, sizeof gpu->device_name, "%s", name.UTF8String ? name.UTF8String : "Metal");
    gpu->queue = [device newCommandQueue];
    gpu->buffer = [device newBufferWithLength:UCAD_FRAMES * UCAD_FRAME_BYTES options:MTLResourceStorageModeShared];
    gpu->semaphore = dispatch_semaphore_create(UCAD_FRAMES);
    if (!gpu->queue || !gpu->buffer || !gpu->semaphore || !build_pipelines(gpu, format) || !upload_font(gpu)) {
        ucad_gpu_destroy(gpu);
        [pool drain];
        return NULL;
    }
    [pool drain];
    return gpu;
}

static void end_pool(UcadGpu *gpu)
{
    if (gpu->pool) {
        [gpu->pool drain];
        gpu->pool = nil;
    }
}

int ucad_gpu_create(UcadNative *native, UcadGpu **out)
{
    if (!native || !native->view || !out) {
        return 0;
    }
    id<MTLDevice> device = MTLCreateSystemDefaultDevice();
    if (!device) {
        fprintf(stderr, "ucad metal: no device\n");
        return 0;
    }
    UcadGpu *gpu = gpu_alloc(device, MTLPixelFormatBGRA8Unorm_sRGB);
    if (!gpu) {
        return 0;
    }
    NSView *view = native->view;
    if (![view.layer isKindOfClass:[CAMetalLayer class]]) {
        fprintf(stderr, "ucad metal: view has no CAMetalLayer\n");
        ucad_gpu_destroy(gpu);
        return 0;
    }
    gpu->layer = (CAMetalLayer *)view.layer;
    gpu->layer.device = device;
    gpu->layer.pixelFormat = MTLPixelFormatBGRA8Unorm_sRGB;
    gpu->layer.framebufferOnly = YES;
    gpu->layer.displaySyncEnabled = YES;
    CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    gpu->layer.colorspace = space;
    CGColorSpaceRelease(space);
    ucad_gpu_resize(gpu, native->width_px, native->height_px, native->scale);
    *out = gpu;
    return 1;
}

void ucad_gpu_destroy(UcadGpu *gpu)
{
    if (!gpu) {
        return;
    }
    if (gpu->semaphore) {
        /* Take every frame token so no command buffer is still in flight.
           Dispose aborts if the count is below the value passed to create, so put them back. */
        for (int i = 0; i < UCAD_FRAMES; i++) {
            dispatch_semaphore_wait(gpu->semaphore, DISPATCH_TIME_FOREVER);
        }
    }
    end_pool(gpu);
    [gpu->encoder release];
    [gpu->command release];
    [gpu->solid release];
    [gpu->glyph release];
    [gpu->lines release];
    [gpu->tris release];
    [gpu->sampler release];
    [gpu->font release];
    [gpu->buffer release];
    [gpu->target release];
    [gpu->queue release];
    [gpu->device release];
    if (gpu->semaphore) {
        for (int i = 0; i < UCAD_FRAMES; i++) {
            dispatch_semaphore_signal(gpu->semaphore);
        }
        dispatch_release(gpu->semaphore);
    }
    free(gpu);
}

void ucad_gpu_resize(UcadGpu *gpu, uint32_t width_px, uint32_t height_px, float scale)
{
    if (!gpu) {
        return;
    }
    gpu->width = width_px;
    gpu->height = height_px;
    if (gpu->layer) {
        gpu->layer.drawableSize = CGSizeMake(width_px, height_px);
        gpu->layer.contentsScale = scale > 0.0f ? scale : 1.0f;
    }
}

static size_t align_up(size_t value, size_t alignment)
{
    return (value + alignment - 1) & ~(alignment - 1);
}

static void *bump(UcadGpu *gpu, size_t bytes, size_t *offset)
{
    size_t region = (size_t)gpu->frame * UCAD_FRAME_BYTES;
    size_t at = align_up(gpu->bump, 256);
    if (at + bytes > region + UCAD_FRAME_BYTES) {
        return NULL;
    }
    gpu->bump = at + bytes;
    *offset = at;
    return (uint8_t *)gpu->buffer.contents + at;
}

static void bind_pc(UcadGpu *gpu)
{
    Pc pc;
    pc.fb[0] = (float)gpu->width;
    pc.fb[1] = (float)gpu->height;
    pc.fb[2] = gpu->y_sign;
    pc.fb[3] = 0.0f;
    [gpu->encoder setVertexBytes:&pc length:sizeof pc atIndex:0];
}

int ucad_gpu_begin(UcadGpu *gpu, UcadColor clear)
{
    if (!gpu || gpu->width == 0 || gpu->height == 0) {
        return 0;
    }
    dispatch_semaphore_wait(gpu->semaphore, DISPATCH_TIME_FOREVER);
    gpu->pool = [[NSAutoreleasePool alloc] init];
    gpu->bump = (size_t)gpu->frame * UCAD_FRAME_BYTES;
    gpu->reject = 0;
    id<MTLTexture> target = gpu->target;
    id<CAMetalDrawable> drawable = nil;
    if (gpu->layer) {
        drawable = [gpu->layer nextDrawable];
        if (!drawable) {
            end_pool(gpu);
            dispatch_semaphore_signal(gpu->semaphore);
            return 0;
        }
        target = drawable.texture;
        gpu->width = (uint32_t)target.width;
        gpu->height = (uint32_t)target.height;
    }
    MTLRenderPassDescriptor *pass = [MTLRenderPassDescriptor renderPassDescriptor];
    pass.colorAttachments[0].texture = target;
    pass.colorAttachments[0].loadAction = MTLLoadActionClear;
    pass.colorAttachments[0].storeAction = MTLStoreActionStore;
    pass.colorAttachments[0].clearColor = MTLClearColorMake(clear.r, clear.g, clear.b, clear.a);
    gpu->command = [[gpu->queue commandBuffer] retain];
    gpu->encoder = [[gpu->command renderCommandEncoderWithDescriptor:pass] retain];
    if (!gpu->encoder) {
        fprintf(stderr, "ucad metal: render pass failed (%u x %u)\n", gpu->width, gpu->height);
        [gpu->command release];
        gpu->command = nil;
        end_pool(gpu);
        dispatch_semaphore_signal(gpu->semaphore);
        return 0;
    }
    if (drawable) {
        /* Keep the drawable alive until present. The command buffer retains it. */
        objc_setAssociatedObject(gpu->command, "ucad.drawable", drawable, OBJC_ASSOCIATION_RETAIN);
    }
    MTLViewport viewport = {0.0, 0.0, (double)gpu->width, (double)gpu->height, 0.0, 1.0};
    [gpu->encoder setViewport:viewport];
    MTLScissorRect scissor = {0, 0, gpu->width, gpu->height};
    [gpu->encoder setScissorRect:scissor];
    return 1;
}

void ucad_gpu_scissor(UcadGpu *gpu, int x, int y, int w, int h)
{
    if (!gpu || !gpu->encoder) {
        return;
    }
    if (w < 0 || h < 0) {
        gpu->reject = 0;
        x = 0;
        y = 0;
        w = (int)gpu->width;
        h = (int)gpu->height;
    } else {
        if (x < 0) {
            w += x;
            x = 0;
        }
        if (y < 0) {
            h += y;
            y = 0;
        }
        if (x + w > (int)gpu->width) {
            w = (int)gpu->width - x;
        }
        if (y + h > (int)gpu->height) {
            h = (int)gpu->height - y;
        }
        if (w <= 0 || h <= 0) {
            gpu->reject = 1;
            return;
        }
        gpu->reject = 0;
    }
    MTLScissorRect rect = {(NSUInteger)x, (NSUInteger)y, (NSUInteger)w, (NSUInteger)h};
    [gpu->encoder setScissorRect:rect];
}

void ucad_gpu_rects(UcadGpu *gpu, const UcadRect *rects, int count)
{
    if (!gpu || !gpu->encoder || gpu->reject || count <= 0) {
        return;
    }
    size_t bytes = (size_t)count * sizeof(GpuQuad);
    size_t offset = 0;
    GpuQuad *dst = bump(gpu, bytes, &offset);
    if (!dst) {
        fprintf(stderr, "ucad metal: rect upload exceeds the frame buffer\n");
        return;
    }
    for (int i = 0; i < count; i++) {
        dst[i].box[0] = rects[i].x;
        dst[i].box[1] = rects[i].y;
        dst[i].box[2] = rects[i].w;
        dst[i].box[3] = rects[i].h;
        dst[i].uv[0] = 0.0f;
        dst[i].uv[1] = 0.0f;
        dst[i].uv[2] = 1.0f;
        dst[i].uv[3] = 1.0f;
        dst[i].color[0] = rects[i].color.r;
        dst[i].color[1] = rects[i].color.g;
        dst[i].color[2] = rects[i].color.b;
        dst[i].color[3] = rects[i].color.a;
        dst[i].edges[0] = rects[i].w;
        dst[i].edges[1] = 0.0f;
        dst[i].edges[2] = 0.0f;
        dst[i].edges[3] = rects[i].h;
    }
    [gpu->encoder setRenderPipelineState:gpu->solid];
    bind_pc(gpu);
    [gpu->encoder setVertexBuffer:gpu->buffer offset:offset atIndex:1];
    [gpu->encoder drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:6 instanceCount:(NSUInteger)count];
}

void ucad_gpu_lines(UcadGpu *gpu, const UcadLine *lines, int count)
{
    if (!gpu || !gpu->encoder || gpu->reject || count <= 0) {
        return;
    }
    size_t bytes = (size_t)count * 2 * sizeof(GpuLineV);
    size_t offset = 0;
    GpuLineV *dst = bump(gpu, bytes, &offset);
    if (!dst) {
        fprintf(stderr, "ucad metal: line upload exceeds the frame buffer\n");
        return;
    }
    for (int i = 0; i < count; i++) {
        dst[i * 2].xy[0] = lines[i].x0;
        dst[i * 2].xy[1] = lines[i].y0;
        dst[i * 2 + 1].xy[0] = lines[i].x1;
        dst[i * 2 + 1].xy[1] = lines[i].y1;
        for (int v = 0; v < 2; v++) {
            dst[i * 2 + v].color[0] = lines[i].color.r;
            dst[i * 2 + v].color[1] = lines[i].color.g;
            dst[i * 2 + v].color[2] = lines[i].color.b;
            dst[i * 2 + v].color[3] = lines[i].color.a;
        }
    }
    [gpu->encoder setRenderPipelineState:gpu->lines];
    bind_pc(gpu);
    [gpu->encoder setVertexBuffer:gpu->buffer offset:offset atIndex:1];
    [gpu->encoder drawPrimitives:MTLPrimitiveTypeLine vertexStart:0 vertexCount:(NSUInteger)count * 2];
}

void ucad_gpu_tris(UcadGpu *gpu, const UcadTri *tris, int count)
{
    if (!gpu || !gpu->encoder || gpu->reject || count <= 0) {
        return;
    }
    size_t bytes = (size_t)count * 3 * sizeof(GpuLineV);
    size_t offset = 0;
    GpuLineV *dst = bump(gpu, bytes, &offset);
    if (!dst) {
        fprintf(stderr, "ucad metal: triangle upload exceeds the frame buffer\n");
        return;
    }
    for (int i = 0; i < count; i++) {
        dst[i * 3].xy[0] = tris[i].x0;
        dst[i * 3].xy[1] = tris[i].y0;
        dst[i * 3 + 1].xy[0] = tris[i].x1;
        dst[i * 3 + 1].xy[1] = tris[i].y1;
        dst[i * 3 + 2].xy[0] = tris[i].x2;
        dst[i * 3 + 2].xy[1] = tris[i].y2;
        for (int v = 0; v < 3; v++) {
            dst[i * 3 + v].color[0] = tris[i].color.r;
            dst[i * 3 + v].color[1] = tris[i].color.g;
            dst[i * 3 + v].color[2] = tris[i].color.b;
            dst[i * 3 + v].color[3] = tris[i].color.a;
        }
    }
    [gpu->encoder setRenderPipelineState:gpu->tris];
    bind_pc(gpu);
    [gpu->encoder setVertexBuffer:gpu->buffer offset:offset atIndex:1];
    [gpu->encoder drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:(NSUInteger)count * 3];
}

void ucad_gpu_glyphs(UcadGpu *gpu, const UcadGlyph *glyphs, int count)
{
    if (!gpu || !gpu->encoder || gpu->reject || count <= 0) {
        return;
    }
    size_t bytes = (size_t)count * sizeof(GpuQuad);
    size_t offset = 0;
    GpuQuad *dst = bump(gpu, bytes, &offset);
    if (!dst) {
        fprintf(stderr, "ucad metal: glyph upload exceeds the frame buffer\n");
        return;
    }
    for (int i = 0; i < count; i++) {
        dst[i].box[0] = glyphs[i].x;
        dst[i].box[1] = glyphs[i].y;
        dst[i].box[2] = glyphs[i].w;
        dst[i].box[3] = glyphs[i].h;
        dst[i].uv[0] = glyphs[i].u0;
        dst[i].uv[1] = glyphs[i].v0;
        dst[i].uv[2] = glyphs[i].u1;
        dst[i].uv[3] = glyphs[i].v1;
        dst[i].color[0] = glyphs[i].color.r;
        dst[i].color[1] = glyphs[i].color.g;
        dst[i].color[2] = glyphs[i].color.b;
        dst[i].color[3] = glyphs[i].color.a;
        float c = cosf(glyphs[i].angle);
        float s = sinf(glyphs[i].angle);
        float shear = glyphs[i].shear;
        dst[i].edges[0] = c * glyphs[i].w;
        dst[i].edges[1] = -s * glyphs[i].w;
        dst[i].edges[2] = (s - shear * c) * glyphs[i].h;
        dst[i].edges[3] = (c + shear * s) * glyphs[i].h;
    }
    [gpu->encoder setRenderPipelineState:gpu->glyph];
    bind_pc(gpu);
    [gpu->encoder setVertexBuffer:gpu->buffer offset:offset atIndex:1];
    [gpu->encoder setFragmentTexture:gpu->font atIndex:0];
    [gpu->encoder setFragmentSamplerState:gpu->sampler atIndex:0];
    [gpu->encoder drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:6 instanceCount:(NSUInteger)count];
}

void ucad_gpu_end(UcadGpu *gpu)
{
    if (!gpu || !gpu->command) {
        return;
    }
    [gpu->encoder endEncoding];
    id drawable_kept = objc_getAssociatedObject(gpu->command, "ucad.drawable");
    if (drawable_kept) {
        [gpu->command presentDrawable:drawable_kept];
    }
    int offscreen = gpu->is_offscreen;
    dispatch_semaphore_t semaphore = gpu->semaphore;
    if (!offscreen) {
        [gpu->command addCompletedHandler:^(id<MTLCommandBuffer> buffer) {
            (void)buffer;
            dispatch_semaphore_signal(semaphore);
        }];
    }
    [gpu->command commit];
    if (offscreen) {
        [gpu->command waitUntilCompleted];
        if (gpu->command.status != MTLCommandBufferStatusCompleted) {
            fprintf(stderr, "ucad metal: command buffer status %ld (%s)\n",
                    (long)gpu->command.status,
                    gpu->command.error.localizedDescription.UTF8String
                        ? gpu->command.error.localizedDescription.UTF8String
                        : "no description");
        }
        dispatch_semaphore_signal(semaphore);
    }
    [gpu->encoder release];
    gpu->encoder = nil;
    [gpu->command release];
    gpu->command = nil;
    end_pool(gpu);
    gpu->frame = (gpu->frame + 1) % UCAD_FRAMES;
}

void ucad_gpu_info(const UcadGpu *gpu, UcadGpuInfo *info)
{
    snprintf(info->backend, sizeof info->backend, "Metal");
    snprintf(info->device, sizeof info->device, "%s", gpu && gpu->device_name[0] ? gpu->device_name : "Metal");
}

/* End the open render pass, blit the private target into a shared buffer, and commit.
   getBytes on a render target is not reliable on Intel Macs. Row pitch is 256-aligned. */
static int finish_and_read(UcadGpu *gpu, uint8_t *dst, size_t bytes)
{
    if (!gpu || !gpu->encoder || !gpu->command || !gpu->target) {
        return 0;
    }
    NSUInteger width = gpu->target.width;
    NSUInteger height = gpu->target.height;
    NSUInteger row = (width * 4u + 255u) & ~255u;
    if (bytes < width * height * 4u) {
        return 0;
    }
    [gpu->encoder endEncoding];
    [gpu->encoder release];
    gpu->encoder = nil;

    id<MTLBuffer> readback = [gpu->device newBufferWithLength:row * height options:MTLResourceStorageModeShared];
    id<MTLBlitCommandEncoder> blit = readback ? [gpu->command blitCommandEncoder] : nil;
    if (!blit) {
        fprintf(stderr, "ucad metal: readback blit failed\n");
        [readback release];
        [gpu->command release];
        gpu->command = nil;
        dispatch_semaphore_signal(gpu->semaphore);
        end_pool(gpu);
        return 0;
    }
    [blit copyFromTexture:gpu->target
              sourceSlice:0
              sourceLevel:0
             sourceOrigin:MTLOriginMake(0, 0, 0)
               sourceSize:MTLSizeMake(width, height, 1)
                 toBuffer:readback
        destinationOffset:0
   destinationBytesPerRow:row
 destinationBytesPerImage:row * height];
    [blit endEncoding];
    [gpu->command commit];
    [gpu->command waitUntilCompleted];
    int completed = gpu->command.status == MTLCommandBufferStatusCompleted;
    if (!completed) {
        fprintf(stderr, "ucad metal: command buffer status %ld (%s)\n",
                (long)gpu->command.status,
                gpu->command.error.localizedDescription.UTF8String
                    ? gpu->command.error.localizedDescription.UTF8String
                    : "no description");
    } else {
        const uint8_t *src = readback.contents;
        for (NSUInteger y = 0; y < height; y++) {
            memcpy(dst + y * width * 4u, src + y * row, width * 4u);
        }
    }
    [readback release];
    dispatch_semaphore_signal(gpu->semaphore);
    [gpu->command release];
    gpu->command = nil;
    end_pool(gpu);
    gpu->frame = (gpu->frame + 1) % UCAD_FRAMES;
    return completed;
}

int ucad_gpu_self_test(void)
{
    NSAutoreleasePool *pool = [[NSAutoreleasePool alloc] init];
    id<MTLDevice> device = MTLCreateSystemDefaultDevice();
    if (!device) {
        fprintf(stderr, "ucad metal: no device for self-test\n");
        [pool drain];
        return 0;
    }
    UcadGpu *gpu = gpu_alloc(device, MTLPixelFormatBGRA8Unorm_sRGB);
    if (!gpu) {
        [pool drain];
        return 0;
    }
    MTLTextureDescriptor *desc =
        [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm_sRGB
                                                           width:64
                                                          height:64
                                                       mipmapped:NO];
    desc.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
    desc.storageMode = MTLStorageModePrivate;
    gpu->target = [device newTextureWithDescriptor:desc];
    gpu->is_offscreen = 1;
    gpu->width = 64;
    gpu->height = 64;
    if (!gpu->target) {
        fprintf(stderr, "ucad metal: offscreen target failed\n");
        ucad_gpu_destroy(gpu);
        [pool drain];
        return 0;
    }

    UcadColor clear;
    clear.r = ucad_srgb_to_linear(0x1e / 255.0f);
    clear.g = clear.r;
    clear.b = clear.r;
    clear.a = 1.0f;
    UcadRect rect;
    rect.x = 2.0f;
    rect.y = 2.0f;
    rect.w = 10.0f;
    rect.h = 10.0f;
    rect.color.r = 1.0f;
    rect.color.g = 0.0f;
    rect.color.b = 0.0f;
    rect.color.a = 1.0f;
    int ok = ucad_gpu_begin(gpu, clear);
    uint8_t pixels[64 * 64 * 4];
    memset(pixels, 0, sizeof pixels);
    if (ok) {
        ucad_gpu_rects(gpu, &rect, 1);
        ok = finish_and_read(gpu, pixels, sizeof pixels);
        int inside = (4 * 64 + 4) * 4;
        int outside = (40 * 64 + 40) * 4;
        if (ok) {
            ok = pixels[inside + 2] > 250 && pixels[inside + 0] < 8 && pixels[inside + 1] < 8 &&
                 pixels[outside + 2] < 80;
        }
        if (!ok) {
            fprintf(stderr, "ucad metal: pixel inside BGRA %u %u %u %u, outside %u %u %u %u\n",
                    pixels[inside], pixels[inside + 1], pixels[inside + 2], pixels[inside + 3],
                    pixels[outside], pixels[outside + 1], pixels[outside + 2], pixels[outside + 3]);
        }
    }
    ucad_gpu_destroy(gpu);
    [pool drain];
    return ok;
}
