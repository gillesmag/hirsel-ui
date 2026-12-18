// Independently compare the CPU rendering to reviewed examples of the
// actual Hirsel app. Metal vs CPU is a separate, tighter per-pixel check.
// A small color tolerance accommodates system font changes across SDKs.
import Foundation
import CoreGraphics
import ImageIO

func fail(_ reason: String) -> Never {
    FileHandle.standardError.write(Data((reason + "\n").utf8))
    exit(1)
}

struct Raster {
    let width: Int
    let height: Int
    let bytes: [UInt8]

    init(_ url: URL) {
        guard let source = CGImageSourceCreateWithURL(url as CFURL, nil),
              let image = CGImageSourceCreateImageAtIndex(source, 0, nil),
              let srgb = CGColorSpace(name: CGColorSpace.sRGB),
              image.width > 0, image.height > 0, image.width <= 4096, image.height <= 4096 else {
            fail("Invalid or missing image at \(url.path)")
        }
        let w = image.width, h = image.height
        var rgba = [UInt8](repeating: 0, count: w * h * 4)
        rgba.withUnsafeMutableBytes { pixels in
            guard let cg = CGContext(data: pixels.baseAddress, width: w, height: h,
                                     bitsPerComponent: 8, bytesPerRow: w * 4, space: srgb,
                                     bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue) else {
                fail("Cannot decode \(url.lastPathComponent)")
            }
            cg.draw(image, in: CGRect(x: 0, y: 0, width: w, height: h))
        }
        width = w
        height = h
        bytes = rgba
    }
}

func compare(_ expected: Raster, _ actual: Raster, name: String) {
    guard actual.width == expected.width, actual.height == expected.height else {
        fail("\(name) changed size to \(actual.width)x\(actual.height)")
    }
    // A tile compares the amount and color of ink near each control.
    // Antialiasing can move individual pixels while preserving local color.
    let size = 16
    var divergent = 0, tiles = 0, difference = 0
    for top in stride(from: 0, to: expected.height, by: size) {
        for left in stride(from: 0, to: expected.width, by: size) {
            var sums = [0, 0, 0, 0]
            var count = 0
            for y in top ..< min(top + size, expected.height) {
                for x in left ..< min(left + size, expected.width) {
                    let i = (y * expected.width + x) * 4
                    for channel in 0 ..< 4 {
                        sums[channel] += Int(actual.bytes[i + channel]) - Int(expected.bytes[i + channel])
                    }
                    count += 1
                }
            }
            let delta = sums.map { abs($0) }.max()!
            if delta > 14 * count { divergent += 1 }
            difference += delta
            tiles += 1
        }
    }
    let mean = Double(difference) / Double(expected.width * expected.height)
    print("\(name) changed \(divergent)/\(tiles) tiles, mean local difference \(mean)")
    if divergent * 100 > tiles * 2 || mean > 1.5 {
        fail("Review the visual regression in \(name). Update the golden only after inspecting the change.")
    }
}

guard CommandLine.arguments.count == 3 else { fail("usage: compare-notes goldens/ out/") }
let folders = CommandLine.arguments.dropFirst().map { URL(fileURLWithPath: $0, isDirectory: true) }
for name in ["notes", "notes_compact", "notes_settings"] {
    let images = folders.map { Raster($0.appendingPathComponent(name + "_cpu.png")) }
    compare(images[0], images[1], name: name)
}
