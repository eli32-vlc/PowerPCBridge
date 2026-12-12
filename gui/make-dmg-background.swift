// Draws the flat background used inside the installer disk image.

import CoreGraphics
import Foundation
import ImageIO
import UniformTypeIdentifiers

let width = 1040
let height = 320
let ctx = CGContext(data: nil, width: width, height: height, bitsPerComponent: 8, bytesPerRow: 0,
                    space: CGColorSpaceCreateDeviceRGB(), bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)!
ctx.setFillColor(CGColor(red: 0.945, green: 0.945, blue: 0.955, alpha: 1))
ctx.fill(CGRect(x: 0, y: 0, width: width, height: height))

let ink = CGColor(red: 0.42, green: 0.45, blue: 0.52, alpha: 1)
ctx.setStrokeColor(ink)
ctx.setFillColor(ink)
ctx.setLineWidth(18)
ctx.setLineCap(.round)
ctx.setLineJoin(.round)

let y = CGFloat(height) * 0.52
let left = CGFloat(width) * 0.34
let right = CGFloat(width) * 0.66
ctx.move(to: CGPoint(x: left, y: y))
ctx.addLine(to: CGPoint(x: right - 34, y: y))
ctx.strokePath()

let head = CGMutablePath()
head.move(to: CGPoint(x: right - 58, y: y - 32))
head.addLine(to: CGPoint(x: right, y: y))
head.addLine(to: CGPoint(x: right - 58, y: y + 32))
head.closeSubpath()
ctx.addPath(head)
ctx.fillPath()

let out = CommandLine.arguments.count > 1 ? CommandLine.arguments[1] : "background.png"
let url = URL(fileURLWithPath: out) as CFURL
let dest = CGImageDestinationCreateWithURL(url, UTType.png.identifier as CFString, 1, nil)!
CGImageDestinationAddImage(dest, ctx.makeImage()!, nil)
CGImageDestinationFinalize(dest)
