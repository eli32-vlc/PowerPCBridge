// PowerPCBridge's CrossOver-style launcher window.

import AppKit
import SwiftUI
import UniformTypeIdentifiers

extension Color {
  static let bridgeAccent = Color(red: 0.64, green: 0.17, blue: 0.10)
  static let bridgeSidebar = Color(nsColor: .underPageBackgroundColor)
}

@main
struct PowerPCBridgeApp: App {
  @NSApplicationDelegateAdaptor(AppDelegate.self) private var delegate
  @StateObject private var model = AppModel()

  var body: some Scene {
    WindowGroup("PowerPCBridge") {
      RootView()
        .environmentObject(model)
        .frame(minWidth: 860, minHeight: 620)
        .tint(.bridgeAccent)
    }
    .windowResizability(.contentMinSize)
  }
}

final class AppDelegate: NSObject, NSApplicationDelegate {
  func applicationShouldTerminateAfterLastWindowClosed(_ sender: NSApplication) -> Bool { true }
  func applicationDidFinishLaunching(_ notification: Notification) {
    Task { @MainActor in await LauncherUpdate.checkAndOffer() }
  }
  func applicationWillTerminate(_ notification: Notification) { RunningCommand.stopAll() }
}

enum SidebarItem: Hashable {
  case bottle(String), engine, keys, output
}

struct RootView: View {
  @EnvironmentObject var model: AppModel
  @State private var selection: SidebarItem?

  var body: some View {
    NavigationSplitView {
      List(selection: $selection) {
        Section("Bottles") {
          ForEach(model.bottles) { bottle in
            SidebarRow(title: bottle.name, systemImage: "cylinder.split.1x2",
                       state: bottleState(bottle))
              .tag(SidebarItem.bottle(bottle.id))
              .contextMenu {
                Button("Remove Bottle", role: .destructive) { model.removeBottle(bottle.id) }
                  .disabled(model.bottles.count == 1)
              }
          }
        }
        Section("Advanced") {
          SidebarRow(title: "Engine", systemImage: "cpu",
                     state: model.isBuilt ? .good : .bad)
            .tag(SidebarItem.engine)
          SidebarRow(title: "Intel Keys", systemImage: "key",
                     state: model.keysInstalled ? .good : .warning)
            .tag(SidebarItem.keys)
          SidebarRow(title: "Output", systemImage: "terminal",
                     state: model.running ? .warning : .unknown)
            .tag(SidebarItem.output)
        }
      }
      .listStyle(.sidebar)
      .navigationTitle("PowerPCBridge")
      .frame(minWidth: 220)
      .safeAreaInset(edge: .bottom) {
        HStack {
          Button { model.addBottle() } label: {
            Label("New Bottle", systemImage: "plus")
          }
          .buttonStyle(.borderless)
          Spacer()
        }
        .padding(10)
        .background(.bar)
      }
    } detail: {
      Group {
        switch selection ?? .bottle(model.selectedBottleID) {
        case .bottle(let id):
          BottleView(bottleID: id)
        case .engine:
          EngineView()
        case .keys:
          KeysView()
        case .output:
          OutputView()
        }
      }
      .frame(maxWidth: .infinity, maxHeight: .infinity)
      .background(Color(nsColor: .windowBackgroundColor))
    }
    .onAppear {
      if selection == nil { selection = .bottle(model.selectedBottleID) }
      model.refresh()
    }
    .onChange(of: selection) { _, selected in
      if case .bottle(let id) = selected { model.selectBottle(id) }
    }
    .onChange(of: model.selectedBottleID) { _, id in
      if case .bottle = selection { selection = .bottle(id) }
    }
  }

  private func bottleState(_ bottle: Bottle) -> SidebarRow.State {
    let root = bottle.sysrootChoice.isEmpty ? model.checkoutPath + "/sysroots/10.5" : bottle.sysrootChoice
    return FileManager.default.fileExists(atPath: root + "/usr/lib/dyld") ? .good : .bad
  }
}

struct SidebarRow: View {
  enum State { case good, warning, bad, unknown }
  let title: String
  let systemImage: String
  var state: State? = nil

  var body: some View {
    HStack(spacing: 9) {
      Image(systemName: systemImage)
        .frame(width: 18)
        .foregroundStyle(.secondary)
      Text(title)
      Spacer()
      if let state {
        Circle()
          .fill(color(for: state))
          .frame(width: 7, height: 7)
      }
    }
    .padding(.vertical, 2)
  }

  private func color(for state: State) -> Color {
    switch state {
    case .good: return .green
    case .warning: return .orange
    case .bad: return .red
    case .unknown: return Color(nsColor: .tertiaryLabelColor)
    }
  }
}


// MARK: - Bottles

struct BottleCard<Content: View>: View {
  let title: String
  @ViewBuilder var content: Content

