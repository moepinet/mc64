// Emulator.swift – the C64 for the iOS UI: ROMs, files,
// disks, snapshots, keys. Runs on the main thread; the
// emulation itself is driven by the audio callback (EmulatorAudio).
//
// Storage in the app's Documents folder (in the Files app under
// "On My iPhone › moepC64"): roms/ (the user's own ROM files, if any),
// Disks/ (copies of opened .d64 files, SAVE writes into them), Tapes/,
// Games/, Saves/ (save games with a picture each), Quicksave.c64snap.
// Before 1.02 these folders had German names; they are moved on start.
// The C64 runs with the built-in ROMs or with the user's files (RomSet).
// The built-in demo has save games of its own in Saves/Demo.

import SwiftUI
import UIKit

final class Emulator: ObservableObject {
    let host: OpaquePointer = c64host_create()!
    let audio: EmulatorAudio
    let joystick: JoystickInput
    let mouse: MouseInput
    private var mouseExplained = false
    weak var screen: ScreenView?

    /// The ROMs in use, and whether the user's files are complete
    @Published private(set) var romSet = RomSet.builtin
    @Published private(set) var hasRomFiles = false
    /// The built-in demo runs instead of the C64
    @Published private(set) var demo = false
    /// Trial or purchase (App Store version); set by the app, otherwise always true
    var unlocked = !Shop.enabled {
        didSet {
            guard unlocked != oldValue else { return }
            updateRunning()
            if unlocked, let url = waitingFile {
                waitingFile = nil
                open(url)
            }
        }
    }
    private var waitingFile: URL?           // opened from outside before the purchases were read
    private var active = true
    private var joystickModeBefore = false  // the user's choice while the demo runs
    private var romError = ""
    /// The user's ROM files and whether each is there
    @Published private(set) var romStatus: [RomStatus] = []
    /// Folder chosen by the user (Files app, iCloud Drive) with ROMs and games
    @Published private(set) var libraryFolder: URL?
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
    @Published var mousePort = MousePort.saved {
        didSet {
            mouse.port = mousePort
            if mousePort != .auto { flash("Drag on the picture: mouse, tap: button") }
        }
    }
    @Published private(set) var tune: SidTune?
    @Published private(set) var keyboardHeight: CGFloat = 0     // iPhone keyboard, in points
    /// On-screen joystick instead of the key bar (stored)
    @Published var joystickMode = UserDefaults.standard.bool(forKey: "joystickMode") {
        didSet {
            if !demo { UserDefaults.standard.set(joystickMode, forKey: "joystickMode") }
            if joystickMode { showKeyboard(false) } else { joystick.releaseTouch() }
            keyBarPeek = false
        }
    }
    /// Left-handed: fire on the right, stick on the left. Default (right-handed):
    /// fire on the left, stick on the right (stored)
    @Published var leftHanded = UserDefaults.standard.bool(forKey: "leftHanded") {
        didSet { UserDefaults.standard.set(leftHanded, forKey: "leftHanded") }
    }
    var fireOnLeft: Bool { !leftHanded }
    /// Key bar hidden (joystick in landscape), stored
    @Published var keyBarHidden = UserDefaults.standard.bool(forKey: "keyBarHidden") {
        didSet {
            UserDefaults.standard.set(keyBarHidden, forKey: "keyBarHidden")
            keyBarPeek = false
            if keyBarHidden && joystickMode { flash("Swipe up at the bottom to get the keys back") }
        }
    }
    /// The hidden key bar is shown over the picture until the game goes on
    @Published private(set) var keyBarPeek = false

    /// Handle above the key bar: a hidden bar only comes back for a moment
    /// (for good with the menu)
    func showKeyBar(_ on: Bool) {
        if on {
            keyBarPeek = true
        } else if keyBarPeek {
            keyBarPeek = false
        } else {
            keyBarHidden = true
        }
    }

    /// Stick or fire touched: the player goes on
    func hideKeyBarPeek() {
        if keyBarPeek { keyBarPeek = false }
    }

    /// Stick or swiping and how far a swipe goes, remembered for each game
    @Published private(set) var stickMode = StickMode.stick
    @Published private(set) var swipeSpeed = SwipeSpeed.normal
    private var game = ""

