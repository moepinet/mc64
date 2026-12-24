// main.swift – the C64 in a macOS window (app moepC64).
//
//   open build/moepC64.app
//   build/moepC64.app/Contents/MacOS/moepC64 [-r romdir] [-d disk.d64] [-p file.prg] [--selftest image.png]
//     [--filters prefix]   (with --selftest: also one picture per screen filter, 3x size)
//
// ROMs: the built-in ones or the user's own files, chosen in the menu "Machine".
// The files come from the last chosen folder, else roms/ in the project (next to
// build/), else roms/ in the current folder; they are never copied into the app.
// -r romdir takes the files there, "-r builtin" the built-in ROMs, for this run only.

import AppKit
import UniformTypeIdentifiers

struct Options {
    var romDir: String?
    var prg: String?
    var disk: String?
    var selftestPNG: String?
    var selftestText = "print \"hallo\",11*11"
    var selftestExpect = ["HALLO", " 121"]
    var filterShots: String?        // --filters prefix: one picture per screen filter

    init(_ args: [String]) {
        var i = 1
        func next() -> String? {
            i += 1
            return i < args.count ? args[i] : nil
        }
        while i < args.count {
            switch args[i] {
            case "-r": romDir = next()
            case "-p": prg = next()
            case "-d": disk = next()
            case "-t": if let t = next() { selftestText = t.replacingOccurrences(of: "\\n", with: "\r") }
            case "--expect": if let e = next() { selftestExpect = e.components(separatedBy: "|") }
            case "--selftest": selftestPNG = next()
            case "--filters": filterShots = next()
            default: break          // e.g. -NSDocumentRevisionsDebugMode from Xcode
            }
            i += 1
        }
    }
}

final class AppDelegate: NSObject, NSApplicationDelegate, NSWindowDelegate, NSMenuItemValidation {
    let options: Options
    let host: OpaquePointer = c64host_create()!
    var window: NSWindow!
    var view: C64View!
    var audio: EmulatorAudio!
    var joystick: JoystickInput!
    var mouse: MouseInput!

    init(options: Options) {
        self.options = options
    }

    func applicationDidFinishLaunching(_ notification: Notification) {
        let dir = AppDelegate.supportDir
        LegacyNames.migrate(dir.appendingPathComponent("Spielstände"), to: dir.appendingPathComponent("Saves"))
        LegacyNames.migrate(dir.appendingPathComponent("Schnellspeicher.c64snap"),
                            to: dir.appendingPathComponent("Quicksave.c64snap"))
        buildMenu()
        loadROMs()
        // the self-test always uses the fast drive: typed text would get lost during a real load
        if options.selftestPNG == nil && UserDefaults.standard.bool(forKey: "trueDrive")
            && c64host_set_true_drive(host, 1) == 0 {
            driveItem.state = .on
        }
        let size = NSSize(width: C64View.width * 2, height: C64View.height * 2)
        view = C64View(frame: NSRect(origin: .zero, size: size), host: host)
        view.onOpenFile = { [weak self] url in self?.openFile(url) }
        joystick = JoystickInput(host: host)
        view.joystick = joystick
        mouse = MouseInput(host: host)
        view.mouse = mouse
        mouseItems.forEach { $0.state = $0.tag == mouse.port.rawValue ? .on : .off }
        window = NSWindow(contentRect: view.frame,
                          styleMask: [.titled, .closable, .miniaturizable, .resizable],
                          backing: .buffered, defer: false)
        window.isReleasedWhenClosed = false     // the timer below still uses it while the app ends
        window.title = appName
        window.contentView = view
        window.contentAspectRatio = size
        window.contentMinSize = NSSize(width: C64View.width, height: C64View.height)
        window.collectionBehavior = [.fullScreenPrimary]
        window.delegate = self
        window.center()
        window.makeFirstResponder(view)

        audio = EmulatorAudio(host: host)
        audio.start()

        if let disk = options.disk { openFile(URL(fileURLWithPath: disk), autostart: false) }
        if let prg = options.prg { openFile(URL(fileURLWithPath: prg)) }
        diskTimer = Timer.scheduledTimer(withTimeInterval: 0.5, repeats: true) { [weak self] _ in
            self?.writeBackDisk()
        }
        titleTimer = Timer.scheduledTimer(withTimeInterval: 0.1, repeats: true) { [weak self] _ in
            self?.updateTitle()
        }
        launched = true
        pendingFiles.forEach { openFile($0) }
        pendingFiles = []
        if let png = options.selftestPNG {
            window.orderFrontRegardless()       // don't steal focus
            Selftest(app: self, png: png, text: options.selftestText,
                     expect: options.selftestExpect).start()
        } else {
            window.makeKeyAndOrderFront(nil)
            NSApp.activate()
        }
    }

    func applicationShouldTerminateAfterLastWindowClosed(_ sender: NSApplication) -> Bool { true }
    func applicationSupportsSecureRestorableState(_ app: NSApplication) -> Bool { true }

    func applicationWillTerminate(_ notification: Notification) {
        writeBackDisk()
        audio?.stop()
    }

    func windowDidResignKey(_ notification: Notification) {
        view?.releaseAll()
    }

    // ---------- ROMs ----------

    /// The user's ROM files in a folder; the running C64 goes on
    private func findROMs(in dir: String) -> Bool {
        var err = [CChar](repeating: 0, count: 512)
        let ok = c64host_find_roms(host, dir, &err, err.count) == 0
        if ok { romDirUsed = dir } else { romError = String(cString: err) }
        return ok
    }