  var body: some View {
    VStack(alignment: .leading, spacing: 12) {
      Text(title)
        .font(.headline)
      content
    }
    .padding(16)
    .frame(maxWidth: .infinity, alignment: .leading)
    .background(Color(nsColor: .controlBackgroundColor))
    .clipShape(RoundedRectangle(cornerRadius: 10))
    .overlay(RoundedRectangle(cornerRadius: 10).stroke(Color(nsColor: .separatorColor)))
  }
}

struct BottleView: View {
  @EnvironmentObject var model: AppModel
  let bottleID: String

  var body: some View {
    VStack(spacing: 0) {
      BottleHeader()
      Divider()
      if !model.sysrootReady && model.applications.isEmpty {
        BottleFirstRun()
      } else {
        ScrollView {
          VStack(alignment: .leading, spacing: 18) {
            HStack(alignment: .top, spacing: 18) {
              ApplicationsCard()
                .frame(width: 292)
              VStack(spacing: 18) {
                BottleSystemCard()
                RunSettingsCard()
                if model.target != nil { CompatibilityCard() }
              }
              .frame(maxWidth: .infinity)
            }
            if model.running || !model.runLog.lines.isEmpty {
              OutputCard()
            }
          }
          .padding(20)
        }
      }
    }
    .onDrop(of: [.fileURL], isTargeted: nil) { providers in
      guard let provider = providers.first else { return false }
      _ = provider.loadObject(ofClass: URL.self) { url, _ in
        if let url { DispatchQueue.main.async { model.selectApplication(url) } }
      }
      return true
    }
  }
}

struct BottleHeader: View {
  @EnvironmentObject var model: AppModel

  var body: some View {
    HStack(spacing: 14) {
      Image(systemName: "cylinder.split.1x2")
        .font(.system(size: 24, weight: .medium))
        .foregroundStyle(.white)
        .frame(width: 48, height: 48)
        .background(Color.bridgeAccent)
        .clipShape(RoundedRectangle(cornerRadius: 10))
      VStack(alignment: .leading, spacing: 3) {
        Text(model.selectedBottle.name)
          .font(.system(size: 24, weight: .semibold))
        Text(model.sysrootPath)
          .font(.caption)
          .foregroundStyle(.secondary)
          .lineLimit(1)
          .truncationMode(.middle)
      }
      Spacer()
      if model.running {
        Button("Stop") { model.stop() }
          .keyboardShortcut(.defaultAction)
      } else {
        Button("Run") { Task { await model.run() } }
          .keyboardShortcut(.defaultAction)
          .buttonStyle(.borderedProminent)
          .disabled(!canRun)
      }
    }
    .padding(.horizontal, 20)
    .padding(.vertical, 14)
    .background(Color(nsColor: .controlBackgroundColor))
  }

  private var canRun: Bool {
    guard model.isReady, model.target != nil else { return false }
    let archs = model.targetArchitectures
    if archs.isEmpty || archs == .modern { return false }
    switch model.mode {
    case .auto: return true
    case .powerpc: return archs.contains(.powerpc)
    case .intel: return archs.contains(.intel)
    }
  }
}

struct BottleFirstRun: View {
  @EnvironmentObject var model: AppModel

  var body: some View {
    VStack(spacing: 18) {
      Spacer()
      Image(systemName: "cylinder")
        .font(.system(size: 52, weight: .light))
        .foregroundStyle(.secondary)
      Text("Set up \(model.selectedBottle.name)")
        .font(.title2.weight(.semibold))
      HStack(spacing: 10) {
        Button("Import Leopard DVD…") { importLeopard() }
          .buttonStyle(.borderedProminent)
          .disabled(model.busy != nil)
        Button("Add Application…") { chooseProgram() }
      }
      if model.busy != nil {
        LogView(log: model.installLog)
          .frame(maxWidth: 620, minHeight: 140)
      }
      Spacer()
    }
    .frame(maxWidth: .infinity, maxHeight: .infinity)
    .padding(28)
  }

  private func chooseProgram() {
    if let url = choosePath(directory: false, types: [.application, .unixExecutable, .item],
                            message: "Choose a PowerPC or 32-bit Intel Mac app") {
      model.selectApplication(url)
    }
  }

  private func importLeopard() {
    let types = ["iso", "dmg", "cdr", "toast", "img"].compactMap { UTType(filenameExtension: $0) } + [.diskImage]
    if let image = choosePath(directory: false, types: types,
                              message: "Choose your Mac OS X 10.5 Leopard install DVD image") {
      Task { await model.importSysroot(from: image) }
    }
  }
}

struct ApplicationsCard: View {
  @EnvironmentObject var model: AppModel

