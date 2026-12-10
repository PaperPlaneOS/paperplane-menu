// SPDX-License-Identifier: GPL-3.0-or-later
// Prints the text of each QR code in a picture, one per line, with Apple's own reader (Core Image's
// CIDetector, as a Mac or iPhone sees it). macOS only: tests/test_menu.py TestXfer skips it elsewhere.
//
//   swift tests/qr_decode.swift PICTURE.png
import CoreImage
import Foundation

guard CommandLine.arguments.count == 2,
      let image = CIImage(contentsOf: URL(fileURLWithPath: CommandLine.arguments[1])) else {
    FileHandle.standardError.write("usage: qr_decode.swift PICTURE\n".data(using: .utf8)!)
    exit(2)
}
let detector = CIDetector(ofType: CIDetectorTypeQRCode, context: nil,
                          options: [CIDetectorAccuracy: CIDetectorAccuracyHigh])!
for feature in detector.features(in: image) {
    if let qr = feature as? CIQRCodeFeature, let text = qr.messageString {
        print(text)
    }
}
