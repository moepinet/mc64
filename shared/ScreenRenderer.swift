// ScreenRenderer.swift – draws the C64 picture with Metal and a selectable
// scaling filter (macOS and iOS).
//
// The newest frame (384 × 272, RGBA) goes into a texture; a full-screen
// triangle covers the picture area (aspect ratio kept, black bars) and a
// fragment shader scales it:
//   none       nearest pixel, sharp edges
//   bilinear   hardware linear interpolation (2 × 2 pixels)
//   bicubic    Keys cubic convolution, a = -0.5 (Catmull-Rom, 4 × 4 pixels)
//   lanczos    Lanczos-3: sinc windowed with sinc, radius 3 (6 × 6 pixels)
// The kernels are evaluated in source pixels and normalized; when shrinking
// they are widened accordingly. The shader is compiled at runtime, so the Mac
// build needs no Metal compiler.

import CoreGraphics
import Foundation
import Metal
import QuartzCore

enum ScreenFilter: Int, CaseIterable {
    // raw values are saved; 2 and 3 were trilinear and Hanning
    case none = 0, bilinear = 1, bicubic = 4, lanczos = 5

    /// Menu title (the app UI is German)
    var title: String {
        switch self {
        case .none: return "Ohne (scharfe Pixel)"
        case .bilinear: return "Bilinear"
        case .bicubic: return "Bikubisch"
        case .lanczos: return "Lanczos"
        }
    }

    /// Short name for file names and the command line
    var name: String { String(describing: self) }

    /// Saved choice (UserDefaults "screenFilter"), default none
    static var saved: ScreenFilter {
        get { ScreenFilter(rawValue: UserDefaults.standard.integer(forKey: "screenFilter")) ?? .none }
        set { UserDefaults.standard.set(newValue.rawValue, forKey: "screenFilter") }
    }
}

final class ScreenRenderer {
    static let width = Int(C64HOST_W)
    static let height = Int(C64HOST_H)

    let device: MTLDevice
    private let host: OpaquePointer
    private let queue: MTLCommandQueue
    private let samplePipeline: MTLRenderPipelineState
    private let kernelPipeline: MTLRenderPipelineState
    private let nearest: MTLSamplerState
    private let linear: MTLSamplerState
    private let texture: MTLTexture
    private var lastSeq: UInt64 = 0
    private(set) var hasFrame = false

    init?(host: OpaquePointer) {
        guard let device = MTLCreateSystemDefaultDevice(),
              let queue = device.makeCommandQueue() else { return nil }
        self.device = device
        self.host = host
        self.queue = queue
        do {
            let lib = try device.makeLibrary(source: ScreenRenderer.shader, options: nil)
            func pipeline(_ fragment: String) throws -> MTLRenderPipelineState {
                let d = MTLRenderPipelineDescriptor()
                d.vertexFunction = lib.makeFunction(name: "screen_vertex")
                d.fragmentFunction = lib.makeFunction(name: fragment)
                d.colorAttachments[0].pixelFormat = .bgra8Unorm
                return try device.makeRenderPipelineState(descriptor: d)
            }
            samplePipeline = try pipeline("screen_sample")
            kernelPipeline = try pipeline("screen_kernel")
        } catch {
            NSLog("ScreenRenderer: %@", error.localizedDescription)
            return nil
        }
        func sampler(_ filter: MTLSamplerMinMagFilter) -> MTLSamplerState? {
            let d = MTLSamplerDescriptor()
            d.minFilter = filter
            d.magFilter = filter
            d.sAddressMode = .clampToEdge
            d.tAddressMode = .clampToEdge
            return device.makeSamplerState(descriptor: d)
        }
        let td = MTLTextureDescriptor.texture2DDescriptor(pixelFormat: .rgba8Unorm,
                                                          width: ScreenRenderer.width,
                                                          height: ScreenRenderer.height,
                                                          mipmapped: false)
        td.usage = .shaderRead
        guard let n = sampler(.nearest), let l = sampler(.linear),
              let tex = device.makeTexture(descriptor: td) else { return nil }
        nearest = n
        linear = l
        texture = tex
    }

