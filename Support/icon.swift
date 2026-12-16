// Draws the app icon into an .iconset folder.
import AppKit
let out = URL(fileURLWithPath: CommandLine.arguments[1])
for (pt, scale) in [(16, 1), (16, 2), (32, 1), (32, 2), (128, 1), (128, 2), (256, 1), (256, 2), (512, 1), (512, 2)] {
    let n = pt * scale
    let c = CGContext(data: nil, width: n, height: n, bitsPerComponent: 8, bytesPerRow: 0, space: CGColorSpace(name: CGColorSpace.sRGB)!, bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)!
    c.scaleBy(x: CGFloat(n) / 1024, y: CGFloat(n) / 1024)
    func rgb(_ r: CGFloat, _ g: CGFloat, _ b: CGFloat) -> CGColor { CGColor(srgbRed: r, green: g, blue: b, alpha: 1) }
    c.addPath(CGPath(roundedRect: CGRect(x: 100, y: 100, width: 824, height: 824), cornerWidth: 185, cornerHeight: 185, transform: nil)); c.clip()
    c.setFillColor(rgb(0.80, 0.16, 0.17)); c.fill(CGRect(x: 0, y: 0, width: 1024, height: 1024))
    c.setFillColor(rgb(1, 1, 1)); c.addPath(CGPath(roundedRect: CGRect(x: 285, y: 220, width: 454, height: 584), cornerWidth: 34, cornerHeight: 34, transform: nil)); c.fillPath()
    c.setFillColor(rgb(0.80, 0.82, 0.86))
    for (y, w) in [(690, 330), (620, 330), (550, 220)] { c.fill(CGRect(x: 347, y: y, width: w, height: 30)) }
    c.setStrokeColor(rgb(0.08, 0.16, 0.5)); c.setLineWidth(26); c.setLineCap(.round); c.setLineJoin(.round)
    c.move(to: CGPoint(x: 345, y: 330))
    c.addCurve(to: CGPoint(x: 470, y: 440), control1: CGPoint(x: 400, y: 300), control2: CGPoint(x: 500, y: 440))
    c.addCurve(to: CGPoint(x: 520, y: 340), control1: CGPoint(x: 430, y: 440), control2: CGPoint(x: 450, y: 290))
    c.addCurve(to: CGPoint(x: 680, y: 380), control1: CGPoint(x: 590, y: 400), control2: CGPoint(x: 590, y: 280)); c.strokePath()
    let png = NSBitmapImageRep(cgImage: c.makeImage()!).representation(using: .png, properties: [:])!
    try png.write(to: out.appendingPathComponent("icon_\(pt)x\(pt)\(scale == 2 ? "@2x" : "").png"))
}
