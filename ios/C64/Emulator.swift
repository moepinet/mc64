// Emulator.swift – der C64 für die iOS-Oberfläche: ROMs, Dateien,
// Disketten, Spielstände, Tasten. Läuft auf dem Haupt-Thread; die
// Emulation selbst treibt der Audio-Rückruf (EmulatorAudio).
//
// Ablage im Dokumente-Ordner der App (in der Dateien-App unter
// „Auf meinem iPhone › C64“): roms/ (eigene ROM-Dateien, nie in der App),
// Disketten/ (Kopien geöffneter .d64, SAVE schreibt dort hinein),
// Schnellspeicher.c64snap.

import SwiftUI
import UIKit

final class Emulator: ObservableObject {
    let host: OpaquePointer = c64host_create()!
    let audio: EmulatorAudio
    let joystick: JoystickInput
    weak var screen: ScreenView?

    @Published var romsLoaded = false
    @Published var romError = ""
    @Published var showAlert = false
    @Published private(set) var alertTitle = ""
    @Published private(set) var alertText = ""
    @Published var note: String?
    @Published var title = ""
    @Published var keyboardShown = false
    @Published var shiftLatched = false { didSet { c64host_shift(host, shiftLatched ? 1 : 0) } }
    @Published var cbmLatched = false { didSet { latch(Emulator.cbmID, C64K_CBM, cbmLatched) } }
    @Published var ctrlLatched = false { didSet { latch(Emulator.ctrlID, C64K_CTRL, ctrlLatched) } }
    @Published var joystickPort: Int32 = 2 { didSet { joystick.port = joystickPort } }
    @Published private(set) var tune: SidTune?
    @Published private(set) var keyboardHeight: CGFloat = 0     // iPhone-Tastatur, in Punkten
    /// Joystick am Bildschirm statt Tastenleiste (gespeichert)
    @Published var joystickMode = UserDefaults.standard.bool(forKey: "joystickMode") {
        didSet {
            UserDefaults.standard.set(joystickMode, forKey: "joystickMode")
            if joystickMode { showKeyboard(false) } else { joystick.releaseTouch() }
        }
    }
    /// Linkshänder: Feuer rechts, Knüppel links. Vorgabe (Rechtshänder):
    /// Feuer links, Knüppel rechts (gespeichert)
    @Published var leftHanded = UserDefaults.standard.bool(forKey: "leftHanded") {
        didSet { UserDefaults.standard.set(leftHanded, forKey: "leftHanded") }
    }
    var fireOnLeft: Bool { !leftHanded }
    /// SID-Chip: 6581 (alter C64, Vorgabe) oder 8580 (C64C), gespeichert
    @Published var sidModel = Int32(UserDefaults.standard.integer(forKey: "sidModel")) {
        didSet {
            UserDefaults.standard.set(Int(sidModel), forKey: "sidModel")
            c64host_sid_model(host, sidModel)
        }
    }
    private var observers: [NSObjectProtocol] = []

    private var diskURL: URL?
    private var timer: Timer?
    private static let tapID: Int32 = 3000
    private static let cbmID: Int32 = 3001
    private static let ctrlID: Int32 = 3002

    static let documents = FileManager.default.urls(for: .documentDirectory, in: .userDomainMask)[0]
    static let romDir = documents.appendingPathComponent("roms", isDirectory: true)
    static let diskDir = documents.appendingPathComponent("Disketten", isDirectory: true)
    static let quickSave = documents.appendingPathComponent("Schnellspeicher.c64snap")

    init() {
        audio = EmulatorAudio(host: host)
        joystick = JoystickInput(host: host)
        c64host_sid_model(host, sidModel)
        for dir in [Emulator.romDir, Emulator.diskDir] {
            try? FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
        }
        loadROMs()
        timer = Timer.scheduledTimer(withTimeInterval: 0.5, repeats: true) { [weak self] _ in
            self?.writeBackDisk()
        }
        let nc = NotificationCenter.default
        observers.append(nc.addObserver(forName: UIResponder.keyboardWillChangeFrameNotification,
                                        object: nil, queue: .main) { [weak self] n in
            guard let end = n.userInfo?[UIResponder.keyboardFrameEndUserInfoKey] as? CGRect,
                  let screen = (UIApplication.shared.connectedScenes.first as? UIWindowScene)?.screen
            else { return }
            self?.keyboardHeight = max(0, screen.bounds.maxY - end.minY)
        })
        observers.append(nc.addObserver(forName: UIResponder.keyboardWillHideNotification,
                                        object: nil, queue: .main) { [weak self] _ in
            self?.keyboardHeight = 0
        })
    }

    // ---------- Meldungen ----------

    func alert(_ title: String, _ text: String = "") {
        alertTitle = title
        alertText = text
        showAlert = true
    }

    func flash(_ text: String) {
        note = text
        DispatchQueue.main.asyncAfter(deadline: .now() + 2) { [weak self] in
            if self?.note == text { self?.note = nil }
        }
    }

    // ---------- ROMs ----------