    /// Takes over the newest finished frame; true if there was a new one
    @discardableResult
    func update() -> Bool {
        var seq: UInt64 = 0
        guard let pixels = c64host_frame(host, &seq), seq != lastSeq else { return false }
        lastSeq = seq
        texture.replace(region: MTLRegionMake2D(0, 0, ScreenRenderer.width, ScreenRenderer.height),
                        mipmapLevel: 0, withBytes: pixels, bytesPerRow: ScreenRenderer.width * 4)
        hasFrame = true
        return true
    }

    /// Draws into the layer's next drawable (picture centered, black bars)
    func draw(in layer: CAMetalLayer, filter: ScreenFilter) {
        let size = layer.drawableSize
        guard size.width >= 1, size.height >= 1, let drawable = layer.nextDrawable(),
              let cmd = queue.makeCommandBuffer() else { return }
        encode(cmd, target: drawable.texture, filter: filter)
        cmd.present(drawable)
        cmd.commit()
    }

    /// Renders offscreen in the given pixel size (for screenshots and tests)
    func image(width: Int, height: Int, filter: ScreenFilter) -> CGImage? {
        let td = MTLTextureDescriptor.texture2DDescriptor(pixelFormat: .bgra8Unorm, width: width,
                                                          height: height, mipmapped: false)
        td.usage = [.renderTarget, .shaderRead]
        #if os(macOS)
        td.storageMode = device.hasUnifiedMemory ? .shared : .managed
        #else
        td.storageMode = .shared
        #endif
        guard width > 0, height > 0, let target = device.makeTexture(descriptor: td),
              let cmd = queue.makeCommandBuffer() else { return nil }
        encode(cmd, target: target, filter: filter)
        #if os(macOS)
        if target.storageMode == .managed, let blit = cmd.makeBlitCommandEncoder() {
            blit.synchronize(resource: target)
            blit.endEncoding()
        }
        #endif
        cmd.commit()
        cmd.waitUntilCompleted()
        var bytes = [UInt8](repeating: 0, count: width * height * 4)
        target.getBytes(&bytes, bytesPerRow: width * 4,
                        from: MTLRegionMake2D(0, 0, width, height), mipmapLevel: 0)
        guard let data = CFDataCreate(nil, bytes, bytes.count),
              let provider = CGDataProvider(data: data) else { return nil }
        let info = CGBitmapInfo(rawValue: CGImageAlphaInfo.noneSkipFirst.rawValue
                                | CGBitmapInfo.byteOrder32Little.rawValue)
        return CGImage(width: width, height: height, bitsPerComponent: 8, bitsPerPixel: 32,
                       bytesPerRow: width * 4, space: CGColorSpace(name: CGColorSpace.sRGB)!,
                       bitmapInfo: info, provider: provider, decode: nil,
                       shouldInterpolate: false, intent: .defaultIntent)
    }

    private struct KernelParams {
        var kind: Int32         // 2 bicubic, 3 lanczos
        var radius: Float       // kernel radius in source pixels
        var stretch: SIMD2<Float>   // > 1 when shrinking: kernel widened by this
    }

