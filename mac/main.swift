// main.swift – C64 im macOS-Fenster.
//
//   open build/C64.app
//   build/C64.app/Contents/MacOS/C64 [-r romdir] [-p datei.prg] [--selftest bild.png]
//
// ROMs: -r, sonst der zuletzt gewählte Ordner, sonst roms/ im Projekt
// (neben build/), sonst roms/ im aktuellen Ordner. Fehlen sie, fragt die
// App nach dem Ordner. Die ROMs werden nie in die App kopiert.

import AppKit

struct Options {
    var romDir: String?
    var prg: String?
    var selftestPNG: String?
    var selftestText = "print \"hallo\",11*11"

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
            case "-t": if let t = next() { selftestText = t }
            case "--selftest": selftestPNG = next()
            default: break          // z. B. -NSDocumentRevisionsDebugMode von Xcode
            }
            i += 1
        }
    }
}

final class AppDelegate: NSObject, NSApplicationDelegate, NSWindowDelegate {
    let options: Options
    let host: OpaquePointer = c64host_create()!
    var window: NSWindow!
    var view: C64View!
    var audio: EmulatorAudio!

    init(options: Options) {
        self.options = options
    }

    func applicationDidFinishLaunching(_ notification: Notification) {
        buildMenu()
        guard loadROMs() else {
            NSApp.terminate(nil)
            return
        }
        let size = NSSize(width: C64View.width * 2, height: C64View.height * 2)
        view = C64View(frame: NSRect(origin: .zero, size: size), host: host)
        view.onOpenFile = { [weak self] url in self?.openProgram(url) }
        window = NSWindow(contentRect: view.frame,
                          styleMask: [.titled, .closable, .miniaturizable, .resizable],
                          backing: .buffered, defer: false)
        window.title = "C64"
        window.contentView = view
        window.contentAspectRatio = size
        window.contentMinSize = NSSize(width: C64View.width, height: C64View.height)
        window.collectionBehavior = [.fullScreenPrimary]
        window.delegate = self
        window.center()
        window.makeFirstResponder(view)

        audio = EmulatorAudio(host: host)
        audio.start()

        if let prg = options.prg { openProgram(URL(fileURLWithPath: prg)) }
        if let png = options.selftestPNG {
            window.orderFrontRegardless()       // Fokus nicht wegnehmen
            Selftest(app: self, png: png, text: options.selftestText).start()
        } else {
            window.makeKeyAndOrderFront(nil)
            NSApp.activate()
        }
    }

    func applicationShouldTerminateAfterLastWindowClosed(_ sender: NSApplication) -> Bool { true }
    func applicationSupportsSecureRestorableState(_ app: NSApplication) -> Bool { true }

    func applicationWillTerminate(_ notification: Notification) {
        audio?.stop()
    }

    func windowDidResignKey(_ notification: Notification) {
        view?.releaseAll()
    }

    // ---------- ROMs ----------

    private func tryROMs(_ dir: String, _ error: inout String) -> Bool {
        var err = [CChar](repeating: 0, count: 512)
        if c64host_load_roms(host, dir, &err, err.count) == 0 { return true }
        error = String(cString: err)
        return false
    }

    private func loadROMs() -> Bool {
        var dirs: [String] = []
        if let d = options.romDir { dirs.append(d) }
        if let d = UserDefaults.standard.string(forKey: "romDir") { dirs.append(d) }
        let besideApp = Bundle.main.bundleURL.deletingLastPathComponent()
        dirs.append(besideApp.appendingPathComponent("roms").path)
        dirs.append(besideApp.deletingLastPathComponent().appendingPathComponent("roms").path)
        dirs.append(FileManager.default.currentDirectoryPath + "/roms")

        var error = "kein ROM-Ordner gefunden"
        for d in dirs where tryROMs(d, &error) { return true }
        if options.selftestPNG != nil {
            print("ROMs: \(error)")
            exit(2)
        }
        while true {
            let alert = NSAlert()
            alert.messageText = "ROMs fehlen"
            alert.informativeText = "\(error)\n\nBitte den Ordner mit BASIC, KERNAL und "
                + "Zeichensatz wählen (eigene ROM-Dateien)."
            alert.addButton(withTitle: "Ordner wählen …")
            alert.addButton(withTitle: "Beenden")
            NSApp.activate()
            guard alert.runModal() == .alertFirstButtonReturn else { return false }
            let panel = NSOpenPanel()
            panel.canChooseDirectories = true
            panel.canChooseFiles = false
            panel.prompt = "ROMs laden"
            guard panel.runModal() == .OK, let url = panel.url else { return false }
            if tryROMs(url.path, &error) {
                UserDefaults.standard.set(url.path, forKey: "romDir")
                return true
            }
        }
    }