    /// ROM-Dateien mit beliebigen Namen nach Inhalt einordnen und als
    /// basic.rom, kernal.rom, chargen.rom ablegen
    @discardableResult
    private func storeROM(_ url: URL, overwrite: Bool) -> Bool {
        let size = (try? url.resourceValues(forKeys: [.fileSizeKey]))?.fileSize ?? 0
        guard [4096, 8192, 16384].contains(size), let data = try? Data(contentsOf: url) else { return false }
        let kind = data.withUnsafeBytes { raw in
            Int(c64_rom_kind(raw.bindMemory(to: UInt8.self).baseAddress, raw.count))
        }
        func put(_ d: Data, _ name: String) {
            let dst = Emulator.romDir.appendingPathComponent(name)
            if dst.resolvingSymlinksInPath() == url.resolvingSymlinksInPath() { return }
            if overwrite || !FileManager.default.fileExists(atPath: dst.path) { try? d.write(to: dst) }
        }
        switch kind {
        case C64_ROM_BASIC: put(data, "basic.rom")
        case C64_ROM_KERNAL: put(data, "kernal.rom")
        case C64_ROM_CHARGEN: put(data, "chargen.rom")
        case C64_ROM_BASIC_KERNAL:
            put(data.prefix(8192), "basic.rom")
            put(data.suffix(8192), "kernal.rom")
        default: return false
        }
        return true
    }

    func loadROMs() {
        let fm = FileManager.default
        for dir in [Emulator.romDir, Emulator.documents] {
            for url in (try? fm.contentsOfDirectory(at: dir, includingPropertiesForKeys: [.fileSizeKey])) ?? [] {
                storeROM(url, overwrite: false)
            }
        }
        var err = [CChar](repeating: 0, count: 512)
        if c64host_load_roms(host, Emulator.romDir.path, &err, err.count) == 0 {
            romsLoaded = true
            audio.start()
            UIApplication.shared.isIdleTimerDisabled = true
        } else {
            romsLoaded = false
            romError = String(cString: err)
        }
    }

    func importROMs(_ urls: [URL]) {
        for url in urls {
            let access = url.startAccessingSecurityScopedResource()
            storeROM(url, overwrite: true)
            if access { url.stopAccessingSecurityScopedResource() }
        }
        loadROMs()
        if !romsLoaded { alert("ROMs noch unvollständig", romError) }
    }

    // ---------- Dateien ----------

    /// .prg laden und starten, .d64 einlegen (mit Autostart) oder Spielstand laden
    func open(_ url: URL, autostart: Bool = true) {
        let access = url.startAccessingSecurityScopedResource()
        defer { if access { url.stopAccessingSecurityScopedResource() } }
        guard let data = try? Data(contentsOf: url) else {
            alert("Kann \(url.lastPathComponent) nicht lesen")
            return
        }
        switch url.pathExtension.lowercased() {
        case "prg":
            let rc = data.withUnsafeBytes { raw in
                c64host_load_prg(host, raw.bindMemory(to: UInt8.self).baseAddress, raw.count, 1)
            }
            if rc == 0 { title = url.lastPathComponent } else { alert("\(url.lastPathComponent) ist zu kurz") }
        case "d64":
            writeBackDisk()
            let rc = data.withUnsafeBytes { raw in
                c64host_insert_disk(host, raw.bindMemory(to: UInt8.self).baseAddress, raw.count,
                                    autostart ? 1 : 0)
            }
            guard rc == 0 else {
                alert("\(url.lastPathComponent) ist kein .d64-Abbild",
                      "Erwartet werden 174 848 Byte (35 Spuren) oder 196 608 Byte (40 Spuren).")
                return
            }
            diskURL = localCopy(of: url, data: data)
            updateTitle(url.lastPathComponent)
        case "c64snap":
            loadSnapshot(data)
        case "sid":
            guard let t = SidTune(data: data) else {
                alert("\(url.lastPathComponent) ist keine abspielbare SID-Datei")
                return
            }
            t.play(on: host)
            tune = t
            title = t.title
        default:
            alert("Unbekannte Datei", "Der C64 öffnet .prg, .d64, .sid und Spielstände (.c64snap).")
        }
    }

    /// Disketten von außen werden nach Disketten/ kopiert, damit SAVE dort landet
    private func localCopy(of url: URL, data: Data) -> URL {
        let docs = Emulator.documents.resolvingSymlinksInPath().path
        if url.resolvingSymlinksInPath().path.hasPrefix(docs) { return url }
        let base = url.deletingPathExtension().lastPathComponent
        var dst = Emulator.diskDir.appendingPathComponent(url.lastPathComponent)
        var n = 2
        while FileManager.default.fileExists(atPath: dst.path) {
            if (try? Data(contentsOf: dst)) == data { return dst }    // dieselbe Diskette
            dst = Emulator.diskDir.appendingPathComponent("\(base) \(n).d64")
            n += 1
        }
        try? data.write(to: dst)
        return dst
    }

    private func updateTitle(_ file: String) {
        var buf = [CChar](repeating: 0, count: 20)
        let disk = c64host_disk_name(host, &buf, buf.count) != 0 ? String(cString: buf) : ""
        title = disk.isEmpty ? file : "\(file) („\(disk)“)"
    }