    private func encode(_ cmd: MTLCommandBuffer, target: MTLTexture, filter: ScreenFilter) {
        let pass = MTLRenderPassDescriptor()
        pass.colorAttachments[0].texture = target
        pass.colorAttachments[0].loadAction = .clear
        pass.colorAttachments[0].clearColor = MTLClearColor(red: 0, green: 0, blue: 0, alpha: 1)
        pass.colorAttachments[0].storeAction = .store
        guard let enc = cmd.makeRenderCommandEncoder(descriptor: pass) else { return }
        defer { enc.endEncoding() }
        guard hasFrame else { return }

        // picture area: aspect ratio kept, centered
        let tw = Double(target.width), th = Double(target.height)
        let sw = Double(ScreenRenderer.width), sh = Double(ScreenRenderer.height)
        let scale = min(tw / sw, th / sh)
        let w = sw * scale, h = sh * scale
        enc.setViewport(MTLViewport(originX: (tw - w) / 2, originY: (th - h) / 2,
                                    width: w, height: h, znear: 0, zfar: 1))
        enc.setFragmentTexture(texture, index: 0)
        switch filter {
        case .none, .bilinear:
            enc.setRenderPipelineState(samplePipeline)
            enc.setFragmentSamplerState(filter == .none ? nearest : linear, index: 0)
        case .bicubic, .lanczos:
            enc.setRenderPipelineState(kernelPipeline)
            let stretch = Float(min(2.0, max(1.0, 1.0 / scale)))
            var p = KernelParams(kind: filter == .bicubic ? 2 : 3,
                                 radius: filter == .bicubic ? 2 : 3,
                                 stretch: SIMD2(stretch, stretch))
            enc.setFragmentBytes(&p, length: MemoryLayout<KernelParams>.stride, index: 0)
        }
        enc.drawPrimitives(type: .triangle, vertexStart: 0, vertexCount: 3)
    }

    private static let shader = """
    #include <metal_stdlib>
    using namespace metal;

    struct VOut { float4 pos [[position]]; float2 uv; };

    // one triangle that covers the viewport; uv 0..1 over the picture, top left = 0,0
    vertex VOut screen_vertex(uint vid [[vertex_id]]) {
        float2 p = float2(float((vid << 1) & 2), float(vid & 2));
        VOut o;
        o.pos = float4(p * 2.0 - 1.0, 0.0, 1.0);
        o.uv = float2(p.x, 1.0 - p.y);
        return o;
    }

    fragment float4 screen_sample(VOut in [[stage_in]], texture2d<float> t [[texture(0)]],
                                  sampler s [[sampler(0)]]) {
        return float4(t.sample(s, in.uv).rgb, 1.0);
    }

    struct KernelParams { int kind; float radius; float2 stretch; };

    static float sinc(float x) {
        if (fabs(x) < 1e-5) return 1.0;
        float px = M_PI_F * x;
        return sin(px) / px;
    }

    static float weight(int kind, float x) {
        x = fabs(x);
        if (kind == 2) {                                    // Keys cubic, a = -0.5
            const float a = -0.5;
            if (x < 1.0) return ((a + 2.0) * x - (a + 3.0)) * x * x + 1.0;
            if (x < 2.0) return ((a * x - 5.0 * a) * x + 8.0 * a) * x - 4.0 * a;
            return 0.0;
        }
        if (x >= 3.0) return 0.0;
        return sinc(x) * sinc(x / 3.0);                     // Lanczos-3
    }

    fragment float4 screen_kernel(VOut in [[stage_in]], texture2d<float> t [[texture(0)]],
                                  constant KernelParams &p [[buffer(0)]]) {
        int2 size = int2(t.get_width(), t.get_height());
        float2 pos = in.uv * float2(size) - 0.5;            // pixel centers at whole numbers
        float2 base = floor(pos);
        float2 f = pos - base;
        int2 r = int2(ceil(p.radius * p.stretch));          // at most 6 for radius 3
        float wx[12], wy[12];
        for (int i = 0; i < 2 * r.x; i++) wx[i] = weight(p.kind, (float(i - r.x + 1) - f.x) / p.stretch.x);
        for (int j = 0; j < 2 * r.y; j++) wy[j] = weight(p.kind, (float(j - r.y + 1) - f.y) / p.stretch.y);
        float3 sum = float3(0.0);
        float wsum = 0.0;
        for (int j = 0; j < 2 * r.y; j++) {
            if (wy[j] == 0.0) continue;
            int y = clamp(int(base.y) + j - r.y + 1, 0, size.y - 1);
            for (int i = 0; i < 2 * r.x; i++) {
                int x = clamp(int(base.x) + i - r.x + 1, 0, size.x - 1);
                float w = wx[i] * wy[j];
                sum += w * t.read(uint2(x, y)).rgb;
                wsum += w;
            }
        }
        return float4(clamp(sum / wsum, 0.0, 1.0), 1.0);
    }
    """
}
