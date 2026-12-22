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
//   upscale2   own pixel-art scaler, twice the resolution, still pixels
//   upscale4   the same, four times the resolution, with smooth edges
//   tv         looks like a tube television on the PAL signal
// The upscaler works on whole colors (the C64 has only 16), so nothing gets
// blurred:
//   1. Where all colors around change only at every second pixel, two pixels
//      are treated as one (multicolor has double-width pixels).
//   2. Every outline is followed from pixel to pixel. Where it runs in steps, a
//      line from the middle of one side to the middle of the next one replaces
//      them. Right angles with sides of 3 or more, single dots, line ends and
//      checkerboards (dithering) stay.
//   3. upscale4: every screen pixel takes the color with the most weight close
//      by; only the two strongest ones are mixed, right at the edge.
// The television in three steps, all sums taken in light, not in pixel values:
//   1. screen_signal: each line as the TV decodes it, 4 × as wide. Brightness is
//      a little soft, color much softer and the mean of two lines (PAL).
//   2. screen_glow: the picture small and very soft, light spread in the glass.
//   3. screen_tv: every line is drawn by a round beam that gets wider the
//      brighter it is, so dark lines show gaps and white closes them. The mean
//      brightness stays the same.
// Independent of the filter, dithered areas can be mixed to real colors first
// (core/dither.c). For the upscaler such an area is one more "color"; inside,
// its mixed colors run smoothly into each other.
// The kernels are evaluated in source pixels and normalized; when shrinking
// they are widened accordingly. The shader is compiled at runtime, so the Mac
// build needs no Metal compiler.

import CoreGraphics
import Foundation
import Metal
import QuartzCore

enum ScreenFilter: Int, CaseIterable {
    // raw values are saved; 2 and 3 were trilinear and Hanning
    case none = 0, bilinear = 1, bicubic = 4, lanczos = 5, upscale2 = 6, upscale4 = 7, tv = 8

