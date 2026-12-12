// Draws PowerPCBridge's flat processor-and-bridge icon into an .iconset
// folder for iconutil. Usage: make-icon <folder>.iconset

import CoreGraphics
import Foundation
import ImageIO
import UniformTypeIdentifiers

func roundedRect(_ rect: CGRect, radius: CGFloat) -> CGPath {
  CGPath(roundedRect: rect, cornerWidth: radius, cornerHeight: radius, transform: nil)
}

func drawIcon(size: Int) -> CGImage {
  let s = CGFloat(size)
  let ctx = CGContext(data: nil, width: size, height: size, bitsPerComponent: 8, bytesPerRow: 0,
                      space: CGColorSpaceCreateDeviceRGB(), bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)!
  let cream = CGColor(red: 0.96, green: 0.89, blue: 0.72, alpha: 1)
  let amber = CGColor(red: 0.91, green: 0.55, blue: 0.17, alpha: 1)

  let inset = s * 100 / 1024
  let tile = CGRect(x: inset, y: inset, width: s - 2 * inset, height: s - 2 * inset)
  ctx.addPath(roundedRect(tile, radius: tile.width * 0.225))
  ctx.setFillColor(CGColor(red: 0.18, green: 0.20, blue: 0.25, alpha: 1))
  ctx.fillPath()

  // The processor: a square die with short pins on all four sides.
  let dieSize = tile.width * 0.34
  let die = CGRect(x: tile.midX - dieSize / 2, y: tile.minY + tile.height * 0.20,
                   width: dieSize, height: dieSize)
  ctx.setFillColor(cream)
  ctx.addPath(roundedRect(die, radius: dieSize * 0.12))
  ctx.fillPath()
  ctx.setFillColor(amber)
  let coreInset = dieSize * 0.22
  ctx.addPath(roundedRect(die.insetBy(dx: coreInset, dy: coreInset), radius: dieSize * 0.06))
  ctx.fillPath()

  ctx.setStrokeColor(cream)
  ctx.setLineWidth(tile.width * 0.026)
  ctx.setLineCap(.round)
  for fraction in [0.28, 0.50, 0.72] {
    let x = die.minX + die.width * fraction
    ctx.move(to: CGPoint(x: x, y: die.minY - tile.height * 0.065))
    ctx.addLine(to: CGPoint(x: x, y: die.minY - tile.height * 0.015))
    ctx.move(to: CGPoint(x: x, y: die.maxY + tile.height * 0.015))
    ctx.addLine(to: CGPoint(x: x, y: die.maxY + tile.height * 0.065))
    let y = die.minY + die.height * fraction
    ctx.move(to: CGPoint(x: die.minX - tile.width * 0.065, y: y))
    ctx.addLine(to: CGPoint(x: die.minX - tile.width * 0.015, y: y))
    ctx.move(to: CGPoint(x: die.maxX + tile.width * 0.015, y: y))
    ctx.addLine(to: CGPoint(x: die.maxX + tile.width * 0.065, y: y))
  }
  ctx.strokePath()

  // The bridge: one arch, a level deck and two piers.
  let baseY = tile.minY + tile.height * 0.72
  ctx.setStrokeColor(cream)
  ctx.setLineWidth(tile.width * 0.045)
  ctx.move(to: CGPoint(x: tile.minX + tile.width * 0.18, y: baseY))
  ctx.addQuadCurve(to: CGPoint(x: tile.minX + tile.width * 0.82, y: baseY),
                   control: CGPoint(x: tile.midX, y: baseY - tile.height * 0.20))
  ctx.strokePath()

  ctx.setLineWidth(tile.width * 0.035)
  ctx.move(to: CGPoint(x: tile.minX + tile.width * 0.15, y: baseY + tile.height * 0.06))
  ctx.addLine(to: CGPoint(x: tile.minX + tile.width * 0.85, y: baseY + tile.height * 0.06))
  for x in [tile.minX + tile.width * 0.24, tile.minX + tile.width * 0.76] {
    ctx.move(to: CGPoint(x: x, y: baseY - tile.height * 0.01))
    ctx.addLine(to: CGPoint(x: x, y: baseY + tile.height * 0.13))
  }
  ctx.strokePath()

  return ctx.makeImage()!
}

let folder = CommandLine.arguments.count > 1 ? CommandLine.arguments[1] : "AppIcon.iconset"
try? FileManager.default.createDirectory(atPath: folder, withIntermediateDirectories: true)
for base in [16, 32, 128, 256, 512] {
  for scale in [1, 2] {
    let name = scale == 1 ? "icon_\(base)x\(base).png" : "icon_\(base)x\(base)@2x.png"
    let url = URL(fileURLWithPath: folder).appendingPathComponent(name) as CFURL
    let dest = CGImageDestinationCreateWithURL(url, UTType.png.identifier as CFString, 1, nil)!
    CGImageDestinationAddImage(dest, drawIcon(size: base * scale), nil)
    CGImageDestinationFinalize(dest)
  }
}