    // ---------- Programme ----------

    func openProgram(_ url: URL) {
        guard url.pathExtension.lowercased() == "prg" else {
            showMessage("Nur .prg-Dateien", "Disketten (.d64) kommen in Etappe 5.")
            return
        }
        guard let data = try? Data(contentsOf: url),
              data.withUnsafeBytes({ raw -> Int32 in
                  c64host_load_prg(host, raw.bindMemory(to: UInt8.self).baseAddress, raw.count, 1)
              }) == 0
        else {
            showMessage("Kann \(url.lastPathComponent) nicht laden", "Die Datei ist leer oder zu kurz.")
            return
        }
        window?.title = "C64 – \(url.lastPathComponent)"
        NSDocumentController.shared.noteNewRecentDocumentURL(url)
    }

    func application(_ sender: NSApplication, openFile filename: String) -> Bool {
        openProgram(URL(fileURLWithPath: filename))
        return true
    }

    private func showMessage(_ title: String, _ text: String) {
        let alert = NSAlert()
        alert.messageText = title
        alert.informativeText = text
        alert.runModal()
    }

    @objc func openDocument(_ sender: Any?) {
        let panel = NSOpenPanel()
        panel.canChooseFiles = true
        panel.canChooseDirectories = false
        panel.message = "Programm (.prg) laden und starten"
        if panel.runModal() == .OK, let url = panel.url { openProgram(url) }
    }

    // ---------- C64-Menü ----------

    @objc func restore(_ sender: Any?) {
        c64host_restore(host, 1)
        c64host_restore(host, 0)
    }