    private func loadROMs() {
        var dirs: [String] = []
        if let d = options.romDir, d != "builtin" { dirs.append(d) }
        if let d = UserDefaults.standard.string(forKey: "romDir") { dirs.append(d) }
        let besideApp = Bundle.main.bundleURL.deletingLastPathComponent()
        dirs.append(besideApp.appendingPathComponent("roms").path)
        dirs.append(besideApp.deletingLastPathComponent().appendingPathComponent("roms").path)
        dirs.append(FileManager.default.currentDirectoryPath + "/roms")

        let found = dirs.first(where: findROMs(in:))
        _ = dirs.first { c64host_load_drive_rom(host, $0) == 0 }        // optional: ROM of the 1541
        let set: RomSet
        if let d = options.romDir {
            set = d == "builtin" ? .builtin : .files
            if d != "builtin" && d != found {
                print("ROMs: \(romError)")
                exit(2)
            }
        } else {
            set = RomSet.saved ?? (found == nil ? .builtin : .files)
            RomSet.saved = set
        }
        if c64host_use_roms(host, Int32(set.rawValue)) != 0 {
            c64host_use_roms(host, Int32(C64HOST_ROMS_BUILTIN))         // the files are gone
        }
    }

    /// Other ROMs: the C64 is switched off and on, a running game starts again
    @objc func chooseRomSet(_ sender: NSMenuItem) {
        guard let set = RomSet(rawValue: sender.tag), sender.state != .on else { return }
        if set == .files && !hasRomFiles { return chooseRomFolder(sender) }
        useROMs(set)
    }

    @objc func chooseRomFolder(_ sender: Any?) {
        let panel = NSOpenPanel()
        panel.canChooseDirectories = true
        panel.canChooseFiles = false
        panel.prompt = "Use ROMs"
        panel.message = "Folder with your own ROM files: BASIC, KERNAL and character set, or the 1541's ROM"
        guard panel.runModal() == .OK, let url = panel.url else { return }
        let drive = c64host_load_drive_rom(host, url.path) == 0
        let complete = findROMs(in: url.path)
        if drive || complete { UserDefaults.standard.set(url.path, forKey: "romDir") }
        if complete {
            useROMs(.files)
        } else if drive {
            showMessage("1541 ROM Found", "“Real 1541 floppy” uses it when the C64 runs with your own ROM files. "
                        + "With the built-in ROMs the drive has a built-in one, too.")
        } else {
            showMessage("ROMs Incomplete", romError)
        }
    }

    private func useROMs(_ set: RomSet) {
        if inGame {
            let alert = NSAlert()
            alert.messageText = "Switch to the Other ROMs?"
            alert.informativeText = "The C64 is switched off and on"
                + (started == nil ? "." : " and the game starts again.")
                + " Save your game first if you want to keep it."
            alert.addButton(withTitle: "Switch")
            alert.addButton(withTitle: "Cancel")
            guard alert.runModal() == .alertFirstButtonReturn else { return }
        }
        RomSet.saved = set
        let url = started, standard = VideoStandard(rawValue: Int(c64host_ntsc(host)))
        reset(nil)
        c64host_use_roms(host, Int32(set.rawValue))
        if let url, FileManager.default.isReadableFile(atPath: url.path) { openFile(url, video: standard) }
    }