    func choose(_ mode: StickMode) {
        joystick.releaseTouch()
        stickMode = mode
        remember(mode.rawValue, in: "stickModes")
    }

    func choose(_ speed: SwipeSpeed) {
        swipeSpeed = speed
        remember(speed.rawValue, in: "swipeSpeeds")
    }

    /// European or American C64, remembered for each game
    @Published private(set) var video = VideoStandard.pal
    /// The program, disk or tape that was started, and whether something is running
    private var started: URL?
    private var inGame = false

    /// Another C64: the running game starts again on it
    func choose(_ standard: VideoStandard) {
        guard standard != video else { return }
        let url = started
        let change: () -> Void = { [weak self] in
            guard let self else { return }
            VideoStandard.remember(standard, for: self.game)
            if let url {
                self.open(url, video: standard)
            } else {
                self.reset()
                self.setVideo(standard)
            }
        }
        guard inGame else { return change() }
        confirmation = Confirmation(
            title: "Switch to \(standard.title)?",
            text: "The C64 is switched off and on" + (url == nil ? "." : " and the game starts again.")
                + " Save your game first if you want to keep it. A saved game keeps its own setting.",
            button: "Switch", action: change)
    }

    private func setVideo(_ standard: VideoStandard) {
        c64host_set_ntsc(host, Int32(standard.rawValue))
        syncVideo()
    }

    private func syncVideo() {
        video = c64host_ntsc(host) != 0 ? .ntsc : .pal
    }

    private func remember(_ value: Any, in key: String) {
        guard !game.isEmpty else { return }
        var all = UserDefaults.standard.dictionary(forKey: key) ?? [:]
        all[game] = value
        UserDefaults.standard.set(all, forKey: key)
    }

    /// Another game: its own control, else the suggested one
    private func gameChanged(_ name: String) {
        game = name.lowercased()
        let modes = UserDefaults.standard.dictionary(forKey: "stickModes") ?? [:]
        let speeds = UserDefaults.standard.dictionary(forKey: "swipeSpeeds") ?? [:]
        joystick.releaseTouch()
        stickMode = (modes[game] as? String).flatMap(StickMode.init) ?? StickMode.suggested(for: game)
        swipeSpeed = (speeds[game] as? Int).flatMap(SwipeSpeed.init) ?? .normal
        if stickMode == .swipe && joystickMode { flash("Swipe control – change it in the menu") }
    }

    /// Points on the screen for one C64 pixel
    var pictureScale: Double {
        let width = screen?.bounds.width ?? 0
        return width > 0 ? Double(width / shownBorder.rect.width) : 2
    }
    /// SID chip: 6581 (old C64, default) or 8580 (C64C), stored
    @Published var sidModel: Int32 = UserDefaults.standard.integer(forKey: "sidModel") == Int(SID_8580)
                                     ? Int32(SID_8580) : Int32(SID_6581) {
        didSet {
            UserDefaults.standard.set(Int(sidModel), forKey: "sidModel")
            c64host_sid_model(host, sidModel)
        }
    }
    /// Real 1541 instead of the fast image traps, stored
    @Published var trueDrive = false {
        didSet {
            guard trueDrive != oldValue, !settingDrive else { return }
            if c64host_set_true_drive(host, trueDrive ? 1 : 0) != 0 {
                settingDrive = true
                trueDrive = false
                settingDrive = false
                return
            }
            UserDefaults.standard.set(trueDrive, forKey: "trueDrive")
        }
    }
    private var settingDrive = false
    /// Screen filter for the picture (saved)
    @Published var screenFilter = ScreenFilter.saved {
        didSet {
            ScreenFilter.saved = screenFilter
            screen?.filter = screenFilter
        }
    }
    /// Dithered areas as mixed colors (saved)
    @Published var mixDither = MixDither.saved {
        didSet {
            MixDither.saved = mixDither
            screen?.mixDither = mixDither
        }
    }
    /// Joystick in landscape: picture as large as possible, stick and fire over it (saved)
    @Published var bigPicture = UserDefaults.standard.object(forKey: "bigPicture") as? Bool ?? true {
        didSet { UserDefaults.standard.set(bigPicture, forKey: "bigPicture") }
    }
    /// How much of the border is shown (saved)
    @Published var screenBorder = ScreenBorder.saved {
        didSet {
            ScreenBorder.saved = screenBorder
            screen?.border = screenBorder
        }
    }
    /// With border auto: the part shown at the moment (set by the screen)
    @Published var autoBorderLevel = ScreenBorder.none
    /// The part of the frame on screen (for the layout)
    var shownBorder: ScreenBorder { screenBorder == .auto ? autoBorderLevel : screenBorder }
    private var observers: [NSObjectProtocol] = []