    // RUN/STOP muss mindestens eine Tastaturabfrage lang gedrückt sein,
    // bevor RESTORE kommt.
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
        c64host_reset(host)
        window?.title = "C64"
    }

    // ---------- Menüleiste ----------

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
                  _ mods: NSEvent.ModifierFlags = .command) -> NSMenuItem {
            let i = NSMenuItem(title: title, action: action, keyEquivalent: key)
            i.keyEquivalentModifierMask = mods
            return i
        }
        submenu("C64", [
            item("Über C64", #selector(NSApplication.orderFrontStandardAboutPanel(_:)), ""),
            .separator(),
            item("C64 ausblenden", #selector(NSApplication.hide(_:)), "h"),
            item("C64 beenden", #selector(NSApplication.terminate(_:)), "q"),
        ])
        submenu("Ablage", [
            item("Programm öffnen …", #selector(openDocument(_:)), "o"),
            item("Fenster schließen", #selector(NSWindow.performClose(_:)), "w"),
        ])
        submenu("Bearbeiten", [
            item("Einsetzen (tippen)", #selector(C64View.paste(_:)), "v"),
        ])
        submenu("Maschine", [
            item("RESTORE", #selector(restore(_:)), "r"),
            item("RUN/STOP + RESTORE", #selector(stopRestore(_:)), "."),
            .separator(),
            item("Reset (Aus und Ein)", #selector(reset(_:)), "r", [.command, .shift]),
        ])
        submenu("Fenster", [
            item("Im Dock ablegen", #selector(NSWindow.performMiniaturize(_:)), "m"),
            item("Vollbild", #selector(NSWindow.toggleFullScreen(_:)), "f", [.command, .control]),
        ])
        NSApp.mainMenu = bar
    }
}

// Selbsttest: wartet auf READY., tippt über echte Tastenereignisse,
// speichert ein Bildschirmfoto der Ansicht und prüft den Bildschirmtext.
final class Selftest {
    let app: AppDelegate
    let png: String
    let text: String
    let started = Date()

    init(app: AppDelegate, png: String, text: String) {
        self.app = app
        self.png = png
        self.text = text
    }

    // US-Tastencodes, damit Drücken und Loslassen zusammenpassen
    private static let codes: [Character: UInt16] = [
        "a": 0, "s": 1, "d": 2, "f": 3, "h": 4, "g": 5, "z": 6, "x": 7, "c": 8, "v": 9,
        "b": 11, "q": 12, "w": 13, "e": 14, "r": 15, "y": 16, "t": 17, "1": 18, "2": 19,
        "3": 20, "4": 21, "6": 22, "5": 23, "=": 24, "9": 25, "7": 26, "-": 27, "8": 28,
        "0": 29, "o": 31, "u": 32, "i": 34, "p": 35, "l": 37, "j": 38, "\"": 39, "k": 40,
        ";": 41, ",": 43, "/": 44, "n": 45, "m": 46, ".": 47, " ": 49, "+": 24, "*": 28,
        ":": 41, "\r": 36,
    ]

    func start() {
        Timer.scheduledTimer(withTimeInterval: 0.1, repeats: true) { [self] t in
            if c64host_ready(app.host) != 0 {
                t.invalidate()
                type()
            } else if Date().timeIntervalSince(started) > 15 {
                t.invalidate()
                finish(ok: false, reason: "kein READY. nach 15 s")
            }
        }
    }

    // Schnell tippen: 10 ms gedrückt, alle 40 ms eine Taste. Die Mindest-
    // dauer in c64host sorgt dafür, dass der C64 jede Taste sieht.
    private func type() {
        var t = 0.0
        for ch in text + "\r" {
            let code = Selftest.codes[Character(ch.lowercased())] ?? 0
            let s = String(ch)
            DispatchQueue.main.asyncAfter(deadline: .now() + t) { [self] in send(.keyDown, s, code) }
            DispatchQueue.main.asyncAfter(deadline: .now() + t + 0.01) { [self] in send(.keyUp, s, code) }
            t += 0.04
        }
        DispatchQueue.main.asyncAfter(deadline: .now() + t + 2.0) { [self] in check() }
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
            let s = w.screen.map { "\(Int($0.frame.width))×\(Int($0.frame.height))" } ?? "keiner"
            print("Fenster \(Int(w.frame.width))×\(Int(w.frame.height)) @\(w.backingScaleFactor)x, "
                  + "Ansicht \(Int(app.view.bounds.width))×\(Int(app.view.bounds.height)), "
                  + "sichtbar \(w.isVisible), Bildschirm \(s)")
        }
        if let data = app.view.snapshotPNG() {
            try? data.write(to: URL(fileURLWithPath: png))
            print("Bild: \(png)")
        }
        let ok = screen.contains("HALLO") && screen.contains(" 121")
        finish(ok: ok, reason: ok ? "Ausgabe stimmt" : "Ausgabe fehlt")
    }

    private func finish(ok: Bool, reason: String) {
        let secs = Date().timeIntervalSince(started)
        let frames = c64host_frames(app.host)
        print(String(format: "Selbsttest: %@ – %llu Bilder in %.1f s (%.1f/s), Ton: %@",
                     reason, frames, secs, Double(frames) / secs,
                     app.audio.withSound ? "ja" : "nein (Zeitgeber)"))
        app.audio.stop()
        exit(ok ? 0 : 3)
    }
}

let app = NSApplication.shared
let delegate = AppDelegate(options: Options(CommandLine.arguments))
app.delegate = delegate
app.setActivationPolicy(.regular)
app.run()