    /// Check marks for the ROMs: a save game may have brought the other ones
    func validateMenuItem(_ item: NSMenuItem) -> Bool {
        if item.action == #selector(chooseRomSet(_:)) {
            item.state = item.tag == Int(c64host_roms(host)) ? .on : .off
        }
        return true
    }

    @objc func about(_ sender: Any?) {
        let text = [Licenses.builtinROMs, "moepC64 – MIT License", Licenses.app, "BASIC – MIT License",
                    Licenses.basic, Licenses.mit].joined(separator: "\n\n")
        NSApp.orderFrontStandardAboutPanel(options: [.credits: NSAttributedString(string: text, attributes: [
            .font: NSFont.systemFont(ofSize: NSFont.smallSystemFontSize), .foregroundColor: NSColor.labelColor])])
    }

    // ---------- Files: programs, disks, snapshots ----------

    private var diskURL: URL?
    private var launched = false
    private var pendingFiles: [URL] = []
    private var tapeURL: URL?
    private var diskTimer: Timer?
    private var titleTimer: Timer?
    private var portItems: [NSMenuItem] = []
    private var mouseItems: [NSMenuItem] = []
    private var keymapItems: [NSMenuItem] = []
    private var keysDialog: JoystickKeysDialog?
    private var sidItems: [NSMenuItem] = []
    private var driveItem: NSMenuItem!
    private var videoItems: [NSMenuItem] = []
    private var started: URL?           // program, disk or tape that was started
    fileprivate var inGame = false
    private var romDirUsed: String?     // folder of the user's ROM files, if there are any
    private var romError = ""
    fileprivate var hasRomFiles: Bool { romDirUsed != nil }
    private var filterItems: [NSMenuItem] = []
    private var tune: SidTune?

    private func openSid(_ url: URL) {
        guard let data = readFile(url), var t = SidTune(data: data) else {
            showMessage("\(url.lastPathComponent) is not a playable SID file", "")
            return
        }
        t.song = t.info.start_song > 0 ? Int(t.info.start_song) : 1
        t.play(on: host)
        tune = t
        started = nil
        inGame = false
        window?.title = "\(appName) – \(t.title)"
        NSDocumentController.shared.noteNewRecentDocumentURL(url)
    }

    private func switchSong(_ delta: Int) {
        guard var t = tune else {
            note("Open a .sid file first")
            return
        }
        t.song = (t.song - 1 + delta + t.songs) % t.songs + 1
        t.play(on: host)
        tune = t
        window?.title = "\(appName) – \(t.title)"
    }

    @objc func nextSong(_ sender: Any?) { switchSong(1) }
    @objc func previousSong(_ sender: Any?) { switchSong(-1) }

    private func readFile(_ url: URL) -> Data? {
        do {
            return try Data(contentsOf: url)
        } catch {
            showMessage("Can't read \(url.lastPathComponent)", error.localizedDescription)
            return nil
        }
    }

    /// load and start a .prg, insert a .d64 or .t64 (with autostart) or load a snapshot
    func openFile(_ url: URL, autostart: Bool = true, video: VideoStandard? = nil) {
        if autostart, ["prg", "d64", "t64"].contains(url.pathExtension.lowercased()) {
            tune = nil                                  // c64host switches off and on for it
            let standard = video ?? VideoStandard.of(game: VideoStandard.game(url))
            c64host_set_ntsc(host, Int32(standard.rawValue))
            started = url
            inGame = true
        }
        defer { updateVideoItems() }
        switch url.pathExtension.lowercased() {
        case "prg": openProgram(url)
        case "d64": insertDisk(url, autostart: autostart)
        case "t64": insertTape(url, autostart: autostart)
        case "c64snap": loadSnapshot(from: url)
        case "sid": openSid(url)
        default:
            showMessage("Unknown File", "The C64 opens .prg, .d64, .t64, .sid and save games (.c64snap).")
        }
    }

    private func openProgram(_ url: URL) {
        guard let data = readFile(url) else { return }
        let rc = data.withUnsafeBytes { raw in
            c64host_load_prg(host, raw.bindMemory(to: UInt8.self).baseAddress, raw.count, 1)
        }
        guard rc == 0 else {
            showMessage("Can't load \(url.lastPathComponent)", "The file is empty or too short.")
            return
        }
        window?.title = "\(appName) – \(url.lastPathComponent)"
        NSDocumentController.shared.noteNewRecentDocumentURL(url)
    }

    private func insertDisk(_ url: URL, autostart: Bool) {
        guard let data = readFile(url) else { return }
        writeBackDisk()
        let rc = data.withUnsafeBytes { raw in
            c64host_insert_disk(host, raw.bindMemory(to: UInt8.self).baseAddress, raw.count,
                                autostart ? 1 : 0)
        }
        guard rc == 0 else {
            showMessage("\(url.lastPathComponent) is not a .d64 image",
                        "Expected are 174,848 bytes (35 tracks) or 196,608 bytes (40 tracks).")
            return
        }
        diskURL = url
        updateTitle(url.lastPathComponent)
        NSDocumentController.shared.noteNewRecentDocumentURL(url)
    }

    /// Tape (.t64) into the datasette; LOAD on device 1 finds its programs
    private func insertTape(_ url: URL, autostart: Bool) {
        guard let data = readFile(url) else { return }
        let rc = data.withUnsafeBytes { raw in
            c64host_insert_tape(host, raw.bindMemory(to: UInt8.self).baseAddress, raw.count,
                                autostart ? 1 : 0)
        }
        guard rc == 0 else {
            showMessage("\(url.lastPathComponent) is not a .t64 tape",
                        "The file has no T64 header or contains no program.")
            return
        }
        tapeURL = url
        window?.title = "\(appName) – \(url.lastPathComponent)"
        NSDocumentController.shared.noteNewRecentDocumentURL(url)
    }

    private func updateTitle(_ file: String) {
        var buf = [CChar](repeating: 0, count: 20)
        let disk = c64host_disk_name(host, &buf, buf.count) != 0 ? String(cString: buf) : ""
        window?.title = disk.isEmpty ? "\(appName) – \(file)" : "\(appName) – \(file) („\(disk)“)"
    }

    /// After SAVE: write the image back to its file, report errors
    func writeBackDisk() {
        switch c64host_disk_event(host) {
        case -1: showMessage("Disk Full", "The program was not saved.")
        case -2: showMessage("Invalid File Name", "The name must not be empty or contain * ? :")
        default: break
        }
        var len = 0
        guard let p = c64host_take_dirty_disk(host, &len) else { return }
        let data = Data(bytes: p, count: len)
        free(p)
        guard let url = diskURL else { return }
        do {
            try data.write(to: url, options: .atomic)
        } catch {
            showMessage("Can't write \(url.lastPathComponent)", error.localizedDescription)
        }
    }

    /// Files from the Finder or "open -a" can arrive before the launch is
    /// finished (ROMs, window): then they wait until it is
    func application(_ sender: NSApplication, openFile filename: String) -> Bool {
        let url = URL(fileURLWithPath: filename)
        if launched { openFile(url) } else { pendingFiles.append(url) }
        return true
    }

    private func showMessage(_ title: String, _ text: String) {
        let alert = NSAlert()
        alert.messageText = title
        alert.informativeText = text
        alert.runModal()
    }

    /// short message below the window title
    private func note(_ text: String) {
        window?.subtitle = text
        DispatchQueue.main.asyncAfter(deadline: .now() + 2) { [weak self] in
            if self?.window?.subtitle == text { self?.window?.subtitle = "" }
        }
    }

    @objc func openDocument(_ sender: Any?) {
        let panel = NSOpenPanel()
        panel.message = "Open and start a program (.prg), disk (.d64), tape (.t64) or save game"
        if panel.runModal() == .OK, let url = panel.url { openFile(url) }
    }

    @objc func insertDiskMenu(_ sender: Any?) {
        let panel = NSOpenPanel()
        panel.message = "Insert a disk (.d64) without starting it"
        if panel.runModal() == .OK, let url = panel.url { insertDisk(url, autostart: false) }
    }

    @objc func newDisk(_ sender: Any?) {
        let panel = NSSavePanel()
        panel.nameFieldStringValue = "New Disk.d64"
        panel.message = "New blank disk (SAVE \"NAME\",8 saves onto it)"
        guard panel.runModal() == .OK, let url = panel.url else { return }
        writeBackDisk()
        let name = url.deletingPathExtension().lastPathComponent.uppercased()
            .filter { $0.isASCII && ($0.isLetter || $0.isNumber || " -.".contains($0)) }
        c64host_new_disk(host, String(name.prefix(16)))
        diskURL = url
        writeBackDisk()                 // create the empty disk as a file right away
        updateTitle(url.lastPathComponent)
    }

    @objc func ejectDisk(_ sender: Any?) {
        writeBackDisk()
        c64host_eject_disk(host)
        diskURL = nil
        window?.title = appName
    }

    private static let supportDir = FileManager.default.urls(for: .applicationSupportDirectory,
                                                              in: .userDomainMask)[0]
        .appendingPathComponent(appName)

    private var quickSaveURL: URL {
        try? FileManager.default.createDirectory(at: AppDelegate.supportDir, withIntermediateDirectories: true)
        return AppDelegate.supportDir.appendingPathComponent("Quicksave.c64snap")
    }

    /// Save games: ~/Library/Application Support/moepC64/Saves
    private var saveDir: URL {
        let dir = AppDelegate.supportDir.appendingPathComponent("Saves", isDirectory: true)
        try? FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
        return dir
    }

    private static let snapshotType = UTType(filenameExtension: "c64snap") ?? .data

    private func saveSnapshot(to url: URL, picture: Bool) -> Bool {
        do {
            try SaveGames.save(host: host, to: url, picture: picture)
            return true
        } catch {
            showMessage("Can't Save the Game", error.localizedDescription)
            return false
        }
    }

    /// Check before loading: refuse unloadable snapshots, insert a missing
    /// disk or tape if found (folder of the current one, recent files), ask
    /// before loading despite warnings
    private func loadSnapshot(from url: URL) {
        guard let data = readFile(url) else { return }
        var check = SnapshotCheck(host: host, data: data)
        if let r = check.refusal {
            showMessage(r.title, r.text)
            return
        }
        if check.diskMissing {
            var candidates = NSDocumentController.shared.recentDocumentURLs
            for dir in [diskURL?.deletingLastPathComponent(), url.deletingLastPathComponent()].compactMap({ $0 }) {
                candidates += (try? FileManager.default.contentsOfDirectory(
                    at: dir, includingPropertiesForKeys: nil)) ?? []
            }
            if let disk = check.findDisk(in: candidates) {
                insertDisk(disk, autostart: false)
                check = SnapshotCheck(host: host, data: data)
            }
        }
        if check.tapeMissing {
            var candidates = NSDocumentController.shared.recentDocumentURLs
            for dir in [tapeURL?.deletingLastPathComponent(), url.deletingLastPathComponent()].compactMap({ $0 }) {
                candidates += (try? FileManager.default.contentsOfDirectory(
                    at: dir, includingPropertiesForKeys: nil)) ?? []
            }
            if let tape = check.findTape(in: candidates) {
                insertTape(tape, autostart: false)
                check = SnapshotCheck(host: host, data: data)
            }
        }
        if !check.warnings.isEmpty {
            let alert = NSAlert()
            alert.messageText = "Load the Save Game Anyway?"
            alert.informativeText = check.warnings.joined(separator: "\n\n")
            alert.addButton(withTitle: "Load Anyway")
            alert.addButton(withTitle: "Cancel")
            guard alert.runModal() == .alertFirstButtonReturn else { return }
        }
        let rc = data.withUnsafeBytes { raw in
            c64host_snapshot_load(host, raw.bindMemory(to: UInt8.self).baseAddress, raw.count)
        }
        if rc == 0 {
            // the choice of PAL or NTSC then counts for its disk
            started = nil
            inGame = true
            updateVideoItems()
            note(check.note.map { "Save game loaded (\($0))" } ?? "Save game loaded")
        } else {
            showMessage("Save Game Doesn't Fit", "It comes from a different version of the emulator.")
        }
    }

    @objc func quickSave(_ sender: Any?) {
        if saveSnapshot(to: quickSaveURL, picture: false) { note("Quick saved") }
    }

    @objc func quickLoad(_ sender: Any?) {
        guard FileManager.default.fileExists(atPath: quickSaveURL.path) else {
            showMessage("Nothing quick saved yet", "Save with ⌘S, load with ⌘L.")
            return
        }
        loadSnapshot(from: quickSaveURL)
    }

    /// Suggested name: song, disk file or program from the window title, with date and time
    private var saveName: String {
        let title = window?.title ?? "", prefix = "\(appName) – "
        let file = title.hasPrefix(prefix) ? String(title.dropFirst(prefix.count)) : ""
        return SaveGames.suggestedName(for: tune?.title ?? SaveGames.gameName(title: file))
    }

    @objc func saveGame(_ sender: Any?) {
        let panel = NSSavePanel()
        panel.directoryURL = saveDir
        panel.nameFieldStringValue = SaveGames.fileName(saveName) + ".c64snap"
        panel.allowedContentTypes = [AppDelegate.snapshotType]
        panel.message = "Save game (the whole machine, with a picture of the screen)"
        if panel.runModal() == .OK, let url = panel.url, saveSnapshot(to: url, picture: true) {
            note("Saved: \(url.deletingPathExtension().lastPathComponent)")
        }
    }

    @objc func loadGame(_ sender: Any?) {
        let panel = NSOpenPanel()
        panel.directoryURL = saveDir
        panel.allowedContentTypes = [AppDelegate.snapshotType]
        panel.message = "Load Saved Game"
        if panel.runModal() == .OK, let url = panel.url { loadSnapshot(from: url) }
    }

    // ---------- Joystick ----------

    @objc func mousePort(_ sender: NSMenuItem) {
        guard let port = MousePort(rawValue: sender.tag) else { return }
        view.releaseMouse()
        mouse.port = port
        mouseItems.forEach { $0.state = $0 === sender ? .on : .off }
        if port != .auto { note("Click into the picture to use the mouse") }
    }

    @objc func joystickPort(_ sender: NSMenuItem) {
        joystick.port = Int32(sender.tag)
        portItems.forEach { $0.state = $0.tag == sender.tag ? .on : .off }
    }

    @objc func toggleKeyJoystick(_ sender: NSMenuItem) {
        view.releaseAll()
        joystick.keyboardEnabled.toggle()
        sender.state = joystick.keyboardEnabled ? .on : .off
        note(joystick.keyboardEnabled ? "Joystick: \(view.joyKeys.title)" : "Keys back to the C64")
    }

    /// Keymap for the joystick: one of the presets (tag 0-2) or an own one (tag 3)
    @objc func chooseKeymap(_ sender: NSMenuItem) {
        if sender.tag < JoystickKeymap.presets.count {
            setKeymap(JoystickKeymap.presets[sender.tag])
            return
        }
        view.releaseAll()
        keysDialog = JoystickKeysDialog { [weak self] map in
            if let map { self?.setKeymap(map) }
            self?.keysDialog = nil
        }
        keysDialog?.show(over: window)
    }

    private func setKeymap(_ map: JoystickKeymap) {
        view.releaseAll()
        view.joyKeys = map
        map.save()
        updateKeymapItems()
        note("Joystick keys: \(map.title)")
    }

    private func updateKeymapItems() {
        let current = view?.joyKeys ?? JoystickKeymap.load()
        for item in keymapItems {
            let custom = item.tag >= JoystickKeymap.presets.count
            item.state = (custom ? current.preset == "custom"
                                 : JoystickKeymap.presets[item.tag].preset == current.preset) ? .on : .off
            if custom { item.title = current.preset == "custom" ? current.title + " …" : "Set Custom Keys …" }
        }
    }

    // ---------- SID chip ----------

    @objc func sidModel(_ sender: NSMenuItem) {
        c64host_sid_model(host, Int32(sender.tag))
        UserDefaults.standard.set(sender.tag, forKey: "sidModel")
        sidItems.forEach { $0.state = $0.tag == sender.tag ? .on : .off }
    }

    // ---------- European or American C64 ----------

    /// Remembered for each game; the running one starts again on the other C64
    @objc func videoStandard(_ sender: NSMenuItem) {
        guard let standard = VideoStandard(rawValue: sender.tag),
              standard.rawValue != Int(c64host_ntsc(host)) else { return }
        if inGame {
            let alert = NSAlert()
            alert.messageText = "Switch to \(standard.title)?"
            alert.informativeText = "The C64 is switched off and on"
                + (started == nil ? "." : " and the game starts again.")
                + " Save your game first if you want to keep it. A saved game keeps its own setting."
            alert.addButton(withTitle: "Switch")
            alert.addButton(withTitle: "Cancel")
            guard alert.runModal() == .alertFirstButtonReturn else { return }
        }
        if let url = started {
            VideoStandard.remember(standard, for: VideoStandard.game(url))
            openFile(url, video: standard)
        } else {
            if inGame, let disk = diskURL { VideoStandard.remember(standard, for: VideoStandard.game(disk)) }
            reset(nil)
            c64host_set_ntsc(host, Int32(standard.rawValue))
            updateVideoItems()
        }
    }

    private func updateVideoItems() {
        let now = Int(c64host_ntsc(host))
        videoItems.forEach { $0.state = $0.tag == now ? .on : .off }
    }

    // ---------- Real 1541 ----------

    @objc func toggleTrueDrive(_ sender: NSMenuItem) {
        let on = sender.state != .on
        guard c64host_set_true_drive(host, on ? 1 : 0) == 0 else { return NSSound.beep() }
        sender.state = on ? .on : .off
        UserDefaults.standard.set(on, forKey: "trueDrive")
        updateTitle()
    }

    /// Window title: the real 1541 with its LED. It may have taken over by itself because
    /// a program needs it; that lasts until the next restart and is not saved
    func updateTitle() {
        guard let window = window else { return }
        let st = c64host_drive_status(host)
        var title = appName
        if c64host_true_drive(host) != 0 {
            title += " – 1541" + ((st & 1) != 0 ? " ●" : "")
        }
        view.checkMouse()
        if view.mouseCaught { title += " – Mouse (press ⌘ to release)" }
        if window.title != title { window.title = title }
        driveItem?.state = c64host_true_drive(host) != 0 ? .on : .off
    }

    // ---------- Screen filter ----------

    @objc func screenFilter(_ sender: NSMenuItem) {
        guard let f = ScreenFilter(rawValue: sender.tag) else { return }
        ScreenFilter.saved = f
        view.filter = f
        filterItems.forEach { $0.state = $0.tag == sender.tag ? .on : .off }
    }

    @objc func toggleMixDither(_ sender: NSMenuItem) {
        view.mixDither.toggle()
        MixDither.saved = view.mixDither
        sender.state = view.mixDither ? .on : .off
    }

    // ---------- C64 menu ----------

    @objc func restore(_ sender: Any?) {
        c64host_restore(host, 1)
        c64host_restore(host, 0)
    }

    // RUN/STOP must be held for at least one keyboard scan
    // before RESTORE arrives.
    @objc func stopRestore(_ sender: Any?) {
        let id: Int32 = 2000
        c64host_key(host, id, Int32(C64K_RUNSTOP), 1)
        DispatchQueue.main.asyncAfter(deadline: .now() + 0.06) { [self] in
            restore(nil)
            DispatchQueue.main.asyncAfter(deadline: .now() + 0.06) { [self] in
                c64host_key(host, id, 0, 0)
            }
        }
    }

    @objc func reset(_ sender: Any?) {
        tune = nil
        started = nil
        inGame = false
        c64host_reset(host)
        if let url = diskURL { updateTitle(url.lastPathComponent) } else { window?.title = appName }
    }

    // ---------- Menu bar ----------

    private func buildMenu() {
        let bar = NSMenu()
        func submenu(_ title: String, _ items: [NSMenuItem]) {
            let menu = NSMenu(title: title)
            items.forEach { menu.addItem($0) }
            let item = NSMenuItem()
            item.submenu = menu
            bar.addItem(item)
        }
        func item(_ title: String, _ action: Selector?, _ key: String,
                  _ mods: NSEvent.ModifierFlags = .command, tag: Int = 0) -> NSMenuItem {
            let i = NSMenuItem(title: title, action: action, keyEquivalent: key)
            i.keyEquivalentModifierMask = mods
            i.tag = tag
            return i
        }
        submenu(appName, [
            item("About \(appName)", #selector(about(_:)), ""),
            .separator(),
            item("Hide \(appName)", #selector(NSApplication.hide(_:)), "h"),
            item("Quit \(appName)", #selector(NSApplication.terminate(_:)), "q"),
        ])
        submenu("File", [
            item("Open and Start …", #selector(openDocument(_:)), "o"),
            item("Insert Disk …", #selector(insertDiskMenu(_:)), "d"),
            item("New Blank Disk …", #selector(newDisk(_:)), "n"),
            item("Eject Disk", #selector(ejectDisk(_:)), "e"),
            .separator(),
            item("Next Tune (.sid)", #selector(nextSong(_:)), "]"),
            item("Previous Tune (.sid)", #selector(previousSong(_:)), "["),
            .separator(),
            item("Save Game …", #selector(saveGame(_:)), "s", [.command, .shift]),
            item("Load Saved Game …", #selector(loadGame(_:)), "l", [.command, .shift]),
            item("Quick Save", #selector(quickSave(_:)), "s"),
            item("Quick Load", #selector(quickLoad(_:)), "l"),
            .separator(),
            item("Close Window", #selector(NSWindow.performClose(_:)), "w"),
        ])
        submenu("Edit", [
            item("Paste (Typed)", #selector(C64View.paste(_:)), "v"),
        ])
        let model = UserDefaults.standard.integer(forKey: "sidModel") == Int(SID_8580) ? SID_8580 : SID_6581
        c64host_sid_model(host, Int32(model))
        sidItems = [item("SID 6581 (Old C64)", #selector(sidModel(_:)), "", tag: Int(SID_6581)),
                    item("SID 8580 (C64C)", #selector(sidModel(_:)), "", tag: Int(SID_8580))]
        sidItems.forEach { $0.state = $0.tag == model ? .on : .off }
        videoItems = VideoStandard.allCases.map { item($0.title, #selector(videoStandard(_:)), "", tag: $0.rawValue) }
        updateVideoItems()
        driveItem = item("Real 1541 floppy (original speed)", #selector(toggleTrueDrive(_:)), "")
        let romItems = RomSet.allCases.map { item($0.title, #selector(chooseRomSet(_:)), "", tag: $0.rawValue) }
            + [item("Choose ROM Folder …", #selector(chooseRomFolder(_:)), "")]
        var machine: [NSMenuItem] = [
            item("RESTORE", #selector(restore(_:)), "r"),
            item("RUN/STOP + RESTORE", #selector(stopRestore(_:)), "."),
            .separator(),
            item("Reset", #selector(reset(_:)), "r", [.command, .shift]),
        ]
        for group in [videoItems, sidItems, romItems, [driveItem!]] {
            machine.append(.separator())
            machine += group
        }
        submenu("Machine", machine)
        portItems = [item("Port 1", #selector(joystickPort(_:)), "1", tag: 1),
                     item("Port 2", #selector(joystickPort(_:)), "2", tag: 2)]
        portItems[1].state = .on
        keymapItems = JoystickKeymap.presets.enumerated().map { n, map in
            item("Keys: \(map.title)", #selector(chooseKeymap(_:)), "", tag: n)
        } + [item("Set Custom Keys …", #selector(chooseKeymap(_:)), "", tag: JoystickKeymap.presets.count)]
        updateKeymapItems()
        mouseItems = MousePort.allCases.map { item($0 == .auto ? "Mouse: \($0.title)" : $0.title, #selector(mousePort(_:)), "", tag: $0.rawValue) }
        submenu("Joystick & Mouse", portItems + [
            .separator(),
            item("Keyboard as Joystick", #selector(toggleKeyJoystick(_:)), "j"),
        ] + keymapItems + [.separator()] + mouseItems)
        filterItems = ScreenFilter.allCases.map {
            item("Screen Filter: \($0.title)", #selector(screenFilter(_:)), "", tag: $0.rawValue)
        }
        filterItems.forEach { $0.state = $0.tag == ScreenFilter.saved.rawValue ? .on : .off }
        let mixItem = item(MixDither.title, #selector(toggleMixDither(_:)), "")
        mixItem.state = MixDither.saved ? .on : .off
        submenu("Window", [
            item("Minimize", #selector(NSWindow.performMiniaturize(_:)), "m"),
            item("Full Screen", #selector(NSWindow.toggleFullScreen(_:)), "f", [.command, .control]),
            .separator(),
        ] + filterItems + [.separator(), mixItem])
        NSApp.mainMenu = bar
    }
}

// Self-test: waits for READY., types via real key events,
// saves a screenshot of the view and checks the screen text.
final class Selftest {
    let app: AppDelegate
    let png: String
    let text: String
    let expect: [String]
    let started = Date()

    init(app: AppDelegate, png: String, text: String, expect: [String]) {
        self.app = app
        self.png = png
        self.text = text
        self.expect = expect
    }

    // US key codes so that press and release match
    private static let codes: [Character: UInt16] = [
        "a": 0, "s": 1, "d": 2, "f": 3, "h": 4, "g": 5, "z": 6, "x": 7, "c": 8, "v": 9,
        "b": 11, "q": 12, "w": 13, "e": 14, "r": 15, "y": 16, "t": 17, "1": 18, "2": 19,
        "3": 20, "4": 21, "6": 22, "5": 23, "=": 24, "9": 25, "7": 26, "-": 27, "8": 28,
        "0": 29, "o": 31, "u": 32, "i": 34, "p": 35, "l": 37, "j": 38, "\"": 39, "k": 40,
        ";": 41, ",": 43, "/": 44, "n": 45, "m": 46, ".": 47, " ": 49, "+": 24, "*": 28,
        ":": 41, "\r": 36, "$": 21,
    ]

    private var joyOK = true, romsOK = true, romsChecked = false

    func start() {
        Timer.scheduledTimer(withTimeInterval: 0.1, repeats: true) { [self] t in
            if c64host_ready(app.host) != 0 {
                t.invalidate()
                if !romsChecked {               // switches the C64 off and on: wait once more
                    romsChecked = true
                    joyOK = joystickKeyCheck()
                    romsOK = romMenuCheck()
                    return start()
                }
                type()
            } else if Date().timeIntervalSince(started) > 15 {
                t.invalidate()
                finish(ok: false, reason: "no READY. after 15 s")
            }
        }
    }

    // Type fast: 10 ms down, one key every 40 ms. The minimum duration in
    // c64host makes sure the C64 sees every key. Each event schedules the
    // next one: timers planned all at once may fire out of order when the
    // main thread is busy for a moment (RETURN before ",8").
    private func type() {
        var steps: [(type: NSEvent.EventType, chars: String, code: UInt16, delay: Double)] = []
        for ch in text + "\r" {
            let code = Selftest.codes[Character(ch.lowercased())] ?? 0
            steps.append((.keyDown, String(ch), code, 0.03))
            steps.append((.keyUp, String(ch), code, 0.01))
        }
        step(steps[...])
    }

    private func step(_ steps: ArraySlice<(type: NSEvent.EventType, chars: String, code: UInt16, delay: Double)>) {
        guard let s = steps.first else {
            DispatchQueue.main.asyncAfter(deadline: .now() + 2.0) { [self] in check() }
            return
        }
        DispatchQueue.main.asyncAfter(deadline: .now() + s.delay) { [self] in
            send(s.type, s.chars, s.code)
            step(steps.dropFirst())
        }
    }

    /// The menu switches the ROMs and shows the ones in use; the C64 then starts again
    private func romMenuCheck() -> Bool {
        let saved = RomSet.saved
        defer { RomSet.saved = saved }
        if app.inGame { return true }           // would ask first
        let menus = NSApp.mainMenu?.items.compactMap(\.submenu) ?? []
        func inUse() -> Int { Int(c64host_roms(app.host)) }
        func choose(_ set: RomSet) -> Bool {
            guard let menu = menus.first(where: { $0.items.contains { $0.title == set.title } }) else { return false }
            menu.update()
            menu.performActionForItem(at: menu.indexOfItem(withTitle: set.title))
            menu.update()
            let marks = RomSet.allCases.filter { menu.item(withTitle: $0.title)?.state == .on }
            return inUse() == set.rawValue && RomSet.saved == set && marks == [set]
        }
        let first = RomSet(rawValue: inUse()) ?? .builtin
        RomSet.saved = first
        // without files the menu would ask for their folder
        let ok = (!app.hasRomFiles || choose(first == .builtin ? .files : .builtin)) && choose(first)
        print("ROM menu: \(ok ? "ok" : "FAILED")\(app.hasRomFiles ? "" : " (no ROM files, not switched)")")
        return ok
    }

    /// Keyboard as joystick: WASD + space, then arrows + ⌥ (a modifier as fire)
    private func joystickKeyCheck() -> Bool {
        let view = app.view!, js = app.joystick!
        let saved = view.joyKeys
        func bits() -> Int32 { c64host_joystick_bits(app.host, js.port) }
        func key(_ type: NSEvent.EventType, _ code: UInt16, _ chars: String,
                 _ flags: NSEvent.ModifierFlags = []) {
            guard let e = NSEvent.keyEvent(with: type, location: .zero, modifierFlags: flags,
                                           timestamp: ProcessInfo.processInfo.systemUptime,
                                           windowNumber: app.window.windowNumber, context: nil,
                                           characters: chars, charactersIgnoringModifiers: chars,
                                           isARepeat: false, keyCode: code) else { return }
            switch type {
            case .keyDown: view.keyDown(with: e)
            case .keyUp: view.keyUp(with: e)
            default: view.flagsChanged(with: e)
            }
        }
        js.keyboardEnabled = true
        view.joyKeys = .wasd
        key(.keyDown, 2, "d")
        let right = bits() == JoystickInput.right
        key(.keyDown, 49, " ")
        let both = bits() == JoystickInput.right | JoystickInput.fire
        key(.keyUp, 2, "d")
        key(.keyUp, 49, " ")
        let none = bits() == 0
        view.joyKeys = .arrows
        key(.keyDown, 126, "")
        let up = bits() == JoystickInput.up
        key(.keyUp, 126, "")
        key(.flagsChanged, 58, "", .option)
        let fire = bits() == JoystickInput.fire
        key(.flagsChanged, 58, "", [])
        let off = bits() == 0
        js.keyboardEnabled = false
        view.joyKeys = saved
        let ok = right && both && none && up && fire && off
        print("Joystick keys: \(ok ? "ok" : "FAILED")")
        return ok
    }

    private func send(_ type: NSEvent.EventType, _ s: String, _ code: UInt16) {
        guard let e = NSEvent.keyEvent(with: type, location: .zero, modifierFlags: [],
                                       timestamp: ProcessInfo.processInfo.systemUptime,
                                       windowNumber: app.window.windowNumber, context: nil,
                                       characters: s, charactersIgnoringModifiers: s,
                                       isARepeat: false, keyCode: code) else { return }
        if type == .keyDown { app.view.keyDown(with: e) } else { app.view.keyUp(with: e) }
    }

    private func check() {
        app.view.showLatestFrame()
        var buf = [CChar](repeating: 0, count: 25 * 41 + 1)
        c64host_screen_text(app.host, &buf, buf.count)
        let screen = String(cString: buf)
        print(screen)
        if let w = app.window {
            let s = w.screen.map { "\(Int($0.frame.width))×\(Int($0.frame.height))" } ?? "none"
            print("Window \(Int(w.frame.width))×\(Int(w.frame.height)) @\(w.backingScaleFactor)x, "
                  + "view \(Int(app.view.bounds.width))×\(Int(app.view.bounds.height)), "
                  + "visible \(w.isVisible), screen \(s)")
        }
        if let data = app.view.snapshotPNG() {
            try? data.write(to: URL(fileURLWithPath: png))
            print("Image: \(png)")
        }
        if let prefix = app.options.filterShots {
            let w = C64View.width * 3, h = C64View.height * 3
            for f in ScreenFilter.allCases {
                let file = "\(prefix)-\(f.name).png"
                if let data = app.view.filteredPNG(width: w, height: h, filter: f) {
                    try? data.write(to: URL(fileURLWithPath: file))
                    print("Image filter \(f.name): \(file)")
                }
            }
        }
        // Settings in effect (stored in UserDefaults): the SID chip as a snapshot
        // records it, the filter as the view uses it
        var len = 0
        var info = c64_snapinfo()
        info.sid_model = -1
        if let snap = c64host_snapshot_save(app.host, &len) {
            _ = c64_snapshot_info(snap, len, &info)
            free(snap)
        }
        let sid = info.sid_model == Int32(SID_8580) ? "8580" : info.sid_model == Int32(SID_6581) ? "6581" : "?"
        print("Settings: SID \(sid), filter \(app.view.filter.name)")
        let ok = expect.allSatisfy { screen.contains($0) } && joyOK && romsOK
        finish(ok: ok, reason: ok ? "output matches" : !joyOK ? "joystick keys wrong"
               : !romsOK ? "ROM menu wrong" : "output missing")
    }

    private func finish(ok: Bool, reason: String) {
        let secs = Date().timeIntervalSince(started)
        let frames = c64host_frames(app.host)
        print(String(format: "Selftest: %@ – %llu frames in %.1f s (%.1f/s), Sound: %@",
                     reason, frames, secs, Double(frames) / secs,
                     app.audio.withSound ? "yes" : "no (timer)"))
        app.writeBackDisk()
        app.audio.stop()
        exit(ok ? 0 : 3)
    }
}

/// Name of the app in menus, window titles and the support folder
let appName = "moepC64"
let app = NSApplication.shared
let delegate = AppDelegate(options: Options(CommandLine.arguments))
app.delegate = delegate
app.setActivationPolicy(.regular)
app.run()