  var body: some View {
    BottleCard(title: "Applications") {
      if model.applications.isEmpty {
        VStack(spacing: 10) {
          Image(systemName: "square.dashed")
            .font(.system(size: 28))
            .foregroundStyle(.secondary)
          Text("Drop an app here")
            .font(.callout)
            .foregroundStyle(.secondary)
        }
        .frame(maxWidth: .infinity)
        .padding(.vertical, 18)
      } else {
        ScrollView {
          VStack(spacing: 2) {
            ForEach(model.applications, id: \.path) { application in
              ApplicationRow(application: application,
                             selected: model.target?.path == application.path,
                             showsPath: !model.isInstalledApplication(application))
                .contentShape(Rectangle())
                .onTapGesture { model.selectApplication(application, remember: false) }
                .contextMenu {
                  Button("Create Shortcut in Applications") { _ = model.createShortcut(for: application) }
                  if model.isRemembered(application) {
                    Button("Remove from Bottle") { model.removeApplication(application) }
                  }
                }
            }
          }
        }
        .frame(maxHeight: 318)
      }
      HStack(spacing: 8) {
        Button("Add…") { chooseProgram() }
        Button("Install…") { chooseInstaller() }
          .disabled(model.busy != nil || !model.sysrootReady)
      }
      .controlSize(.small)
    }
  }

  private func chooseProgram() {
    if let url = choosePath(directory: false, types: [.application, .unixExecutable, .item],
                            message: "Choose a PowerPC or 32-bit Intel Mac app") {
      model.selectApplication(url)
    }
  }

  private func chooseInstaller() {
    let types = ["app", "dmg", "iso", "cdr", "img", "pkg", "mpkg"].compactMap { UTType(filenameExtension: $0) }
    if let url = choosePath(directory: false, types: types + [.diskImage],
                            message: "Choose an application, package or disk image to install") {
      Task { await model.installSoftware(from: url) }
    }
  }
}

struct ApplicationRow: View {
  let application: URL
  let selected: Bool
  var showsPath = true

  var body: some View {
    HStack(spacing: 10) {
      Image(nsImage: NSWorkspace.shared.icon(forFile: application.path))
        .resizable()
        .frame(width: 28, height: 28)
      VStack(alignment: .leading, spacing: 1) {
        Text(application.deletingPathExtension().lastPathComponent)
          .font(.callout.weight(.medium))
          .lineLimit(1)
        if showsPath {
          Text(application.deletingLastPathComponent().path)
            .font(.caption)
            .foregroundStyle(.secondary)
            .lineLimit(1)
            .truncationMode(.middle)
        }
      }
      Spacer()
    }
    .padding(.horizontal, 8)
    .padding(.vertical, 7)
    .background(selected ? Color.bridgeAccent.opacity(0.14) : Color.clear)
    .clipShape(RoundedRectangle(cornerRadius: 7))
  }
}

struct BottleSystemCard: View {
  @EnvironmentObject var model: AppModel

  var body: some View {
    BottleCard(title: "System") {
      HStack(spacing: 8) {
        Circle()
          .fill(model.sysrootReady ? Color.green : Color.orange)
          .frame(width: 8, height: 8)
        Text(model.sysrootReady ? "Mac OS X 10.5 imported" : "Leopard system files needed")
          .font(.callout)
        Spacer()
      }
      HStack(spacing: 8) {
        Button(model.sysrootReady ? "Import Again…" : "Import DVD…") { importLeopard() }
          .disabled(model.busy != nil)
        Button("Choose Root…") {
          if let url = choosePath(directory: true, message: "Choose a Leopard system root") {
            model.sysrootChoice = url.path
          }
        }
        if !model.sysrootChoice.isEmpty {
          Button("Use Default") { model.sysrootChoice = "" }
        }
      }
      .controlSize(.small)
    }
  }

  private func importLeopard() {
    let types = ["iso", "dmg", "cdr", "toast", "img"].compactMap { UTType(filenameExtension: $0) } + [.diskImage]
    if let image = choosePath(directory: false, types: types,
                              message: "Choose your Mac OS X 10.5 Leopard install DVD image") {
      Task { await model.importSysroot(from: image) }
    }
  }
}

struct RunSettingsCard: View {
  @EnvironmentObject var model: AppModel

