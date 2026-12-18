// Dev-only oracle helper: places two PNGs side by side on a black canvas.
// Usage: side_by_side <left.png> <right.png> <out.png>
// Each image is drawn at its own pixel size, top-aligned, with a 16 px gap.
import Foundation
import CoreGraphics
import ImageIO

func load(_ path: String) -> CGImage {
    let url = URL(fileURLWithPath: path) as CFURL
    guard let src = CGImageSourceCreateWithURL(url, nil),
          let img = CGImageSourceCreateImageAtIndex(src, 0, nil) else {
        FileHandle.standardError.write("cannot load \(path)\n".data(using: .utf8)!)
        exit(1)
    }
    return img
}

let args = CommandLine.arguments
guard args.count == 4 else { print("usage: side_by_side left right out"); exit(2) }
let l = load(args[1]), r = load(args[2])
let gap = 16
let w = l.width + gap + r.width
let h = max(l.height, r.height)
let cs = CGColorSpaceCreateDeviceRGB()
let ctx = CGContext(data: nil, width: w, height: h, bitsPerComponent: 8, bytesPerRow: 0,
                    space: cs, bitmapInfo: CGImageAlphaInfo.noneSkipLast.rawValue)!
ctx.setFillColor(CGColor(red: 0.2, green: 0.2, blue: 0.2, alpha: 1))
ctx.fill(CGRect(x: 0, y: 0, width: w, height: h))
// CoreGraphics origin is bottom-left; draw top-aligned.
ctx.draw(l, in: CGRect(x: 0, y: h - l.height, width: l.width, height: l.height))
ctx.draw(r, in: CGRect(x: l.width + gap, y: h - r.height, width: r.width, height: r.height))
let out = ctx.makeImage()!
let dest = CGImageDestinationCreateWithURL(URL(fileURLWithPath: args[3]) as CFURL, "public.png" as CFString, 1, nil)!
CGImageDestinationAddImage(dest, out, nil)
CGImageDestinationFinalize(dest)
print("wrote \(args[3]) \(w)x\(h)")