    private var diskURL: URL?
    private var timer: Timer?
    private static let tapID: Int32 = 3000
    private static let cbmID: Int32 = 3001
    private static let ctrlID: Int32 = 3002

    static let documents = FileManager.default.urls(for: .documentDirectory, in: .userDomainMask)[0]
    static let romDir = documents.appendingPathComponent("roms", isDirectory: true)
    static let diskDir = documents.appendingPathComponent("Disks", isDirectory: true)
    static let quickSave = documents.appendingPathComponent("Quicksave.c64snap")
    static let saveDir = documents.appendingPathComponent("Saves", isDirectory: true)
    static let gameDir = documents.appendingPathComponent("Games", isDirectory: true)
    static let tapeDir = documents.appendingPathComponent("Tapes", isDirectory: true)
    static let device = UIDevice.current.userInterfaceIdiom == .pad ? "iPad" : "iPhone"
    private var quickSaveURL: URL { demo ? savesURL.appendingPathComponent("_Quicksave.c64snap") : Emulator.quickSave }
    private var savesURL: URL { demo ? Emulator.saveDir.appendingPathComponent("Demo", isDirectory: true) : Emulator.saveDir }
    /// Files the C64 starts from the game list
    static let gameTypes: Set<String> = ["d64", "t64", "prg", "sid"]

    /// A question with one action button (shown by MainView)
    struct Confirmation: Identifiable {
        let id = UUID()
        let title: String
        let text: String
        let button: String
        let action: () -> Void
    }
    @Published var confirmation: Confirmation?