  var body: some View {
    BottleCard(title: "Run Settings") {
      VStack(alignment: .leading, spacing: 12) {
        VStack(alignment: .leading, spacing: 6) {
          Text("Architecture")
            .font(.caption)
            .foregroundStyle(.secondary)
          Picker("Architecture", selection: $model.mode) {
            ForEach(RunMode.allCases) { mode in Text(mode.title).tag(mode) }
          }
          .pickerStyle(.segmented)
          .labelsHidden()
          .frame(maxWidth: 260)
        }
        VStack(alignment: .leading, spacing: 6) {
          Text("Networking")
            .font(.caption)
            .foregroundStyle(.secondary)
          Toggle("Host Bonjour", isOn: $model.hostBonjour)
            .toggleStyle(.checkbox)
        }
      }
      if let target = model.target {
        HStack(spacing: 10) {
          Image(nsImage: NSWorkspace.shared.icon(forFile: target.path))
            .resizable()
            .frame(width: 32, height: 32)
          VStack(alignment: .leading, spacing: 2) {
            Text(target.deletingPathExtension().lastPathComponent)
              .font(.callout.weight(.medium))
            Text(model.targetArchitectures.description)
              .font(.caption)
              .foregroundStyle(.secondary)
          }
          Spacer()
        }
      }
    }
  }
}

struct CompatibilityCard: View {
  @EnvironmentObject var model: AppModel

  var body: some View {
    BottleCard(title: "Compatibility") {
      if let assessment = model.assessment {
        CompatibilityList(assessment: assessment)
      } else {
        Text("Select an application")
          .font(.callout)
          .foregroundStyle(.secondary)
      }
    }
  }
}

struct OutputCard: View {
  @EnvironmentObject var model: AppModel

  var body: some View {
    BottleCard(title: "Output") {
      LogView(log: model.runLog)
        .frame(minHeight: 150)
    }
  }
}

// MARK: - Shared pieces

struct StatusRow: View {
  enum State { case good, bad, warn, unknown }
  let title: String
  let detail: String
  let state: State

  var body: some View {
    HStack(alignment: .firstTextBaseline, spacing: 10) {
      Image(systemName: symbol)
        .foregroundStyle(color)
        .frame(width: 17)
      Text(title)
        .frame(width: 150, alignment: .leading)
      Text(detail)
        .foregroundStyle(.secondary)
        .textSelection(.enabled)
      Spacer(minLength: 0)
    }
    .padding(.vertical, 3)
  }

  private var symbol: String {
    switch state {
    case .good: return "checkmark.circle.fill"
    case .bad: return "xmark.circle.fill"
    case .warn: return "exclamationmark.triangle.fill"
    case .unknown: return "questionmark.circle"
    }
  }

  private var color: Color {
    switch state {
    case .good: return .green
    case .bad: return .red
    case .warn: return .orange
    case .unknown: return .secondary
    }
  }
}

struct LogView: View {
  @ObservedObject var log: LogBuffer

  var body: some View {
    ScrollViewReader { proxy in
      ScrollView {
        Text(log.lines.map { $0.isEmpty ? " " : $0 }.joined(separator: "\n"))
          .font(.system(.caption, design: .monospaced))
          .frame(maxWidth: .infinity, alignment: .leading)
          .textSelection(.enabled)
          .id("log")
          .padding(10)
      }
      .background(Color(nsColor: .textBackgroundColor))
      .clipShape(RoundedRectangle(cornerRadius: 8))
      .overlay(RoundedRectangle(cornerRadius: 8).stroke(.separator))
      .onChange(of: log.lines.count) { _, count in
        if count > 0 { proxy.scrollTo("log", anchor: .bottom) }
      }
    }
  }
}

func short(_ commit: String?) -> String { commit.map { String($0.prefix(7)) } ?? "not checked" }

func choosePath(directory: Bool, types: [UTType] = [], message: String) -> URL? {
  let panel = NSOpenPanel()
  panel.canChooseDirectories = directory
  panel.canChooseFiles = !directory || !types.isEmpty
  panel.canCreateDirectories = directory
  panel.allowsMultipleSelection = false
  panel.message = message
  if !types.isEmpty { panel.allowedContentTypes = types }
  return panel.runModal() == .OK ? panel.url : nil
}

struct SectionHeader: View {
  let title: String
  var body: some View {
    Text(title)
      .font(.headline)
      .frame(maxWidth: .infinity, alignment: .leading)
      .padding(.top, 8)
  }
}

struct ActionButtonBar: View {
  @EnvironmentObject var model: AppModel

  var body: some View {
    HStack(spacing: 10) {
      if model.running {
        Button("Stop") { model.stop() }
          .keyboardShortcut(.defaultAction)
        Button("Kill All") { Task { await model.killAll() } }
      } else {
        Button("Run") { Task { await model.run() } }
          .keyboardShortcut(.defaultAction)
          .buttonStyle(.borderedProminent)
          .disabled(!canRun)
        Button("Kill All") { Task { await model.killAll() } }
          .disabled(!model.running)
      }
    }
  }

  private var canRun: Bool {
    guard model.isReady, model.target != nil else { return false }
    let archs = model.targetArchitectures
    if archs.isEmpty || archs == .modern { return false }
    switch model.mode {
    case .auto: return true
    case .powerpc: return archs.contains(.powerpc)
    case .intel: return archs.contains(.intel)
    }
  }
}

