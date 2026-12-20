// Frame.swift – fetches the newest finished frame as a CGImage (macOS and iOS).

import CoreGraphics

final class FrameSource {
    static let width = Int(C64HOST_W)
    static let height = Int(C64HOST_H)

    private let host: OpaquePointer
    private var lastSeq: UInt64 = 0

    init(host: OpaquePointer) {
        self.host = host
    }

    /// New frame since the last call, otherwise nil
    func nextImage() -> CGImage? {
        var seq: UInt64 = 0
        guard let pixels = c64host_frame(host, &seq), seq != lastSeq else { return nil }
        lastSeq = seq
        return FrameSource.image(pixels)
    }

    /// The newest finished frame, whether new or not (e.g. for save game pictures)
    static func currentImage(host: OpaquePointer) -> CGImage? {
        var seq: UInt64 = 0
        guard let pixels = c64host_frame(host, &seq) else { return nil }
        return image(pixels)
    }

    private static func image(_ pixels: UnsafePointer<UInt8>) -> CGImage? {
        let colorSpace = CGColorSpace(name: CGColorSpace.sRGB)!
        let w = FrameSource.width, h = FrameSource.height
        guard let data = CFDataCreate(nil, pixels, w * h * 4),
              let provider = CGDataProvider(data: data) else { return nil }
        return CGImage(width: w, height: h, bitsPerComponent: 8, bitsPerPixel: 32,
                       bytesPerRow: w * 4, space: colorSpace,
                       bitmapInfo: CGBitmapInfo(rawValue: CGImageAlphaInfo.noneSkipLast.rawValue),
                       provider: provider, decode: nil, shouldInterpolate: false,
                       intent: .defaultIntent)
    }
}