    /// Nach SAVE das Abbild in seine Datei zurückschreiben, Fehler melden
    func writeBackDisk() {
        switch c64host_disk_event(host) {
        case -1: alert("Diskette voll", "Das Programm wurde nicht gespeichert.")
        case -2: alert("Ungültiger Dateiname", "Der Name darf nicht leer sein und kein * ? : enthalten.")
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
            alert("Kann \(url.lastPathComponent) nicht schreiben", error.localizedDescription)
        }
    }

    func newDisk(named raw: String) {
        let name = raw.uppercased().filter { $0.isASCII && ($0.isLetter || $0.isNumber || " -.".contains($0)) }
        let label = name.isEmpty ? "NEU" : String(name.prefix(16))
        writeBackDisk()
        var url = Emulator.diskDir.appendingPathComponent("\(label).d64")
        var n = 2
        while FileManager.default.fileExists(atPath: url.path) {
            url = Emulator.diskDir.appendingPathComponent("\(label) \(n).d64")
            n += 1
        }
        c64host_new_disk(host, label)
        diskURL = url
        writeBackDisk()
        updateTitle(url.lastPathComponent)
        flash("Leere Diskette eingelegt")
    }

    func ejectDisk() {
        writeBackDisk()
        c64host_eject_disk(host)
        diskURL = nil
        title = ""
    }

    // ---------- Spielstände ----------

    func quickSave() {
        var len = 0
        guard let p = c64host_snapshot_save(host, &len) else { return }
        let data = Data(bytes: p, count: len)
        free(p)
        do {
            try data.write(to: Emulator.quickSave, options: .atomic)
            flash("Spielstand gespeichert")
        } catch {
            alert("Kann den Spielstand nicht speichern", error.localizedDescription)
        }
    }

    func quickLoad() {
        guard let data = try? Data(contentsOf: Emulator.quickSave) else {
            alert("Noch kein Spielstand", "Erst „Spielstand speichern“ wählen.")
            return
        }
        loadSnapshot(data)
    }

    private func loadSnapshot(_ data: Data) {
        let rc = data.withUnsafeBytes { raw in
            c64host_snapshot_load(host, raw.bindMemory(to: UInt8.self).baseAddress, raw.count)
        }
        if rc == 0 {
            flash("Spielstand geladen")
        } else {
            alert("Spielstand passt nicht", "Er stammt von einer anderen Version des Emulators.")
        }
    }

    // ---------- Tasten ----------

    /// Taste drücken und loslassen (Bildschirmtastatur); c64host hält sie lange genug
    func tap(_ key: Int32) {
        guard key >= 0 else { return }
        c64host_key(host, Emulator.tapID, key, 1)
        c64host_key(host, Emulator.tapID, key, 0)
        releaseLatches()
    }

    /// Taste der Tastenleiste: gedrückt halten möglich
    func press(_ id: Int32, _ key: Int32, _ down: Bool) {
        c64host_key(host, id, key, down ? 1 : 0)
        if !down { releaseLatches() }
    }

    func restore(_ down: Bool) {
        c64host_restore(host, down ? 1 : 0)
    }

    private func latch(_ id: Int32, _ key: Int, _ on: Bool) {
        c64host_key(host, id, Int32(key), on ? 1 : 0)
    }

    private func releaseLatches() {
        if shiftLatched { shiftLatched = false }
        if cbmLatched { cbmLatched = false }
        if ctrlLatched { ctrlLatched = false }
    }

    func paste() {
        if let text = UIPasteboard.general.string { c64host_paste(host, text) }
    }

    func toggleKeyboard() {
        showKeyboard(!keyboardShown)
    }

    func showKeyboard(_ show: Bool) {
        keyboardShown = show
        screen?.showKeyboard(show)
    }

    func stopRestore() {
        let id: Int32 = 3003
        c64host_key(host, id, Int32(C64K_RUNSTOP), 1)
        DispatchQueue.main.asyncAfter(deadline: .now() + 0.06) { [self] in
            c64host_restore(host, 1)
            c64host_restore(host, 0)
            DispatchQueue.main.asyncAfter(deadline: .now() + 0.06) { [self] in
                c64host_key(host, id, 0, 0)
            }
        }
    }

    func reset() {
        tune = nil
        c64host_reset(host)
    }

    /// Lied der SID-Datei wechseln (delta = +1 oder -1)
    func switchSong(_ delta: Int) {
        guard var t = tune else { return }
        t.song = (t.song - 1 + delta + t.songs) % t.songs + 1
        t.play(on: host)
        tune = t
        title = t.title
    }

    // ---------- Vorder- und Hintergrund ----------

    func setActive(_ active: Bool) {
        guard romsLoaded else { return }
        if active {
            audio.start()
        } else {
            writeBackDisk()
            screen?.releaseAll()
            joystick.releaseTouch()
            audio.pause()
        }
        UIApplication.shared.isIdleTimerDisabled = active
    }
}