struct InspectorPane: View {
  @EnvironmentObject var model: AppModel

  var body: some View {
    VStack(alignment: .leading, spacing: 18) {
      VStack(alignment: .leading, spacing: 8) {
        Text("Environment")
          .font(.headline)
        InspectorStatus(title: "Engine", detail: model.isBuilt ? "built" : "not built", good: model.isBuilt)
        InspectorStatus(title: "Leopard", detail: model.sysrootReady ? "imported" : "needed", good: model.sysrootReady)
        InspectorStatus(title: "Intel keys", detail: model.keysInstalled ? "saved" : "optional for PowerPC", good: model.keysInstalled)
      }

      VStack(alignment: .leading, spacing: 8) {
        Text("Run As")
          .font(.headline)
        Picker("Run As", selection: $model.mode) {
          ForEach(RunMode.allCases) { mode in
            Text(mode.title).tag(mode)
          }
        }
        .pickerStyle(.segmented)
        .labelsHidden()
      }

      VStack(alignment: .leading, spacing: 6) {
        Text("Networking")
          .font(.headline)
        Toggle("Host Bonjour", isOn: $model.hostBonjour)
        Text("Uses this Mac's mDNSResponder")
          .font(.caption)
          .foregroundStyle(.secondary)
      }

      VStack(alignment: .leading, spacing: 8) {
        Text("Actions")
          .font(.headline)
        Button("Import Leopard DVD…") { importLeopard() }
          .disabled(model.busy != nil)
        Button(model.isBuilt ? "Rebuild Engine" : "Build Engine") { Task { await model.build() } }
          .disabled(!model.hasCheckout || model.busy != nil)
        Button("Open System Root") {
          NSWorkspace.shared.open(URL(fileURLWithPath: model.sysrootPath))
        }
        .disabled(!model.sysrootReady)
      }

      if let busy = model.busy {
        HStack(spacing: 8) {
          ProgressView().controlSize(.small)
          Text(busy)
            .font(.callout)
            .foregroundStyle(.secondary)
        }
      }

      Spacer()
    }
    .padding(18)
    .frame(width: 260)
    .frame(maxHeight: .infinity, alignment: .top)
    .background(Color.bridgeSidebar)
  }

  private func importLeopard() {
    let types = ["iso", "dmg", "cdr", "toast", "img"].compactMap { UTType(filenameExtension: $0) } + [.diskImage]
    if let image = choosePath(directory: false, types: types,
                              message: "Choose your Mac OS X 10.5 Leopard install DVD image") {
      Task { await model.importSysroot(from: image) }
    }
  }
}

struct InspectorStatus: View {
  let title: String
  let detail: String
  let good: Bool

  var body: some View {
    HStack(spacing: 8) {
      Circle()
        .fill(good ? Color.green : Color.orange)
        .frame(width: 7, height: 7)
      Text(title)
        .foregroundStyle(.secondary)
      Spacer()
      Text(detail)
        .foregroundStyle(.primary)
    }
    .font(.callout)
  }
}

struct CompatibilityList: View {
  let assessment: TargetAssessment

  var body: some View {
    VStack(alignment: .leading, spacing: 2) {
      ForEach(assessment.items) { item in
        HStack(alignment: .firstTextBaseline, spacing: 10) {
          Image(systemName: item.state.symbol)
            .foregroundStyle(color(for: item.state))
            .frame(width: 17)
          Text(item.title)
            .frame(width: 150, alignment: .leading)
          Text(item.detail)
            .foregroundStyle(.secondary)
          Spacer()
        }
        .padding(.vertical, 3)
      }
      if !assessment.missingDependencies.isEmpty {
        VStack(alignment: .leading, spacing: 4) {
          Text("Missing libraries")
            .font(.callout.weight(.semibold))
          ForEach(Array(assessment.missingDependencies.prefix(8)), id: \.self) { dependency in
            Text(dependency)
              .font(.system(.caption, design: .monospaced))
              .foregroundStyle(.secondary)
              .textSelection(.enabled)
          }
          if assessment.missingDependencies.count > 8 {
            Text("and \(assessment.missingDependencies.count - 8) more")
              .font(.caption)
              .foregroundStyle(.secondary)
          }
        }
        .padding(.leading, 27)
        .padding(.top, 6)
      }
    }
  }

  private func color(for state: CompatibilityItem.State) -> Color {
    switch state {
    case .good: return .green
    case .warning: return .orange
    case .bad: return .red
    case .unknown: return .secondary
    }
  }
}

// MARK: - Application screens

struct ApplicationHeader: View {
  let title: String
  let subtitle: String
  let icon: NSImage