    /// Menu title
    var title: String {
        switch self {
        case .none: return "None (Sharp Pixels)"
        case .bilinear: return "Bilinear"
        case .bicubic: return "Bicubic"
        case .lanczos: return "Lanczos"
        case .upscale2: return "Upscale 2× (Finer Pixels)"
        case .upscale4: return "Upscale 4× (Smooth Edges)"
        case .tv: return "Tube TV (Scanlines)"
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

/// Mix dithered areas to real colors (saved, UserDefaults "mixDither")
enum MixDither {
    static let title = "Mix Dithered Colors"
    static var saved: Bool {
        get { UserDefaults.standard.bool(forKey: "mixDither") }
        set { UserDefaults.standard.set(newValue, forKey: "mixDither") }
    }
}

/// How much of the border around the 320 × 200 text area is shown (saved,
/// iOS menu "Border"). The text area starts at (32, 35) in the 384 × 272 frame.
/// auto starts without border and widens (none → narrow → full) as soon as
/// the game draws into the border; it only shrinks again on reset or a new game.
enum ScreenBorder: Int, CaseIterable {
    case auto = 3, none = 2, narrow = 1, full = 0

    /// Menu title
    var title: String {
        switch self {
        case .auto: return "Automatic"
        case .full: return "Full Border"
        case .narrow: return "Narrow Border"
        case .none: return "No Border"
        }
    }

    /// Visible part of the frame in pixels
    var rect: CGRect {
        switch self {
        case .full: return CGRect(x: 0, y: 0, width: 384, height: 272)
        case .narrow: return CGRect(x: 24, y: 27, width: 336, height: 216)
        case .none, .auto: return CGRect(x: 32, y: 35, width: 320, height: 200)
        }
    }

    var aspect: CGFloat { rect.width / rect.height }

    /// Saved choice (UserDefaults "screenBorder"), default auto
    static var saved: ScreenBorder {
        get {
            guard UserDefaults.standard.object(forKey: "screenBorder") != nil else { return .auto }
            return ScreenBorder(rawValue: UserDefaults.standard.integer(forKey: "screenBorder")) ?? .auto
        }
        set { UserDefaults.standard.set(newValue.rawValue, forKey: "screenBorder") }
    }
}

final class ScreenRenderer {
    /// Part of the frame that is drawn (the Mac always shows the full frame)
    var border: ScreenBorder = .full
    /// Show dithered areas as mixed colors
    var mixDither = false { didSet { if mixDither != oldValue { upload() } } }
    /// Newest frame as it came, and with mixed colors
    private var frame = [UInt8](repeating: 0, count: width * height * 4)
    private var mixed = [UInt8](repeating: 0, count: width * height * 4)
    /// With border auto: the part shown so far (none, narrow or full)
    private(set) var autoLevel: ScreenBorder = .none
    /// Called (main thread) when auto widens the picture
    var onAutoLevel: ((ScreenBorder) -> Void)?
    private var autoHits = 0
    /// The part actually drawn
    var shown: ScreenBorder { border == .auto ? autoLevel : border }

    /// Auto border: start again without border (reset, new game)
    func resetAuto() {
        autoHits = 0
        guard autoLevel != .none else { return }
        autoLevel = .none
        onAutoLevel?(.none)
    }

    /// Auto border: does the frame show something outside the part shown so far?
    /// A pixel counts when it differs from the pixel at the left edge of its
    /// line (the border colour; colour bars across whole lines do not count).
    /// Widening needs 25 frames in a row (half a second) with something there.
    private func checkAuto(_ px: UnsafePointer<UInt32>) {
        guard border == .auto, autoLevel != .full else { return }
        let w = ScreenRenderer.width, h = ScreenRenderer.height
        let r = autoLevel.rect
        let x0 = Int(r.minX), x1 = Int(r.maxX), y0 = Int(r.minY), y1 = Int(r.maxY)
        let narrow = ScreenBorder.narrow.rect
        var found = false, outsideNarrow = false
        for y in 0..<h {
            let line = px + y * w
            let ref = line[0]
            let inside = y >= y0 && y < y1
            var x = 0
            while x < w {
                if inside && x == x0 { x = x1; continue }
                if line[x] != ref {
                    found = true
                    if !narrow.contains(CGPoint(x: x, y: y)) { outsideNarrow = true; break }
                }
                x += 1
            }
            if outsideNarrow { break }
        }
        guard found else { autoHits = 0; return }
        autoHits += 1
        guard autoHits >= 25 else { return }
        autoHits = 0
        autoLevel = outsideNarrow || autoLevel == .narrow ? .full : .narrow
        onAutoLevel?(autoLevel)
    }
    static let width = Int(C64HOST_W)
    static let height = Int(C64HOST_H)

    let device: MTLDevice
    private let host: OpaquePointer
    private let queue: MTLCommandQueue
    private let samplePipeline: MTLRenderPipelineState
    private let kernelPipeline: MTLRenderPipelineState
    private let scalePipeline: MTLRenderPipelineState
    private let sharpPipeline: MTLRenderPipelineState
    private let smoothPipeline: MTLRenderPipelineState
    private let signalPipeline: MTLRenderPipelineState
    private let glowPipeline: MTLRenderPipelineState
    private let tvPipeline: MTLRenderPipelineState
    private let nearest: MTLSamplerState
    private let linear: MTLSamplerState
    private let texture: MTLTexture
    /// Upscaled frame (created when first used); valid: belongs to the current frame
    private var scaled: MTLTexture?
    private var scaledValid = false
    /// Tube TV: decoded lines and glow, likewise
    private var signal: MTLTexture?
    private var glow: MTLTexture?
    private var tvValid = false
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
            func pipeline(_ fragment: String,
                          _ format: MTLPixelFormat = .bgra8Unorm) throws -> MTLRenderPipelineState {
                let d = MTLRenderPipelineDescriptor()
                d.vertexFunction = lib.makeFunction(name: "screen_vertex")
                d.fragmentFunction = lib.makeFunction(name: fragment)
                d.colorAttachments[0].pixelFormat = format
                return try device.makeRenderPipelineState(descriptor: d)
            }
            samplePipeline = try pipeline("screen_sample")
            kernelPipeline = try pipeline("screen_kernel")
            scalePipeline = try pipeline("screen_upscale", .rgba8Unorm)
            sharpPipeline = try pipeline("screen_sharp")
            smoothPipeline = try pipeline("screen_smooth")
            signalPipeline = try pipeline("screen_signal", .rgba16Float)
            glowPipeline = try pipeline("screen_glow", .rgba16Float)
            tvPipeline = try pipeline("screen_tv")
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
        checkAuto(UnsafeRawPointer(pixels).assumingMemoryBound(to: UInt32.self))
        frame.withUnsafeMutableBytes { $0.copyMemory(from: UnsafeRawBufferPointer(start: pixels, count: $0.count)) }
        hasFrame = true
        upload()
        return true
    }

    /// The frame into the texture. Alpha: 0 = mixed pixel (see core/dither.h).
    private func upload() {
        guard hasFrame else { return }
        if mixDither { dither_mix(frame, &mixed, Int32(ScreenRenderer.width), Int32(ScreenRenderer.height)) }
        texture.replace(region: MTLRegionMake2D(0, 0, ScreenRenderer.width, ScreenRenderer.height),
                        mipmapLevel: 0, withBytes: mixDither ? mixed : frame,
                        bytesPerRow: ScreenRenderer.width * 4)
        scaledValid = false
        tvValid = false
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

    /// Texture to draw into and read from; keeps old if it has this width
    private func offscreen(_ old: MTLTexture?, _ format: MTLPixelFormat, _ width: Int, _ height: Int) -> MTLTexture? {
        if let old, old.width == width { return old }
        let td = MTLTextureDescriptor.texture2DDescriptor(pixelFormat: format, width: width, height: height,
                                                          mipmapped: false)
        td.usage = [.renderTarget, .shaderRead]
        td.storageMode = .private
        return device.makeTexture(descriptor: td)
    }

    /// Draws the whole frame into an offscreen texture
    private func fill(_ target: MTLTexture, _ cmd: MTLCommandBuffer, _ pipeline: MTLRenderPipelineState,
                      scale: Int = 1) -> Bool {
        let pass = MTLRenderPassDescriptor()
        pass.colorAttachments[0].texture = target
        pass.colorAttachments[0].loadAction = .dontCare
        pass.colorAttachments[0].storeAction = .store
        guard let enc = cmd.makeRenderCommandEncoder(descriptor: pass) else { return false }
        var all = SIMD4<Float>(0, 0, 1, 1)
        var scale = Int32(scale)
        enc.setRenderPipelineState(pipeline)
        enc.setVertexBytes(&all, length: MemoryLayout<SIMD4<Float>>.stride, index: 0)
        enc.setFragmentTexture(texture, index: 0)
        enc.setFragmentBytes(&scale, length: MemoryLayout<Int32>.stride, index: 0)
        enc.setFragmentSamplerState(linear, index: 0)
        enc.drawPrimitives(type: .triangle, vertexStart: 0, vertexCount: 3)
        enc.endEncoding()
        return true
    }

    /// The frame upscaled by 2 or 4; calculated once per frame
    private func upscaled(_ cmd: MTLCommandBuffer, by factor: Int) -> MTLTexture? {
        let old = scaled
        scaled = offscreen(old, .rgba8Unorm, ScreenRenderer.width * factor, ScreenRenderer.height * factor)
        guard let scaled else { return nil }
        if scaledValid, scaled === old { return scaled }
        scaledValid = fill(scaled, cmd, scalePipeline, scale: factor)
        return scaledValid ? scaled : nil
    }

    /// Signal and glow for the tube TV; calculated once per frame
    private func tvSource(_ cmd: MTLCommandBuffer) -> (signal: MTLTexture, glow: MTLTexture)? {
        signal = offscreen(signal, .rgba16Float, ScreenRenderer.width * 4, ScreenRenderer.height)
        glow = offscreen(glow, .rgba16Float, ScreenRenderer.width / 4, ScreenRenderer.height / 4)
        guard let signal, let glow else { return nil }
        if !tvValid { tvValid = fill(signal, cmd, signalPipeline) && fill(glow, cmd, glowPipeline) }
        return tvValid ? (signal, glow) : nil
    }

    private func encode(_ cmd: MTLCommandBuffer, target: MTLTexture, filter: ScreenFilter) {
        var filter = filter
        var source = texture, second = texture              // second: for the upscaler's mixed areas
        if hasFrame, filter == .tv {
            if let t = tvSource(cmd) { (source, second) = (t.signal, t.glow) } else { filter = .none }
        }
        if hasFrame, filter == .upscale2 || filter == .upscale4 {
            if let t = upscaled(cmd, by: filter == .upscale2 ? 2 : 4) { source = t } else { filter = .none }
        }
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
        let crop = shown.rect
        let sw = Double(crop.width), sh = Double(crop.height)
        let scale = min(tw / sw, th / sh)
        let w = sw * scale, h = sh * scale
        enc.setViewport(MTLViewport(originX: (tw - w) / 2, originY: (th - h) / 2,
                                    width: w, height: h, znear: 0, zfar: 1))
        let fw = Float(ScreenRenderer.width), fh = Float(ScreenRenderer.height)
        var uvRect = SIMD4<Float>(Float(crop.minX) / fw, Float(crop.minY) / fh,
                                  Float(crop.width) / fw, Float(crop.height) / fh)
        enc.setVertexBytes(&uvRect, length: MemoryLayout<SIMD4<Float>>.stride, index: 0)
        enc.setFragmentTexture(source, index: 0)
        enc.setFragmentTexture(second, index: 1)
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
        case .upscale2:
            enc.setRenderPipelineState(sharpPipeline)
        case .upscale4:
            enc.setRenderPipelineState(smoothPipeline)
        case .tv:
            enc.setRenderPipelineState(tvPipeline)
            enc.setFragmentSamplerState(linear, index: 0)
        }
        enc.drawPrimitives(type: .triangle, vertexStart: 0, vertexCount: 3)
    }

    private static let shader = """
    #include <metal_stdlib>
    using namespace metal;

    struct VOut { float4 pos [[position]]; float2 uv; };

    // one triangle that covers the viewport; uv over the shown part of the
    // picture (crop: origin and size in texture coordinates), top left = 0,0
    vertex VOut screen_vertex(uint vid [[vertex_id]], constant float4 &crop [[buffer(0)]]) {
        float2 p = float2(float((vid << 1) & 2), float(vid & 2));
        VOut o;
        o.pos = float4(p * 2.0 - 1.0, 0.0, 1.0);
        o.uv = crop.xy + float2(p.x, 1.0 - p.y) * crop.zw;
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

    // ---- upscaler ----

    // The "color" of dithered areas (alpha 0 in the frame); not a C64 color
    constant uint MIXED = 0x00020102;

    static uint color(texture2d<float> t, int2 p) {
        p = clamp(p, int2(0), int2(t.get_width(), t.get_height()) - 1);
        float4 c = t.read(uint2(p));
        return c.a < 0.25 ? MIXED : pack_float_to_unorm4x8(float4(c.rgb, 0.0));
    }

    // The mixed colors of the frame around pos (in its pixels), smoothly
    // interpolated; only the dithered area itself counts
    static float3 mixture(texture2d<float> t, float2 pos) {
        int2 size = int2(t.get_width(), t.get_height()), base = int2(floor(pos - 0.5));
        float3 sum = float3(0.0);
        float weights = 1e-6;
        for (int j = -2; j <= 3; j++)
            for (int i = -2; i <= 3; i++) {
                int2 p = clamp(base + int2(i, j), int2(0), size - 1);
                float4 c = t.read(uint2(p));
                if (c.a > 0.25) continue;
                float2 d = float2(base + int2(i, j)) + 0.5 - pos;
                float w = exp(-0.5 * (d.x * d.x / 1.2 + d.y * d.y / 0.6));
                sum += w * c.rgb;
                weights += w;
            }
        return sum / weights;
    }

    static float3 shown(uint c, texture2d<float> frame, float2 uv) {
        if (c == MIXED) return mixture(frame, uv * float2(frame.get_width(), frame.get_height()));
        return unpack_unorm4x8_to_float(c).rgb;
    }

    // Pixel pairs around p: 0 = normal pixels, 1 = pairs start at even
    // positions, 2 = at odd ones. All color changes nearby must agree.
    static int pairs(texture2d<float> t, int2 p) {
        bool even = false, odd = false;
        int width = t.get_width();
        for (int y = p.y - 1; y <= p.y + 1; y++) {
            uint before = color(t, int2(p.x - 6, y));
            for (int x = p.x - 5; x <= p.x + 6; x++) {
                uint c = color(t, int2(x, y));
                if (c != before && x < width) { if (x & 1) odd = true; else even = true; }
                before = c;
            }
        }
        return even == odd ? 0 : even ? 1 : 2;
    }

    // A pixel and its surroundings, seen from one of its corners: x runs along
    // one side away from the corner, y along the other. With pixel pairs a
    // step sideways is two pixels.
    struct Cells {
        texture2d<float> t;
        int2 p, ex, ey;
        uint at(int x, int y) const { return color(t, p + ex * x + ey * y); }
    };

    // The cells (0,0) and (-1,-1) have color c, the two others at this corner
    // do not: do the c cells touch there? The color that is thin at this spot is
    // the line, the other one the background; if that is undecided, the rarer
    // one. Checkerboards (dithering) stay as they are.
    static bool joined(Cells v, int2 o, uint c) {
        uint g[4][4];
        for (int y = 0; y < 4; y++)
            for (int x = 0; x < 4; x++) g[y][x] = v.at(o.x + x - 2, o.y + y - 2);
        uint a = g[1][2], b = g[2][1];
        if (a != b) return true;
        // more crossings around than an X has: a checkerboard
        int crossings = 0;
        for (int y = 0; y < 3; y++)
            for (int x = 0; x < 3; x++)
                crossings += g[y][x] == g[y + 1][x + 1] && g[y][x + 1] == g[y + 1][x] && g[y][x] != g[y][x + 1];
        if (crossings > 4) return false;
        int thin = int(g[1][3] != c) + int(g[0][2] != c) + int(g[2][0] != c) + int(g[3][1] != c)
                 - int(g[2][3] != a) - int(g[3][2] != a) - int(g[1][0] != a) - int(g[0][1] != a);
        if (thin != 0) return thin > 0;
        int own = 0, other = 0;
        for (int y = 0; y < 4; y++)
            for (int x = 0; x < 4; x++) { own += g[y][x] == c; other += g[y][x] == a; }
        return own < other;
    }

    // Length of the side of color c that starts at the corner of cell (q,0) and
    // runs along x (at most `most`), and whether the outline then turns away
    // from c (as in a staircase) or around it
    struct Side { int length; bool stairs; };

    static Side side(Cells v, int q, uint c, int most) {
        Side s = { 1, false };
        while (s.length < most && v.at(q + s.length, 0) == c && v.at(q + s.length, -1) != c) s.length++;
        if (s.length == most) return s;
        if (v.at(q + s.length, -1) == c) {
            if (v.at(q + s.length, 0) == c) s.stairs = true;
            else {
                // mirrored, so that (0,0) and (-1,-1) are the two c cells
                Cells w = { v.t, v.p + v.ex * (q + s.length - 1), -v.ex, v.ey };
                s.stairs = joined(w, int2(0, 0), c);
            }
        }
        return s;
    }

    // Does the point f (0…1 from the corner's sides) of cell (0,0) belong to the
    // color outside? The side along x is followed back to its corner; there the
    // outline goes from the middle of one side to the middle of the next one,
    // which turns a staircase into a straight line.
    static bool cut(Cells v, float2 f, uint c) {
        const int most = 10;
        int k = 0;
        while (k < 5 && v.at(-k - 1, 0) == c && v.at(-k - 1, -1) != c) k++;
        int q = -k;
        uint a = v.at(q - 1, 0);
        if (a == c) return false;
        bool same = a == v.at(q, -1);
        Cells corner = { v.t, v.p + v.ex * q, v.ex, v.ey };
        if (v.at(q - 1, -1) == c && joined(corner, int2(0, 0), c)) return false;
        Cells turned = { v.t, corner.p, v.ey, v.ex };
        Side x = side(corner, 0, c, most), y = side(turned, 0, c, most);
        int n = x.length, m = y.length;
        if (n >= 3 && m >= 3) return false;                 // a right angle is meant to be one
        if ((n == 1 && !x.stairs) || (m == 1 && !y.stairs)) return false;   // dot or end of a line
        // three colors meet: only in the steps of a slope
        int longest = max(n * abs(v.ex.x + v.ex.y), m * abs(v.ey.x + v.ey.y));
        if (!same && (min(n, m) > 1 || longest > 4 || !x.stairs || !y.stairs)) return false;
        // both sides around c: a small round thing; in stairs up to the middle
        float h = x.stairs ? min(float(n) * 0.5, 5.0) : m == 1 ? min(float(n) * 0.5, 2.0) : float(n) * 0.3;
        float w = y.stairs ? min(float(m) * 0.5, 5.0) : n == 1 ? min(float(m) * 0.5, 2.0) : float(m) * 0.3;
        if ((!x.stairs || !y.stairs) && min(n, m) >= 2) h = w = 0.3 * float(min(n, m));
        if (min(n, m) >= 2 && max(n, m) >= 4) { h = min(h, 1.0); w = min(w, 1.0); }
        // a step of one cell: a slope only if the outline goes on the same way
        // behind it; if it turns back there, this is something like a serif
        if (m == 1) {
            Cells next = { v.t, corner.p - v.ex + v.ey, -v.ex, v.ey };
            Side s = side(next, 0, c, most);
            if (s.stairs && s.length < 3 && n > 1) return false;
            h = min(h, s.stairs ? 1.0 : float(s.length) + 0.5);
        }
        if (n == 1) {
            Cells next = { v.t, corner.p - v.ey + v.ex, -v.ey, v.ex };
            Side s = side(next, 0, c, most);
            if (s.stairs && s.length < 3 && m > 1) return false;
            w = min(w, s.stairs ? 1.0 : float(s.length) + 0.5);
        }
        return (float(k) + f.x) / h + f.y / w < 1.0;
    }

    // The frame `scale` times as large, every pixel one of the C64's colors.
    // Alpha: 1 = only this one color far enough around, 0.5 = not.
    fragment float4 screen_upscale(VOut in [[stage_in]], texture2d<float> t [[texture(0)]],
                                   constant int &scale [[buffer(0)]]) {
        int2 o = int2(in.pos.xy), p = o / scale;
        float2 f = (float2(o - p * scale) + 0.5) / float(scale);
        uint c = color(t, p);
        float4 own = float4(unpack_unorm4x8_to_float(c).rgb, 1.0);
        bool flat = true;
        for (int y = -2; y <= 2 && flat; y++)
            for (int x = -3; x <= 3; x++) if (color(t, p + int2(x, y)) != c) { flat = false; break; }
        if (flat) return own;
        own.a = 0.5;
        int2 ex = int2(1, 0), ey = int2(0, 1);
        int w = pairs(t, p);
        if (w > 0) {
            int second = (p.x - (w - 1)) & 1;
            p.x -= second;
            f.x = (f.x + float(second)) * 0.5;
            ex.x = 2;
        }
        uint l = color(t, p - ex), r = color(t, p + ex), u = color(t, p - ey), d = color(t, p + ey);
        uint to = c;
        for (int i = 0; i < 4 && to == c; i++) {
            bool right = i & 1, down = i & 2;
            int2 x = right ? -ex : ex, y = down ? -ey : ey;
            float2 g = float2(right ? 1.0 - f.x : f.x, down ? 1.0 - f.y : f.y);
            uint above = down ? d : u, beside = right ? r : l;
            Cells v = { t, p, x, y };
            if (above != c && cut(v, g, c)) { to = above; break; }
            Cells h = { t, p, y, x };
            if (beside != c && cut(h, g.yx, c)) to = beside;
        }
        return to == c ? own : float4(unpack_unorm4x8_to_float(to).rgb, 0.5);
    }

    // Sharp pixels at any size: mixed only where an edge crosses an output pixel
    fragment float4 screen_sharp(VOut in [[stage_in]], texture2d<float> t [[texture(0)]],
                                 texture2d<float> frame [[texture(1)]]) {
        float2 size = float2(t.get_width(), t.get_height());
        float2 pos = in.uv * size, per = max(fwidth(pos), 1e-4);
        float2 edge = floor(pos + 0.5);
        float2 share = clamp((pos - edge) / per + 0.5, 0.0, 1.0);   // of the pixel behind the edge
        int2 p = int2(edge);
        float3 a = shown(color(t, p - 1), frame, in.uv), b = shown(color(t, p + int2(0, -1)), frame, in.uv);
        float3 c = shown(color(t, p + int2(-1, 0)), frame, in.uv), d = shown(color(t, p), frame, in.uv);
        return float4(mix(mix(a, b, share.x), mix(c, d, share.x), share.y), 1.0);
    }

    // Smooth contours: weight per color within 3 pixels of the 4 × picture
    fragment float4 screen_smooth(VOut in [[stage_in]], texture2d<float> t [[texture(0)]],
                                  texture2d<float> frame [[texture(1)]]) {
        int2 size = int2(t.get_width(), t.get_height());
        float2 pos = in.uv * float2(size);
        float per = max(fwidth(pos).x, 1e-4);               // pixels of the 4 × picture per output pixel
        float4 here = t.read(uint2(clamp(int2(pos), int2(0), size - 1)));
        if (here.a > 0.75) return float4(shown(pack_float_to_unorm4x8(float4(here.rgb, 0.0)), frame, in.uv), 1.0);
        pos -= 0.5;
        float2 base = floor(pos);
        const int N = 6;                                    // more colors at one spot are left out
        uint colors[N];
        float weights[N];
        int n = 0;
        for (int j = -2; j <= 3; j++) {
            float dy = (base.y + float(j) - pos.y) / 3.0;
            float wy = 1.0 - dy * dy;
            for (int i = -2; i <= 3; i++) {
                float dx = (base.x + float(i) - pos.x) / 3.0;
                float w = wy * (1.0 - dx * dx);
                uint c = color(t, int2(base) + int2(i, j));
                int k = 0;
                while (k < n && colors[k] != c) k++;
                if (k == n) {
                    if (n == N) continue;
                    colors[n] = c;
                    weights[n++] = 0.0;
                }
                weights[k] += w;
            }
        }
        int a = 0, b = -1;
        float sum = weights[0];
        for (int k = 1; k < n; k++) {
            sum += weights[k];
            if (weights[k] > weights[a]) { b = a; a = k; }
            else if (b < 0 || weights[k] > weights[b]) b = k;
        }
        float3 rgb = shown(colors[a], frame, in.uv);
        if (b < 0) return float4(rgb, 1.0);
        float mix1 = clamp(0.5 + (weights[a] - weights[b]) / sum * 2.0 / per, 0.0, 1.0);
        return float4(mix(shown(colors[b], frame, in.uv), rgb, mix1), 1.0);
    }

    // ---------- tube television ----------

    static float3 light(float3 c) { return pow(c, 2.2); }

    fragment float4 screen_signal(VOut in [[stage_in]], texture2d<float> t [[texture(0)]]) {
        int2 size = int2(t.get_width(), t.get_height());
        float x = in.uv.x * float(size.x) - 0.5;
        int y = int(in.uv.y * float(size.y)), base = int(floor(x + 0.5));
        const float3 luma = float3(0.299, 0.587, 0.114);
        float bright = 0.0, brights = 0.0, colors = 0.0;
        float3 color = float3(0.0);
        for (int i = -4; i <= 4; i++) {
            int px = clamp(base + i, 0, size.x - 1);
            float d = float(base + i) - x;
            float3 here = t.read(uint2(px, y)).rgb, above = t.read(uint2(px, max(y - 1, 0))).rgb;
            float w = exp(-0.5 * d * d / (0.42 * 0.42));
            bright += w * dot(here, luma);
            brights += w;
            w = exp(-0.5 * d * d / (1.3 * 1.3));
            color += w * 0.5 * (here - dot(here, luma) + above - dot(above, luma));
            colors += w;
        }
        return float4(light(max(bright / brights + color / colors, 0.0)), 1.0);
    }

    fragment float4 screen_glow(VOut in [[stage_in]], texture2d<float> t [[texture(0)]],
                                sampler s [[sampler(0)]]) {
        float2 size = float2(t.get_width(), t.get_height()), pos = in.uv * size;
        float3 sum = float3(0.0);
        float weights = 0.0;
        for (int j = -5; j <= 5; j++)
            for (int i = -5; i <= 5; i++) {
                float2 d = float2(i, j) * 2.0;
                float w = exp(-0.5 * dot(d, d) / (4.0 * 4.0));
                sum += w * light(t.sample(s, (pos + d) / size).rgb);
                weights += w;
            }
        return float4(sum / weights, 1.0);
    }

    fragment float4 screen_tv(VOut in [[stage_in]], texture2d<float> t [[texture(0)]],
                              texture2d<float> glow [[texture(1)]], sampler s [[sampler(0)]]) {
        float lines = float(t.get_height()), y = in.uv.y * lines - 0.5, base = floor(y);
        float per = fwidth(y);                                  // lines per screen pixel
        float thin = mix(0.29, 0.5, smoothstep(0.3, 0.5, per)); // too small a picture: no gaps
        float3 sum = float3(0.0);
        for (int j = -1; j <= 2; j++) {
            float3 c = t.sample(s, float2(in.uv.x, (base + float(j) + 0.5) / lines)).rgb;
            float d = base + float(j) - y;
            float3 width = mix(float3(thin), float3(0.46), sqrt(saturate(c)));
            float3 spread = width * width + per * per / 12.0;
            sum += c * exp(-0.5 * d * d / spread) / sqrt(2.0 * M_PI_F * spread);
        }
        sum = sum * 0.95 + glow.sample(s, in.uv).rgb * 0.06;
        return float4(pow(saturate(sum), 1.0 / 2.2), 1.0);
    }
    """
}
