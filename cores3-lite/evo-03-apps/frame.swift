// frame.swift: crop a photo to 320 x 240 around the people in it.
//
//   frame <photo> <out.png>
//
// Finds the faces with macOS Vision and takes the largest 4:3 window that fits
// in the photo around them: the faces with room for hair, chin and sides,
// a little above the middle. The photo is turned the right way up first (EXIF orientation).
// Exits with 2 when it finds no face, so photos.sh can use its own crop.
import CoreImage
import Foundation
import ImageIO
import UniformTypeIdentifiers
import Vision

let args = CommandLine.arguments
guard args.count == 3 else {
    FileHandle.standardError.write("usage: frame <photo> <out.png>\n".data(using: .utf8)!)
    exit(1)
}
guard let image = CIImage(contentsOf: URL(fileURLWithPath: args[1]),
                          options: [.applyOrientationProperty: true]) else {
    FileHandle.standardError.write("cannot read \(args[1])\n".data(using: .utf8)!)
    exit(1)
}
let extent = image.extent
let W = extent.width, H = extent.height

let request = VNDetectFaceRectanglesRequest()
try VNImageRequestHandler(ciImage: image).perform([request])
let faces = request.results ?? []
guard !faces.isEmpty else { exit(2) }

// All the faces in one box, in pixels with the origin at the bottom left
// (Vision's and Core Image's way).
var box = faces[0].boundingBox
for f in faces.dropFirst() { box = box.union(f.boundingBox) }
box = CGRect(x: box.minX * W, y: box.minY * H, width: box.width * W, height: box.height * H)

// Vision's face boxes stop at the forehead and the chin. Add room for the
// hair (half a face above), the chin (a quarter below) and the sides (a third).
let faceH = faces.map { $0.boundingBox.height * H }.reduce(0, +) / CGFloat(faces.count)
let faceW = faces.map { $0.boundingBox.width * W }.reduce(0, +) / CGFloat(faces.count)
let left = box.minX - faceW / 3, right = box.maxX + faceW / 3
// From the top, and never past the photo's edges.
let top = max(0, (H - box.maxY) - faceH / 2), bottom = min(H, (H - box.minY) + faceH / 4)

// The largest 4:3 window, placed around the people and kept inside the photo.
// When they fit, the spare room goes 40 % above and 60 % below them (room
// for shoulders).
let aspect: CGFloat = 4.0 / 3.0
let cw = min(W, H * aspect), ch = cw / aspect
// Only the height decides: a little side margin may be cut, a face may not.
let fits = bottom - top <= ch && box.width <= cw
var x = (left + right) / 2 - cw / 2
var yTop = fits ? top - 0.4 * (ch - (bottom - top)) : (top + bottom) / 2 - ch / 2
x = max(0, min(x, W - cw))
yTop = max(0, min(yTop, H - ch))

// A part of the photo (from the top), scaled to fill w x h.
func region(_ x: CGFloat, _ yTop: CGFloat, _ w: CGFloat, _ h: CGFloat, to ow: CGFloat, _ oh: CGFloat) -> CIImage {
    let r = CGRect(x: extent.minX + x, y: extent.minY + H - yTop - h, width: w, height: h)
    return image.cropped(to: r)
        .transformed(by: CGAffineTransform(translationX: -r.minX, y: -r.minY))
        .applyingFilter("CILanczosScaleTransform", parameters: [
            kCIInputScaleKey: oh / h, kCIInputAspectRatioKey: (ow / oh) / (w / h),
        ])
}

var picture: CIImage
var how: String
if fits {
    picture = region(x, yTop, cw, ch, to: 320, 240)
    how = "crop \(Int(cw)) x \(Int(ch)) at \(Int(x)),\(Int(yTop))"
} else {
    // They do not fit (two heads one above the other in a tall photo): show
    // them whole, as large as the screen allows, on a blurred and darker copy
    // of the photo.
    let t = max(0, top), b = min(H, bottom)
    let l = max(0, min(left, (left + right) / 2 - (b - t) * aspect / 2))
    let r = min(W, max(right, (left + right) / 2 + (b - t) * aspect / 2))
    let h = b - t, w = min(r - l, h * aspect)
    let ow = (w / h * 240).rounded()
    let people = region((l + r - w) / 2, t, w, h, to: ow, 240)
        .transformed(by: CGAffineTransform(translationX: ((320 - ow) / 2).rounded(), y: 0))
    let back = region(x, yTop, cw, ch, to: 320, 240)
        .clampedToExtent()
        .applyingFilter("CIGaussianBlur", parameters: [kCIInputRadiusKey: 12])
        .applyingFilter("CIExposureAdjust", parameters: [kCIInputEVKey: -0.9])
        .cropped(to: CGRect(x: 0, y: 0, width: 320, height: 240))
    picture = people.composited(over: back)
    how = "people \(Int(w)) x \(Int(h)) shown whole on a blurred photo"
}

// For a small screen: a little sharper after the big shrink, a little more
// vibrant colors.
picture = picture
    .applyingFilter("CISharpenLuminance", parameters: [kCIInputSharpnessKey: 0.4, kCIInputRadiusKey: 1.2])
    .applyingFilter("CIVibrance", parameters: ["inputAmount": 0.2])

// iPhone photos are Display P3; the screen is close to sRGB. Core Image reads
// the photo's profile, and the output is made in sRGB.
let srgb = CGColorSpace(name: CGColorSpace.sRGB)!
let context = CIContext(options: [.workingColorSpace: CGColorSpace(name: CGColorSpace.extendedLinearSRGB)!])
guard let cg = context.createCGImage(picture, from: CGRect(x: 0, y: 0, width: 320, height: 240),
                                     format: .RGBA8, colorSpace: srgb),
      let dest = CGImageDestinationCreateWithURL(URL(fileURLWithPath: args[2]) as CFURL,
                                                 UTType.png.identifier as CFString, 1, nil) else {
    exit(1)
}
CGImageDestinationAddImage(dest, cg, nil)
guard CGImageDestinationFinalize(dest) else { exit(1) }
print("\(faces.count) face(s), \(how)")