  var body: some View {
    HStack(spacing: 16) {
      Image(nsImage: icon)
        .resizable()
        .frame(width: 64, height: 64)
      VStack(alignment: .leading, spacing: 4) {
        Text(title)
          .font(.system(size: 28, weight: .semibold))
          .lineLimit(1)
          .minimumScaleFactor(0.75)
          .layoutPriority(1)
        Text(subtitle)
          .foregroundStyle(.secondary)
      }
      Spacer()
      ActionButtonBar()
    }
    .padding(.horizontal, 24)
    .padding(.vertical, 18)
    .background(Color(nsColor: .controlBackgroundColor))
  }
}

struct RunDetails: View {
  @EnvironmentObject var model: AppModel
  let chooseTitle: String

  var body: some View {
    ScrollView {
      VStack(alignment: .leading, spacing: 16) {
        if let assessment = model.assessment {
          SectionHeader(title: "Compatibility")
          CompatibilityList(assessment: assessment)
        }

        SectionHeader(title: "Program")
        HStack(spacing: 12) {
          if let target = model.target {
            Image(nsImage: NSWorkspace.shared.icon(forFile: target.path))
              .resizable()
              .frame(width: 38, height: 38)
            VStack(alignment: .leading, spacing: 2) {
              Text(target.deletingPathExtension().lastPathComponent)
                .font(.headline)
              Text(target.path)
                .font(.caption)
                .foregroundStyle(.secondary)
                .lineLimit(1)
                .truncationMode(.middle)
            }
          } else {
            Image(systemName: "square.dashed")
              .font(.system(size: 30))
              .foregroundStyle(.secondary)
            Text("Choose an app or drop one here")
              .foregroundStyle(.secondary)
          }
          Spacer()
          Button(chooseTitle) { chooseProgram() }
        }
        .padding(12)
        .background(Color(nsColor: .controlBackgroundColor))
        .clipShape(RoundedRectangle(cornerRadius: 8))
        .onDrop(of: [.fileURL], isTargeted: nil) { providers in
          guard let provider = providers.first else { return false }
          _ = provider.loadObject(ofClass: URL.self) { url, _ in
            if let url { DispatchQueue.main.async { model.selectApplication(url) } }
          }
          return true
        }

        if let note = modeNote {
          Text(note)
            .font(.callout)
            .foregroundStyle(.orange)
        }

        SectionHeader(title: "Output")
        LogView(log: model.runLog)
          .frame(minHeight: 190)
      }
      .padding(24)
    }
  }

  private func chooseProgram() {
    if let url = choosePath(directory: false, types: [.application, .unixExecutable, .item],
                            message: "Choose an old PowerPC or 32-bit Intel Mac app") {
      model.selectApplication(url)
    }
  }

  private var modeNote: String? {
    let archs = model.targetArchitectures
    guard model.target != nil else { return nil }
    if archs.isEmpty || archs == .modern { return "That does not look like a PowerPC or 32-bit Intel program." }
    if archs.contains(.classicPEF) {
      if model.mode == .intel { return "This program has no 32-bit Intel code." }
      return "PowerPC PEF/CFM support is experimental."
    }
    switch model.mode {
    case .auto:
      if !archs.contains(.powerpc) && archs.contains(.intel) && !model.keysInstalled {
        return "Intel-only windowed apps need the two SMC keys."
      }
      return nil
    case .powerpc:
      return archs.contains(.powerpc) ? nil : "This program has no PowerPC code."
    case .intel:
      if !archs.contains(.intel) { return "This program has no 32-bit Intel code." }
      return model.keysInstalled ? nil : "Intel windowed apps need the two SMC keys."
    }
  }
}

struct ApplicationView: View {
  @EnvironmentObject var model: AppModel

  var body: some View {
    HStack(spacing: 0) {
      VStack(spacing: 0) {
        ApplicationHeader(title: headerTitle,
                          subtitle: "Leopard-era PowerPC and 32-bit Intel programs",
                          icon: icon)
        Divider()
        if model.target != nil {
          RunDetails(chooseTitle: "Choose Another App…")
        } else {
          ApplicationEmptyState()
        }
      }
      Divider()
      InspectorPane()
    }
  }

  private var headerTitle: String {
    model.target?.deletingPathExtension().lastPathComponent ?? "Application"
  }

  private var icon: NSImage {
    if let target = model.target { return NSWorkspace.shared.icon(forFile: target.path) }
    return NSImage(systemSymbolName: "app", accessibilityDescription: nil) ?? NSImage()
  }
}

struct ApplicationEmptyState: View {
  @EnvironmentObject var model: AppModel

