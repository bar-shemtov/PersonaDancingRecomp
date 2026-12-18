// Prints "<windowID> <ownerPID> <width>x<height> <name>" for on-screen windows
// owned by a process whose name matches argv[1] (default "shadps4").
// Dev-only oracle helper; not part of any shipped target.
import Foundation
import CoreGraphics

let target = CommandLine.arguments.count > 1 ? CommandLine.arguments[1] : "shadps4"
let options: CGWindowListOption = [.optionOnScreenOnly, .excludeDesktopElements]
guard let info = CGWindowListCopyWindowInfo(options, kCGNullWindowID) as? [[String: Any]] else {
    FileHandle.standardError.write("CGWindowListCopyWindowInfo failed\n".data(using: .utf8)!)
    exit(2)
}
var found = 0
for w in info {
    let owner = (w[kCGWindowOwnerName as String] as? String) ?? ""
    guard owner.lowercased().contains(target.lowercased()) else { continue }
    let wid = (w[kCGWindowNumber as String] as? Int) ?? -1
    let pid = (w[kCGWindowOwnerPID as String] as? Int) ?? -1
    let name = (w[kCGWindowName as String] as? String) ?? ""
    let layer = (w[kCGWindowLayer as String] as? Int) ?? -1
    var size = "?x?"
    if let b = w[kCGWindowBounds as String] as? [String: Any],
       let ww = b["Width"] as? Double, let hh = b["Height"] as? Double {
        size = "\(Int(ww))x\(Int(hh))"
    }
    print("\(wid) \(pid) \(size) layer=\(layer) owner=\(owner) name=\(name)")
    found += 1
}
if found == 0 { exit(1) }
