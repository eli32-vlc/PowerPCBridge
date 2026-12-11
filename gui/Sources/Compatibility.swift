// Mach-O inspection and compatibility assessment for Leopard-era programs.

import AppKit
import Foundation

struct CompatibilityItem: Identifiable {
  enum State {
    case good, warning, bad, unknown

    var symbol: String {
      switch self {
      case .good: return "checkmark.circle.fill"
      case .warning: return "exclamationmark.triangle.fill"
      case .bad: return "xmark.circle.fill"
      case .unknown: return "questionmark.circle"
      }
    }
  }

  let id = UUID()
  let title: String
  let detail: String
  let state: State
}

struct TargetAssessment {
  let version: String?
  let architectures: Architectures
  let dependencies: [String]
  let missingDependencies: [String]
  let items: [CompatibilityItem]

  var canRunPowerPC: Bool { architectures.contains(.powerpc) }
  var hasBlockingProblem: Bool { items.contains { $0.state == .bad } }
}

enum CompatibilityInspector {
  static func bundleURL(for target: URL) -> Bundle? {
    if let bundle = Bundle(url: target), bundle.executableURL != nil { return bundle }
    let enclosing = target.deletingLastPathComponent().deletingLastPathComponent().deletingLastPathComponent()
    if let bundle = Bundle(url: enclosing), bundle.executableURL != nil { return bundle }
    return nil
  }

  static func version(of target: URL) -> String? {
    guard let bundle = bundleURL(for: target) else { return nil }
    return bundle.object(forInfoDictionaryKey: "CFBundleShortVersionString") as? String ??
      bundle.object(forInfoDictionaryKey: "CFBundleVersion") as? String
  }

  static func executable(of target: URL) -> URL {
    bundleURL(for: target)?.executableURL ?? target
  }

  static func assess(target: URL, sysroot: String, keysInstalled: Bool) -> TargetAssessment {
    let executable = executable(of: target)
    let architectures = Architectures.of(target)
    let dependencies = machODependencies(of: executable)
    let missing = dependencies.filter { dependency in
      !dependencyExists(dependency, executable: executable, sysroot: sysroot)
    }
    var items: [CompatibilityItem] = []
    items.append(CompatibilityItem(title: "Program", detail: version(of: target).map { "version \($0)" } ?? "selected", state: .unknown))

    if architectures.contains(.powerpc) {
      items.append(CompatibilityItem(title: "PowerPC code", detail: "present", state: .good))
    } else if architectures.contains(.intel) {
      items.append(CompatibilityItem(title: "PowerPC code", detail: "Intel only; PowerPC mode unavailable", state: .warning))
    } else {
      items.append(CompatibilityItem(title: "PowerPC code", detail: "not present", state: .bad))
    }

    if !dependencies.isEmpty {
      if missing.isEmpty {
        items.append(CompatibilityItem(title: "Leopard libraries", detail: "\(dependencies.count) linked libraries found", state: .good))
      } else {
        items.append(CompatibilityItem(title: "Leopard libraries", detail: "\(missing.count) of \(dependencies.count) missing from the system root", state: .bad))
      }
    } else {
      items.append(CompatibilityItem(title: "Leopard libraries", detail: "no dynamic library list found", state: .unknown))
    }

    if architectures.contains(.intel), !architectures.contains(.powerpc), !keysInstalled {
      items.append(CompatibilityItem(title: "Intel windowed apps", detail: "SMC keys not installed", state: .warning))
    }

    return TargetAssessment(version: version(of: target),
                            architectures: architectures,
                            dependencies: dependencies,
                            missingDependencies: missing,
                            items: items)
  }

  /// Whether a linked library is present. System paths belong in the Leopard
  /// system root; executable-relative paths belong beside the target program.
  /// Other dynamic-linker variables are left unreported rather than treated as
  /// certain failures, because their search paths depend on the program.
  static func dependencyExists(_ dependency: String, executable: URL, sysroot: String) -> Bool {
    for variable in ["@executable_path", "@loader_path"] {
      let prefix = variable + "/"
      if dependency.hasPrefix(prefix) {
        let relative = String(dependency.dropFirst(prefix.count))
        let resolved = executable.deletingLastPathComponent().appendingPathComponent(relative).standardized
        return FileManager.default.fileExists(atPath: resolved.path)
      }
    }
    guard dependency.hasPrefix("/") else { return true }
    return FileManager.default.fileExists(atPath: sysroot + dependency)
  }

  /// Reads the dependency paths in a 32-bit Mach-O or universal binary. The
  /// PowerPC slice is preferred because it is the primary target of the bridge.
  static func machODependencies(of executable: URL) -> [String] {
    guard let data = try? Data(contentsOf: executable, options: .mappedIfSafe), data.count >= 28 else { return [] }

    func be32(_ data: Data, _ offset: Int) -> UInt32 {
      guard offset >= 0, offset + 4 <= data.count else { return 0 }
      return data[offset..<offset + 4].reduce(0) { $0 << 8 | UInt32($1) }
    }
    func le32(_ data: Data, _ offset: Int) -> UInt32 { be32(data, offset).byteSwapped }

    struct Slice {
      let offset: Int
      let bigEndian: Bool
      let cpu: UInt32
    }

    func header(at offset: Int) -> Slice? {
      guard offset + 28 <= data.count else { return nil }
      let magic = be32(data, offset)
      switch magic {
      case 0xFEED_FACE:
        return Slice(offset: offset, bigEndian: true, cpu: be32(data, offset + 4))
      case 0xCEFA_EDFE:
        return Slice(offset: offset, bigEndian: false, cpu: le32(data, offset + 4))
      default:
        return nil
      }
    }

    var slices: [Slice] = []
    if be32(data, 0) == 0xCAFE_BABE {
      let count = min(Int(be32(data, 4)), 32)
      for index in 0..<count {
        let entry = 8 + index * 20
        let cpu = be32(data, entry)
        let offset = Int(be32(data, entry + 8))
        if let slice = header(at: offset) {
          slices.append(Slice(offset: offset, bigEndian: slice.bigEndian, cpu: cpu))
        }
      }
    } else if let slice = header(at: 0) {
      slices = [slice]
    }

    guard !slices.isEmpty else { return [] }
    let chosen = slices.first(where: { $0.cpu == 18 }) ?? slices.first(where: { $0.cpu == 7 }) ?? slices[0]
    let u32: (Int) -> UInt32 = { chosen.bigEndian ? be32(data, $0) : le32(data, $0) }
    let commandCount = Int(u32(chosen.offset + 16))
    var cursor = chosen.offset + 28
    var found: [String] = []

    for _ in 0..<min(commandCount, 4096) {
      guard cursor + 8 <= data.count else { break }
      let command = u32(cursor)
      let size = Int(u32(cursor + 4))
      guard size >= 8, cursor + size <= data.count else { break }
      if command == 0xC || command == 0x18 || command == 0x1F || command == 0x23 {
        let nameOffset = Int(u32(cursor + 8))
        let start = cursor + nameOffset
        if nameOffset >= 24, start < cursor + size, start < data.count {
          var end = start
          while end < data.count && end < cursor + size && data[end] != 0 { end += 1 }
          if let path = String(data: data[start..<end], encoding: .utf8), !path.isEmpty {
            found.append(path)
          }
        }
      }
      cursor += size
    }

    var unique: [String] = []
    for path in found where !unique.contains(path) { unique.append(path) }
    return unique.sorted()
  }
}