  var body: some View {
    VStack(spacing: 18) {
      Spacer()
      Image(systemName: "app.badge")
        .font(.system(size: 54, weight: .light))
        .foregroundStyle(.secondary)
      Text("Choose a Leopard-era Mac application")
        .font(.title2.weight(.semibold))
      Text("Use your own Mac OS X 10.5 Leopard install DVD image to supply the system files. PowerPCBridge runs programs without booting a virtual machine.")
        .multilineTextAlignment(.center)
        .foregroundStyle(.secondary)
        .frame(maxWidth: 480)
      HStack(spacing: 10) {
        Button("Import Leopard DVD…") { importLeopard() }
          .disabled(model.busy != nil)
        Button("Choose Application…") { chooseProgram() }
          .buttonStyle(.borderedProminent)
      }
      if model.busy != nil {
        LogView(log: model.installLog)
          .frame(maxWidth: 620, minHeight: 140)
      }
      Spacer()
    }
    .frame(maxWidth: .infinity, maxHeight: .infinity)
    .padding(32)
  }

  private func chooseProgram() {
    if let url = choosePath(directory: false, types: [.application, .unixExecutable, .item],
                            message: "Choose an old PowerPC or 32-bit Intel Mac app") {
      model.selectApplication(url)
    }
  }

  private func importLeopard() {
    let types = ["iso", "dmg", "cdr", "toast", "img"].compactMap { UTType(filenameExtension: $0) } + [.diskImage]
    if let image = choosePath(directory: false, types: types,
                              message: "Choose your Mac OS X 10.5 Leopard install DVD image") {
      Task { await model.importSysroot(from: image) }
    }
  }
}

// MARK: - Environment and engine

struct EnvironmentView: View {
  @EnvironmentObject var model: AppModel

  var body: some View {
    HStack(spacing: 0) {
      ScrollView {
        VStack(alignment: .leading, spacing: 16) {
          Text("Leopard System")
            .font(.system(size: 28, weight: .semibold))
          Text("The compatibility engine runs Apple's own Mac OS X 10.5 userland. Import it from your own install DVD image.")
            .foregroundStyle(.secondary)

          SectionHeader(title: "Status")
          StatusRow(title: "System root", detail: model.sysrootReady ? "ready" : "not imported", state: model.sysrootReady ? .good : .bad)
          StatusRow(title: "Location", detail: model.sysrootPath, state: .unknown)

          SectionHeader(title: "Import")
          HStack(spacing: 10) {
            Button(model.sysrootReady ? "Import Again from DVD Image…" : "Import from DVD Image…") {
              let types = ["iso", "dmg", "cdr", "toast", "img"].compactMap { UTType(filenameExtension: $0) } + [.diskImage]
              if let image = choosePath(directory: false, types: types,
                                        message: "Choose your Mac OS X 10.5 Leopard install DVD image") {
                Task { await model.importSysroot(from: image) }
              }
            }
            .buttonStyle(.borderedProminent)
            .disabled(!model.hasCheckout || model.busy != nil)
            Button("Choose System Root…") {
              if let url = choosePath(directory: true, message: "Choose a Leopard system root") {
                model.sysrootChoice = url.path
              }
            }
            if !model.sysrootChoice.isEmpty {
              Button("Use Default") { model.sysrootChoice = "" }
            }
          }

          SectionHeader(title: "Output")
          LogView(log: model.installLog)
            .frame(minHeight: 220)
        }
        .padding(28)
      }
      Divider()
      InspectorPane()
    }
    .onAppear { model.refresh() }
  }
}

struct EngineView: View {
  @EnvironmentObject var model: AppModel

  var body: some View {
    ScrollView {
      VStack(alignment: .leading, spacing: 16) {
        Text("Compatibility Engine")
            .font(.system(size: 28, weight: .semibold))
          Text("The engine translates PowerPC and 32-bit Intel instructions to ARM64 and answers Leopard userland kernel calls in ordinary macOS processes.")
            .foregroundStyle(.secondary)

          SectionHeader(title: "Status")
          if AppModel.usesBundledEngine {
            StatusRow(title: "Engine", detail: "bundled with PowerPCBridge", state: .good)
            StatusRow(title: "Location", detail: model.binaryPath, state: .unknown)
          } else {
            StatusRow(title: "Build tools",
                      detail: model.missingTools.isEmpty ? "available" : "missing: " + model.missingTools.joined(separator: ", "),
                      state: model.missingTools.isEmpty ? .good : .bad)
            StatusRow(title: "Source",
                      detail: model.hasCheckout ? "\(model.branch ?? "unknown") at \(short(model.head))" : "not downloaded",
                      state: model.hasCheckout ? .good : .bad)
            StatusRow(title: "Updates", detail: updateText, state: updateState)
            StatusRow(title: "Build", detail: buildText, state: buildState)
            StatusRow(title: "Location", detail: model.checkoutPath, state: .unknown)
          }

          if !AppModel.usesBundledEngine {
            SectionHeader(title: "Actions")
            HStack(spacing: 10) {
              if !model.hasCheckout {
                Button("Download and Build") { Task { await model.install() } }
                  .buttonStyle(.borderedProminent)
                  .disabled(!model.missingTools.isEmpty || model.busy != nil)
              } else {
                Button("Check for Updates") { Task { await model.checkForUpdates() } }
                  .disabled(model.busy != nil)
                Button("Update and Rebuild") { Task { await model.update() } }
                  .disabled((model.behind ?? 0) == 0 && model.buildIsCurrent || model.busy != nil)
                Button(model.isBuilt ? "Rebuild" : "Build") { Task { await model.build() } }
                  .buttonStyle(.borderedProminent)
                  .disabled(model.busy != nil)
              }
              Button("Choose Source…") {
                if let url = choosePath(directory: true, message: "Choose a PowerPCBridge source checkout") {
                  model.checkoutPath = url.path
                }
              }
            }

            SectionHeader(title: "Output")
            LogView(log: model.installLog)
              .frame(minHeight: 220)
          }
        }
        .padding(28)
    }
    .onAppear { model.refresh() }
  }