    init() {
        audio = EmulatorAudio(host: host)
        joystick = JoystickInput(host: host)
        mouse = MouseInput(host: host)
        c64host_sid_model(host, sidModel)
        for (old, new) in [("Disketten", Emulator.diskDir), ("Spielstände", Emulator.saveDir),
                           ("Spiele", Emulator.gameDir), ("Bänder", Emulator.tapeDir),
                           ("Schnellspeicher.c64snap", Emulator.quickSave)] {
            LegacyNames.migrate(Emulator.documents.appendingPathComponent(old), to: new)
        }
        for dir in [Emulator.romDir, Emulator.diskDir, Emulator.saveDir, Emulator.gameDir, Emulator.tapeDir] {
            try? FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
        }
        restoreLibraryFolder()
        findROMs()
        if RomSet.saved == nil { RomSet.saved = hasRomFiles ? .files : .builtin }
        startROMs()
        timer = Timer.scheduledTimer(withTimeInterval: 0.5, repeats: true) { [weak self] _ in
            self?.writeBackDisk()
            self?.syncDrive()
            self?.checkMouse()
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

    /// Says once what fingers do in GEOS
    private func checkMouse() {
        guard !mouseExplained, mouse.state == .pointer else { return }
        mouseExplained = true
        flash("GEOS: tap to click, drag to move the pointer, hold to press", for: 5)
    }

    // ---------- Messages ----------

    func alert(_ title: String, _ text: String = "") {
        alertTitle = title
        alertText = text
        showAlert = true
    }

    func flash(_ text: String, for seconds: Double = 2) {
        note = text
        DispatchQueue.main.asyncAfter(deadline: .now() + seconds) { [weak self] in
            if self?.note == text { self?.note = nil }
        }
    }

    // ---------- ROMs ----------

    /// Sort ROM files with arbitrary names by content and store them as
    /// basic.rom, kernal.rom, chargen.rom and 1541.rom; the result is the kind (C64_ROM_…)
    @discardableResult
    private func storeROM(_ url: URL, overwrite: Bool) -> Int {
        // check the size first, so that games in an iCloud folder are not downloaded
        let size = (try? url.resourceValues(forKeys: [.fileSizeKey]))?.fileSize
        if let size, ![4096, 8192, 16384].contains(size) { return Int(C64_ROM_UNKNOWN) }
        guard let data = Emulator.read(url), [4096, 8192, 16384].contains(data.count) else { return Int(C64_ROM_UNKNOWN) }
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
        case C64_ROM_DRIVE1541: put(data, "1541.rom")
        default: break
        }
        return kind
    }

    /// Looks for the user's ROM files, the running C64 goes on
    func findROMs() {
        var found = Emulator.files(in: Emulator.romDir, depth: 1) + Emulator.files(in: Emulator.documents, depth: 1)
        if let f = libraryFolder { found += Emulator.files(in: f, depth: 2) }
        for url in found { storeROM(url, overwrite: false) }
        let drive = c64host_load_drive_rom(host, Emulator.romDir.path) == 0
        romStatus = RomStatus.check(in: Emulator.romDir, drive: drive)
        var err = [CChar](repeating: 0, count: 512)
        hasRomFiles = c64host_find_roms(host, Emulator.romDir.path, &err, err.count) == 0
        romError = hasRomFiles ? "" : String(cString: err)
    }

    /// Switches the C64 on with the ROMs of the user's choice
    private func startROMs() {
        if RomSet.saved != .files || c64host_use_roms(host, Int32(C64HOST_ROMS_FILES)) != 0 {
            c64host_use_roms(host, Int32(C64HOST_ROMS_BUILTIN))
        }
        syncROMs()
        if UserDefaults.standard.bool(forKey: "trueDrive"), c64host_set_true_drive(host, 1) == 0 {
            settingDrive = true
            trueDrive = true
            settingDrive = false
        }
        updateRunning()
    }

    /// A save game brings its own ROMs until the next start
    func syncROMs() {
        if let now = RomSet(rawValue: Int(c64host_roms(host))), now != romSet { romSet = now }
    }

    /// The real 1541 takes over when a program needs it, and leaves again with a restart.
    /// That does not change the saved setting
    func syncDrive(tell: Bool = true) {
        let on = c64host_true_drive(host) != 0
        guard on != trueDrive else { return }
        settingDrive = true
        trueDrive = on
        settingDrive = false
        if on && tell { flash("This program needs the real 1541 floppy") }
    }

    /// Other ROMs would switch the C64 off: something is running
    var isInGame: Bool { inGame }

    /// A restart can start the running program again: not after a save game,
    /// and a file from outside may not be readable any more
    var willRestart: Bool { started.map { FileManager.default.isReadableFile(atPath: $0.path) } ?? false }

    /// Other ROMs: the C64 is switched off and on, a game starts again if possible
    func choose(_ set: RomSet) {
        guard set == .builtin || hasRomFiles else { return }
        RomSet.saved = set
        if demo { return leaveDemo() }
        let url = willRestart ? started : nil, standard = video
        reset()
        startROMs()
        if let url { open(url, video: standard) }
    }

    // ---------- Demo ----------

    func startDemo() {
        ejectDisk()
        tune = nil
        c64host_load_demo(host)
        started = nil
        inGame = false
        syncVideo()
        joystickModeBefore = joystickMode
        demo = true
        joystickMode = true
        title = "Demo"
        gameChanged("")
        screen?.resetAutoBorder()
        updateRunning()
        flash("“Leave Demo” is in the menu")
    }

    /// Back to the C64
    func leaveDemo() {
        guard demo else { return }
        demo = false
        joystickMode = joystickModeBefore
        title = ""
        gameChanged("")
        screen?.resetAutoBorder()
        startROMs()
    }

    /// From the menu: a running program would be lost
    func askForDemo() {
        confirmation = Confirmation(title: "Start the Demo?",
                                    text: "The C64 is switched off. Save your game first if you want to keep it.",
                                    button: "Start Demo") { [weak self] in self?.startDemo() }
    }

    /// Files chosen by the user. The answer: whether the C64 can now start with
    /// them (nil = no file for the C64 itself), and a message if something is missing
    func importROMs(_ urls: [URL]) -> (complete: Bool?, message: String?) {
        var kinds: Set<Int> = []
        for url in urls {
            let access = url.startAccessingSecurityScopedResource()
            kinds.insert(storeROM(url, overwrite: true))
            if access { url.stopAccessingSecurityScopedResource() }
        }
        findROMs()
        kinds.remove(Int(C64_ROM_UNKNOWN))
        if kinds.isEmpty { return (nil, "No ROM file of the C64 or the 1541 was recognized.") }
        if kinds == [Int(C64_ROM_DRIVE1541)] { return (nil, nil) }
        if hasRomFiles { return (true, nil) }
        let missing = romStatus.filter { !$0.ok && !$0.optional }.map(\.title).joined(separator: ", ")
        return (false, missing.isEmpty ? romError : "Still missing: \(missing)")
    }

    // ---------- Folder in the Files app or iCloud Drive ----------

    /// The chosen folder is kept as a bookmark; access stays open while the app runs
    private func restoreLibraryFolder() {
        guard let data = UserDefaults.standard.data(forKey: "libraryBookmark") else { return }
        var stale = false
        guard let url = try? URL(resolvingBookmarkData: data, bookmarkDataIsStale: &stale) else { return }
        _ = url.startAccessingSecurityScopedResource()
        if stale, let fresh = try? url.bookmarkData() {
            UserDefaults.standard.set(fresh, forKey: "libraryBookmark")
        }
        libraryFolder = url
    }

    /// Folder with ROMs and games, e.g. in iCloud Drive; ROMs found there are taken over
    func chooseLibraryFolder(_ url: URL) {
        libraryFolder?.stopAccessingSecurityScopedResource()
        _ = url.startAccessingSecurityScopedResource()
        guard let data = try? url.bookmarkData() else {
            alert("Can't remember the folder \(url.lastPathComponent)")
            return
        }
        UserDefaults.standard.set(data, forKey: "libraryBookmark")
        libraryFolder = url
        findROMs()
    }

    /// Files in a folder and, up to depth, in its subfolders; iCloud items
    /// that are not on the device yet are requested
    static func files(in dir: URL, depth: Int) -> [URL] {
        let fm = FileManager.default
        guard let items = try? fm.contentsOfDirectory(at: dir, includingPropertiesForKeys: [.isDirectoryKey, .fileSizeKey])
        else { return [] }
        var out: [URL] = []
        for u in items {
            let name = u.lastPathComponent
            if name.hasPrefix("."), name.hasSuffix(".icloud") {         // placeholder of an iCloud file
                let real = dir.appendingPathComponent(String(name.dropFirst().dropLast(7)))
                try? fm.startDownloadingUbiquitousItem(at: real)
                out.append(real)
            } else if name.hasPrefix(".") {
                continue
            } else if (try? u.resourceValues(forKeys: [.isDirectoryKey]))?.isDirectory == true {
                if depth > 1 { out += files(in: u, depth: depth - 1) }
            } else {
                out.append(u)
            }
        }
        return out
    }

    /// Read a file, also from iCloud Drive (waits until it is downloaded)
    static func read(_ url: URL) -> Data? {
        var data: Data?
        var error: NSError?
        NSFileCoordinator().coordinate(readingItemAt: url, options: [], error: &error) { u in
            data = try? Data(contentsOf: u)
        }
        return data ?? (try? Data(contentsOf: url))
    }

    struct GameSection: Identifiable {
        let id: String
        let title: String
        let games: [URL]
    }

    /// Games for the list: on the iPhone (Documents, Games/), in the chosen
    /// folder and the disks the app keeps (Disks/)
    func games() -> [GameSection] {
        func list(_ dir: URL, depth: Int) -> [URL] {
            Emulator.files(in: dir, depth: depth)
                .filter { Emulator.gameTypes.contains($0.pathExtension.lowercased()) }
                .sorted { $0.lastPathComponent.localizedStandardCompare($1.lastPathComponent) == .orderedAscending }
        }
        var sections = [GameSection(id: "phone", title: "On This \(Emulator.device)",
                                    games: list(Emulator.documents, depth: 1) + list(Emulator.gameDir, depth: 2))]
        if let f = libraryFolder {
            sections.append(GameSection(id: "folder", title: f.lastPathComponent, games: list(f, depth: 2)))
        }
        sections.append(GameSection(id: "disks", title: "Disks", games: list(Emulator.diskDir, depth: 1)))
        sections.append(GameSection(id: "tapes", title: "Tapes", games: list(Emulator.tapeDir, depth: 1)))
        return sections
    }

    // ---------- Files ----------

    /// load and start a .prg, insert a .d64 or .t64 (with autostart) or load a snapshot
    func open(_ url: URL, autostart: Bool = true, video standard: VideoStandard? = nil) {
        guard unlocked else {
            waitingFile = url
            return
        }
        leaveDemo()
        if autostart { screen?.resetAutoBorder() }
        let access = url.startAccessingSecurityScopedResource()
        defer { if access { url.stopAccessingSecurityScopedResource() } }
        guard let data = Emulator.read(url) else {
            alert("Can't read \(url.lastPathComponent)")
            return
        }
        let ext = url.pathExtension.lowercased()
        let starts = autostart && ["prg", "d64", "t64"].contains(ext)
        if starts {                                     // c64host switches off and on for it
            tune = nil
            setVideo(standard ?? VideoStandard.of(game: VideoStandard.game(url)))
            started = url
            inGame = true
        }
        switch ext {
        case "prg":
            let rc = data.withUnsafeBytes { raw in
                c64host_load_prg(host, raw.bindMemory(to: UInt8.self).baseAddress, raw.count, 1)
            }
            guard rc == 0 else {
                alert("\(url.lastPathComponent) is too short")
                return
            }
            title = url.lastPathComponent
            gameChanged(url.deletingPathExtension().lastPathComponent)
        case "d64":
            writeBackDisk()
            let rc = data.withUnsafeBytes { raw in
                c64host_insert_disk(host, raw.bindMemory(to: UInt8.self).baseAddress, raw.count,
                                    autostart ? 1 : 0)
            }
            guard rc == 0 else {
                alert("\(url.lastPathComponent) is not a .d64 image",
                      "Expected are 174,848 bytes (35 tracks) or 196,608 bytes (40 tracks).")
                return
            }
            diskURL = localCopy(of: url, data: data, in: Emulator.diskDir)
            if starts { started = diskURL }
            updateTitle(url.lastPathComponent)
            // another side of the same game keeps the control
            if autostart || game.isEmpty { gameChanged(url.deletingPathExtension().lastPathComponent) }
        case "t64":
            let rc = data.withUnsafeBytes { raw in
                c64host_insert_tape(host, raw.bindMemory(to: UInt8.self).baseAddress, raw.count,
                                    autostart ? 1 : 0)
            }
            guard rc == 0 else {
                alert("\(url.lastPathComponent) is not a .t64 tape",
                      "The file has no T64 header or contains no program.")
                return
            }
            let copy = localCopy(of: url, data: data, in: Emulator.tapeDir)     // found again for save games
            if starts { started = copy }
            title = url.lastPathComponent
            if autostart || game.isEmpty { gameChanged(url.deletingPathExtension().lastPathComponent) }
        case "c64snap":
            loadChecked(data, name: url.deletingPathExtension().lastPathComponent)
        case "sid":
            guard let t = SidTune(data: data) else {
                alert("\(url.lastPathComponent) is not a playable SID file")
                return
            }
            t.play(on: host)
            tune = t
            title = t.title
            started = nil
            inGame = false
            syncVideo()
        default:
            alert("Unknown File", "The C64 opens .prg, .d64, .t64, .sid and save games (.c64snap).")
        }
    }

    /// Disks and tapes from outside are copied into the app (Disks/,
    /// Tapes/): SAVE ends up there, and save games find them again
    private func localCopy(of url: URL, data: Data, in dir: URL) -> URL {
        let docs = Emulator.documents.resolvingSymlinksInPath().path
        if url.resolvingSymlinksInPath().path.hasPrefix(docs) { return url }
        let base = url.deletingPathExtension().lastPathComponent, ext = url.pathExtension
        var dst = dir.appendingPathComponent(url.lastPathComponent)
        var n = 2
        while FileManager.default.fileExists(atPath: dst.path) {
            if (try? Data(contentsOf: dst)) == data { return dst }    // same file
            dst = dir.appendingPathComponent("\(base) \(n).\(ext)")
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

    /// After SAVE write the image back to its file, report errors
    func writeBackDisk() {
        switch c64host_disk_event(host) {
        case -1: alert("Disk Full", "The program was not saved.")
        case -2: alert("Invalid File Name", "The name must not be empty or contain * ? :")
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
            alert("Can't write \(url.lastPathComponent)", error.localizedDescription)
        }
    }

    func newDisk(named raw: String) {
        let name = raw.uppercased().filter { $0.isASCII && ($0.isLetter || $0.isNumber || " -.".contains($0)) }
        let label = name.isEmpty ? "NEW" : String(name.prefix(16))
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
        flash("Blank disk inserted")
    }

    func ejectDisk() {
        writeBackDisk()
        c64host_eject_disk(host)
        diskURL = nil
        title = ""
    }

    // ---------- Snapshots ----------

    func quickSave() {
        do {
            try makeDemoFolder()
            try SaveGames.save(host: host, to: quickSaveURL, picture: false)
            flash("Quick saved")
        } catch {
            alert("Can't Save the Game", error.localizedDescription)
        }
    }

    func quickLoad() {
        guard let data = try? Data(contentsOf: quickSaveURL) else {
            alert("Nothing quick saved yet", "Choose “Quick Save” first.")
            return
        }
        loadChecked(data)
    }

    /// Suggested name for "Save Game": song, disk file or program, with date and time
    var saveName: String {
        SaveGames.suggestedName(for: tune?.title ?? SaveGames.gameName(title: title))
    }

    private func makeDemoFolder() throws {
        if demo { try FileManager.default.createDirectory(at: savesURL, withIntermediateDirectories: true) }
    }

    /// Save game with name and screen picture in Saves/
    func saveGame(named name: String) {
        let url = SaveGames.newURL(for: name, in: savesURL)
        do {
            try makeDemoFolder()
            try SaveGames.save(host: host, to: url, picture: true)
            flash("Saved: \(url.deletingPathExtension().lastPathComponent)")
        } catch {
            alert("Can't Save the Game", error.localizedDescription)
        }
    }

    func savedGames() -> [SaveGame] {
        // the demo's quick save is in the same folder; the C64's own is not
        SaveGames.list(in: savesURL, host: host).filter { !demo || $0.url != quickSaveURL }
    }

    func loadGame(_ game: SaveGame) {
        guard let data = try? Data(contentsOf: game.url) else {
            alert("Can't read \(game.name)")
            return
        }
        loadChecked(data, name: game.name)
    }

    func deleteGame(_ game: SaveGame) {
        SaveGames.delete(game)
    }

    /// Check before loading: refuse unloadable snapshots, insert a missing
    /// disk or tape if it is on the iPhone (Disks/, Tapes/, Games/, Documents)
    /// or in the chosen folder, ask before loading despite warnings
    func loadChecked(_ data: Data, name: String = "") {
        var check = SnapshotCheck(host: host, data: data)
        if let r = check.refusal {
            alert(r.title, r.text)
            return
        }
        if check.diskMissing {
            // games started from the list stay in Games/, only disks from outside are copied to Disks/
            var disks = Emulator.files(in: Emulator.diskDir, depth: 1) + Emulator.files(in: Emulator.gameDir, depth: 2)
                + Emulator.files(in: Emulator.documents, depth: 1)
            if let f = libraryFolder { disks += Emulator.files(in: f, depth: 2) }
            if let disk = check.findDisk(in: disks, read: Emulator.read) {
                open(disk, autostart: false)
                check = SnapshotCheck(host: host, data: data)
            }
        }
        if check.tapeMissing {
            var tapes = Emulator.files(in: Emulator.tapeDir, depth: 1) + Emulator.files(in: Emulator.gameDir, depth: 2)
                + Emulator.files(in: Emulator.documents, depth: 1)
            if let f = libraryFolder { tapes += Emulator.files(in: f, depth: 2) }
            if let tape = check.findTape(in: tapes, read: Emulator.read) {
                open(tape, autostart: false)
                check = SnapshotCheck(host: host, data: data)
            }
        }
        let note = check.note
        // the game (for its joystick control) is the disk, without it the save game
        let missing = check.diskMissing || check.tapeMissing
        let load: () -> Void = { [weak self] in
            self?.loadSnapshot(data, name: name, otherGame: missing, note: note)
        }
        if check.warnings.isEmpty {
            load()
        } else {
            confirmation = Confirmation(title: "Load the Save Game Anyway?",
                                        text: check.warnings.joined(separator: "\n\n"),
                                        button: "Load Anyway", action: load)
        }
    }

    private func loadSnapshot(_ data: Data, name: String, otherGame: Bool, note: String?) {
        screen?.resetAutoBorder()
        let rc = data.withUnsafeBytes { raw in
            c64host_snapshot_load(host, raw.bindMemory(to: UInt8.self).baseAddress, raw.count)
        }
        if rc == 0 {
            syncDrive(tell: false)              // a snapshot may switch the real 1541 on
            syncROMs()
            syncVideo()
            started = nil
            inGame = true
            // its disk may have been inserted just now
            if !demo, !otherGame, let disk = diskURL {
                gameChanged(disk.deletingPathExtension().lastPathComponent)
            } else if !demo, otherGame || game.isEmpty, !name.isEmpty {
                gameChanged(SaveGames.gameName(name))
            }
            flash(note.map { "Save game loaded (\($0))" } ?? "Save game loaded")
        } else {
            alert("Save Game Doesn't Fit", "It comes from a different version of the emulator.")
        }
    }

    // ---------- Keys ----------

    /// Press and release a key (on-screen keyboard); c64host holds it long enough
    func tap(_ key: Int32) {
        guard key >= 0 else { return }
        c64host_key(host, Emulator.tapID, key, 1)
        c64host_key(host, Emulator.tapID, key, 0)
        releaseLatches()
    }

    /// Key bar key: can be held down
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
        started = nil
        inGame = false
        screen?.resetAutoBorder()
        c64host_reset(host)
        syncROMs()
    }

    /// Switch the song of the SID file (delta = +1 or -1)
    func switchSong(_ delta: Int) {
        guard var t = tune else { return }
        t.song = (t.song - 1 + delta + t.songs) % t.songs + 1
        t.play(on: host)
        tune = t
        title = t.title
    }

    // ---------- Foreground and background ----------

    func setActive(_ active: Bool) {
        self.active = active
        if !active {
            writeBackDisk()
            screen?.releaseAll()
            joystick.releaseTouch()
        }
        updateRunning()
    }

    /// The machine runs in the foreground: the demo always, the C64 in the App
    /// Store version only with trial or purchase
    private func updateRunning() {
        let run = active && (demo || unlocked)
        if run { audio.start() } else { audio.pause() }
        UIApplication.shared.isIdleTimerDisabled = run
    }
}

/// One of the user's ROM files and whether it is in place
struct RomStatus: Identifiable {
    let id: String          // file name in roms/
    let title: String
    let ok: Bool
    var optional = false

    /// drive: the 1541's ROM is there, as one file or as the two chips
    static func check(in dir: URL, drive: Bool) -> [RomStatus] {
        func ok(_ file: String, _ size: Int) -> Bool {
            let attrs = try? FileManager.default.attributesOfItem(atPath: dir.appendingPathComponent(file).path)
            return (attrs?[.size] as? NSNumber)?.intValue == size
        }
        return [RomStatus(id: "basic.rom", title: "BASIC", ok: ok("basic.rom", 8192)),
                RomStatus(id: "kernal.rom", title: "KERNAL", ok: ok("kernal.rom", 8192)),
                RomStatus(id: "chargen.rom", title: "Character set (CHARGEN)", ok: ok("chargen.rom", 4096)),
                RomStatus(id: "1541.rom", title: "1541 floppy (optional)", ok: drive, optional: true)]
    }
}