  private var updateText: String {
    guard model.hasCheckout else { return "not checked" }
    if model.checkFailed { return "GitHub unreachable" }
    guard let behind = model.behind else { return "not checked" }
    return behind == 0 ? "up to date" : "\(behind) new commit\(behind == 1 ? "" : "s")"
  }

  private var updateState: StatusRow.State {
    guard model.hasCheckout, !model.checkFailed, let behind = model.behind else { return model.checkFailed ? .warn : .unknown }
    return behind == 0 ? .good : .warn
  }

  private var buildText: String {
    guard model.isBuilt else { return "not built" }
    guard let built = model.builtCommit else {
      return model.buildIsCurrent ? "built" : "older than the source"
    }
    return model.buildIsCurrent ? "built from \(short(built))" : "built from \(short(built)); source is newer"
  }

  private var buildState: StatusRow.State {
    guard model.isBuilt else { return .bad }
    return model.buildIsCurrent ? .good : .warn
  }
}

// MARK: - Keys

struct KeysView: View {
  @EnvironmentObject var model: AppModel
  @State private var first = ""
  @State private var second = ""
  @State private var message: String?
  @State private var failed = false

  var body: some View {
    ScrollView {
      VStack(alignment: .leading, spacing: 16) {
        Text("Intel Keys")
            .font(.system(size: 28, weight: .semibold))
          Text("PowerPC programs do not need these keys. They are only for Leopard's encrypted Intel system programs.")
            .foregroundStyle(.secondary)

          SectionHeader(title: "Status")
          StatusRow(title: "Keys", detail: model.keysInstalled ? "saved" : "not set", state: model.keysInstalled ? .good : .warn)

          SectionHeader(title: "Enter Keys")
          SecureField("OSK0 (32 characters)", text: $first)
            .textFieldStyle(.roundedBorder)
            .onChange(of: first) { _, value in
              if value.count == 64 && second.isEmpty {
                second = String(value.suffix(32))
                first = String(value.prefix(32))
              }
            }
          SecureField("OSK1 (32 characters)", text: $second)
            .textFieldStyle(.roundedBorder)
          HStack {
            Text("\(first.count)/32 and \(second.count)/32")
              .font(.caption)
              .monospacedDigit()
              .foregroundStyle(.secondary)
            Spacer()
            if model.keysInstalled {
              Button("Remove Keys", role: .destructive) {
                do {
                  try model.removeKeys()
                  show("The keys file is in the Trash.", failed: false)
                } catch {
                  show(error.localizedDescription, failed: true)
                }
              }
            }
            Button("Save Keys") {
              do {
                try model.saveKeys(first, second)
                first = ""
                second = ""
                show("Saved.", failed: false)
              } catch {
                show(error.localizedDescription, failed: true)
              }
            }
            .keyboardShortcut(.defaultAction)
            .disabled(first.isEmpty || second.isEmpty)
          }
          if let message {
            Text(message)
              .font(.callout)
              .foregroundStyle(failed ? .red : .green)
          }
        }
        .padding(28)
        .frame(maxWidth: 760, alignment: .leading)
    }
    .onAppear { model.refresh() }
  }

  private func show(_ text: String, failed: Bool) {
    message = text
    self.failed = failed
  }
}

// MARK: - Output

struct OutputView: View {
  @EnvironmentObject var model: AppModel

  var body: some View {
    VStack(alignment: .leading, spacing: 16) {
      HStack {
        Text("Output")
          .font(.system(size: 28, weight: .semibold))
        Spacer()
        Button("Clear Run Output") { model.runLog.clear() }
        Button("Clear Setup Output") { model.installLog.clear() }
      }
      Text("Run")
        .font(.headline)
      LogView(log: model.runLog)
      Text("Setup")
        .font(.headline)
      LogView(log: model.installLog)
    }
    .padding(24)
  }
}
