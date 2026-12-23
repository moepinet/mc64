// C64App.swift – the C64 as an iOS app (SwiftUI).

import SwiftUI
import UniformTypeIdentifiers

@main
struct C64App: App {
    @StateObject private var emu = Emulator()
    @StateObject private var shop = Shop()
    @Environment(\.scenePhase) private var phase

    var body: some Scene {
        WindowGroup {
            Group {
                if emu.demo {
                    MainView()
                } else if !emu.romsLoaded {
                    RomSetupView()
                } else if shop.access.isOpen {
                    MainView()
                } else if shop.access == .checking {
                    Color.black.ignoresSafeArea()
                } else {
                    ShopView()
                }
            }
            .onChange(of: shop.access, initial: true) { _, access in emu.unlocked = access.isOpen }
            .environmentObject(emu)
            .environmentObject(shop)
            .preferredColorScheme(.dark)
            .onOpenURL { emu.open($0) }
            .alert(emu.alertTitle, isPresented: $emu.showAlert) {
                Button("OK", role: .cancel) {}
            } message: {
                Text(emu.alertText)
            }
        }
        .onChange(of: phase) { _, newPhase in
            emu.setActive(newPhase == .active)
            if newPhase == .active { Task { await shop.refresh() } }
        }
    }
}

struct MainView: View {
    @EnvironmentObject var emu: Emulator
    @EnvironmentObject var shop: Shop
    @State private var importing = false
    @State private var importMode = ImportMode.start
    @State private var askDiskName = false
    @State private var diskName = ""
    @State private var askSaveName = false
    @State private var saveName = ""
    @State private var showSaveGames = false
    @State private var showGames = false
    @State private var showShop = false
    @State private var showAbout = false

    enum ImportMode { case start, insert, roms }

    @State private var fold: FoldInfo?
    /// Large screen (iPad, the iPhone Duo's inner one)
    @State private var roomy = false
    /// The screen has space for the key bar, it always stays (large screens and
    /// the closed iPhone Duo, which is less wide than other iPhones when turned)
    @State private var barStays = false
    @State private var screen = CGSize.zero
    /// Side of a camera beside the keys (iPhone Duo turned to the right)
    @State private var lowCamera: HorizontalEdge?

    /// The closed iPhone Duo (466 × 678 pt, no other iPhone is that short): the
    /// edge at the hinge, which a phone case may cover (half a character on the
    /// real one), is kept free. The hinge is on the left; with the phone turned
    /// it is at the top if the camera is at the bottom. At the bottom the
    /// system's margin is enough. The setting "Shift Left Edge" makes the screen
    /// 5 pt narrower; that alone still hides part of the first character.
    static func caseEdge(screen: CGSize, lowCamera: Bool) -> Edge.Set {
        let short = min(screen.width, screen.height), long = max(screen.width, screen.height)
        guard short >= duoShortSide, short < 480, long < 700 else { return [] }
        if screen.width < screen.height { return .leading }
        return lowCamera ? .top : []
    }
    /// Wider than all other iPhones (440 pt), with room for the shifted edge (461 of 466 pt)
    private static let duoShortSide: CGFloat = 446
    private static let caseMargin: CGFloat = 10     // 1.6 mm
    private var maxStick: CGFloat { roomy ? StickView.comfortable : 150 }

    var body: some View {
        GeometryReader { geo in
            layout(in: geo.size, insets: geo.safeAreaInsets)
                .frame(width: geo.size.width, height: geo.size.height, alignment: .top)
        }
        .padding(MainView.caseEdge(screen: screen, lowCamera: lowCamera != nil), MainView.caseMargin)
        .background(FoldProbe { fold = $0 })
        .background(CameraProbe { lowCamera = $0 }.ignoresSafeArea())
        .background(Color.clear
            .onGeometryChange(for: CGSize.self) { $0.size } action: { size in
                screen = size
                roomy = min(size.width, size.height) >= 560
                barStays = min(size.width, size.height) >= MainView.duoShortSide
                emu.hideKeyBarPeek()
            }
            .ignoresSafeArea())
        // swiping up at the bottom shows the key bar first, then leaves the app
        .defersSystemGestures(on: emu.joystickMode && !barStays ? .bottom : [])
        .onChange(of: fold) { _, f in
            // switched to the laptop posture: keyboard into the lower half
            if let f, f.horizontal, !emu.joystickMode { emu.showKeyboard(true) }
        }
        .background(Color.black)
        .fileImporter(isPresented: $importing, allowedContentTypes: [.item],
                      allowsMultipleSelection: importMode == .roms) { result in
            guard case .success(let urls) = result else { return }
            switch importMode {
            case .start: if let u = urls.first { emu.open(u, autostart: true) }
            case .insert: if let u = urls.first { emu.open(u, autostart: false) }
            case .roms: emu.importROMs(urls)
            }
        }
        .alert("Blank Disk", isPresented: $askDiskName) {
            TextField("Name", text: $diskName)
            Button("Create") { emu.newDisk(named: diskName) }
            Button("Cancel", role: .cancel) {}
        } message: {
            Text("SAVE \"NAME\",8 then saves onto it.")
        }
        .alert("Save Game", isPresented: $askSaveName) {
            TextField("Name", text: $saveName)
            Button("Save") { emu.saveGame(named: saveName) }
            Button("Cancel", role: .cancel) {}
        } message: {
            Text("Saves the whole machine, with a picture of the screen.")
        }
        .alert(emu.confirmation?.title ?? "", isPresented: Binding(
            get: { emu.confirmation != nil }, set: { if !$0 { emu.confirmation = nil } }),
               presenting: emu.confirmation) { c in
            Button(c.button) { c.action() }
            Button("Cancel", role: .cancel) {}
        } message: { c in
            Text(c.text)
        }
        .sheet(isPresented: $showSaveGames) {
            SaveGameList().environmentObject(emu)
        }
        .sheet(isPresented: $showGames) {
            GameList().environmentObject(emu)
        }
        .sheet(isPresented: $showShop) {
            ShopView(asSheet: true).environmentObject(emu).environmentObject(shop)
        }
        .sheet(isPresented: $showAbout) {
            AboutView().environmentObject(shop)
        }
    }

    /// Layout depending on device and posture. On the iPhone Duo the fold stays
    /// free: half open like a laptop, the whole picture on top, below it the
    /// key bar and iPhone keyboard (or joystick and key bar); like a book, the picture
    /// on the left, the controls on the right. Otherwise the layout with the
    /// larger picture wins. In joystick mode in landscape: stick and fire
    /// in narrow columns left and right of the picture, the key bar below.
    @ViewBuilder
    private func layout(in size: CGSize, insets: EdgeInsets) -> some View {
        let bottomInset = insets.bottom
        let edges = controlEdges(insets)
        let aspect = emu.shownBorder.aspect
        let joy = emu.joystickMode
        let oneRow = size.width >= KeyBar<EmptyView>.oneRowWidth
        let padHeight: CGFloat = 170
        let barBelow: CGFloat = joy ? padHeight : (oneRow ? 38 + 8 : 2 * 38 + 12)
        let sideWidth = joy ? 2 * max(120, size.width * 0.15) : min(380, size.width * 0.34)
        let imageBeside = min(size.width - sideWidth, size.height * aspect)
        let imageBelow = min(size.width, (size.height - barBelow) * aspect)

        if let f = fold, f.horizontal, f.frame.minY > 120 {
            // the space between fold and iPhone keyboard determines the height of the controls
            let keyboard = joy ? 0 : max(0, emu.keyboardHeight - bottomInset)
            let free = size.height - f.frame.maxY - keyboard
            VStack(spacing: 0) {
                screenArea.frame(height: f.frame.minY)
                Color.black.frame(height: f.frame.height)
                if joy {
                    joystickAndKeys(width: size.width, height: max(140, free))
                        .ignoresSafeArea(.container, edges: edges)
                } else {
                    controls()
                        .environment(\.keyHeight, min(56, max(28, free - 2 * KeyBar<EmptyView>.spacing)))
                        .ignoresSafeArea(.container, edges: edges)
                    Spacer(minLength: 0)
                }
            }
            .ignoresSafeArea(.keyboard)
        } else if let f = fold, !f.horizontal, f.frame.minX > 120 {
            HStack(spacing: 0) {
                screenArea.frame(width: f.frame.minX)
                Color.black.frame(width: f.frame.width)
                controls(twoRows: true, padHeight: min(280, size.height * 0.5))
                    .environment(\.keyHeight, 64)
                    .ignoresSafeArea(.container, edges: .trailing)
                    .frame(maxHeight: .infinity, alignment: .bottom)
            }
        } else if joy && size.width > size.height {
            joystickBeside(in: size, aspect: aspect, insets: insets)
        } else if imageBeside > imageBelow * 1.05 {
            HStack(spacing: 0) {
                screenArea
                controls(twoRows: true)
                    .environment(\.keyHeight, 44)
                    .frame(width: sideWidth)
                    .frame(maxHeight: .infinity, alignment: .bottom)
            }
        } else {
            // controls below; larger when there is plenty of space (portrait)
            // the controls also use the width beside the safe area
            let width = size.width + (edges.contains(.trailing) ? insets.trailing : 0)
                + (edges.contains(.leading) ? insets.leading : 0)
            let below = size.height - min(size.width, size.height * aspect) / aspect
            let spare = size.height - imageBelow / aspect - barBelow
            VStack(spacing: 0) {
                screenArea
                Group {
                    if joy && below >= 280 {
                        joystickAndKeys(width: width, height: min(340, below))
                    } else {
                        controls(padHeight: min(240, padHeight + max(0, spare) * 0.5))
                            .environment(\.keyHeight, spare > 160 ? 46 : 38)
                    }
                }
                .ignoresSafeArea(.container, edges: edges)
            }
        }
    }

    /// The controls use the full width, also below the strip with the clock and
    /// the camera. Two margins stay free: the one with the camera when it is at
    /// the bottom (iPhone Duo turned to the right), and a narrow one on the left,
    /// which can only be a phone case (iPhone Duo, "Shift Left Edge").
    private func controlEdges(_ insets: EdgeInsets) -> Edge.Set {
        var edges: Edge.Set = .horizontal
        if let side = lowCamera { edges.remove(side == .trailing ? .trailing : .leading) }
        if insets.leading > 0 && insets.leading < 24 { edges.remove(.leading) }
        return edges
    }

    /// Joystick below the picture (portrait, or the laptop posture below the
    /// fold): fire and stick, the whole key bar always at the bottom, in two rows
    private func joystickAndKeys(width: CGFloat, height: CGFloat) -> some View {
        let keyHeight = min(50, max(30, height * 0.13))
        let pads = height - 2 * keyHeight - 3 * KeyBar<EmptyView>.spacing
        let side = min(236, width * 0.4)
        return VStack(spacing: 0) {
            sides {
                FireButtons(size: min(140, max(40, (pads - 24) / 1.9)))
                    .frame(width: side)
                    .frame(maxHeight: .infinity)
            } stick: {
                DirectionPad(size: min(maxStick, side - 8, max(40, pads - 24)))
                    .padding(6)
                    .frame(width: emu.stickMode == .swipe ? width / 2 : side)
                    .frame(maxHeight: .infinity)
            }
            .frame(height: pads)
            .background(Color(white: 0.12))
            KeyBar(twoRows: true, gameKeys: true) { menu }
                .environment(\.keyHeight, keyHeight)
        }
    }

    /// Joystick in landscape: stick and fire in narrow columns beside the
    /// picture (or over it, "Maximize Picture"), the key bar below. A handle
    /// above the bar hides it: then the picture takes the full height down to
    /// the screen edge, and swiping up at the bottom shows the bar over the
    /// picture until the game goes on. With enough space the bar always stays.
    @ViewBuilder
    private func joystickBeside(in size: CGSize, aspect: CGFloat, insets: EdgeInsets) -> some View {
        let bottomInset = insets.bottom
        let edges = controlEdges(insets)
        let keyHeight: CGFloat = size.height < 500 ? 38 : 44
        let bar = keyHeight + 2 * KeyBar<EmptyView>.spacing
        // columns only as wide as their controls (small screens: larger picture);
        // space left over beside the picture is split in the same ratio
        let small = size.width < 700
        let fireCol: CGFloat = small ? 72 : 80, stickCol: CGFloat = small ? 100 : 150
        let leftCol = emu.fireOnLeft ? fireCol : stickCol
        let hidden = emu.keyBarHidden && !barStays
        // bar hidden: down to the screen edge (behind the home indicator)
        let height = max(1, hidden ? size.height + bottomInset : size.height - bar)
        let swipe = emu.stickMode == .swipe
        VStack(spacing: 0) {
            ZStack(alignment: .bottom) {
                if emu.bigPicture {
                    // picture as large as possible; the space left beside it is split
                    // between fire (narrow) and stick (wide), so both fit beside the
                    // picture where they can; otherwise they lie over its edges
                    let fireSize: CGFloat = 84, stickSize = min(130, maxStick), fireArea = fireSize + 20
                    let picW = min(size.width, height * aspect)
                    let gap = max(0, size.width - picW)
                    let left = gap * leftCol / (fireCol + stickCol)
                    let right = gap - left
                    let stickArea = max(emu.fireOnLeft ? right : left, stickSize + 16)
                    HStack(spacing: 0) {
                        Color.clear.frame(width: left)
                        screenArea.frame(width: picW)
                        Color.clear.frame(width: right)
                    }
                    sides {
                        FireButtons(size: fireSize)
                            .opacity(0.6)
                            .frame(width: max(emu.fireOnLeft ? left : right, fireArea))
                    } stick: {
                        if !swipe { StickView(size: stickSize).opacity(0.6).frame(width: stickArea) }
                    }
                    .padding(.bottom, hidden ? bottomInset + bar + 4 : 16)
                } else {
                    let picW = max(0, min(size.width - fireCol - stickCol, height * aspect))
                    let left = (size.width - picW) * leftCol / (fireCol + stickCol)
                    HStack(spacing: 0) {
                        padColumn(fire: emu.fireOnLeft, width: left)
                        screenArea
                        padColumn(fire: !emu.fireOnLeft, width: size.width - picW - left)
                    }
                }
                if swipe {
                    // almost the whole side of the stick, also over the picture
                    sides {
                        Color.clear.frame(width: 1, height: 1)
                    } stick: {
                        SwipePad().frame(width: size.width * 0.45)
                    }
                    .padding(6)
                    .padding(.bottom, hidden ? bottomInset : 0)
                }
                if !barStays {
                    VStack(spacing: 0) {
                        KeyBarHandle()
                        if emu.keyBarPeek { landscapeKeyBar(keyHeight, edges) }
                    }
                    .padding(.bottom, hidden ? bottomInset : 0)
                }
            }
            .frame(height: height)
            if !hidden { landscapeKeyBar(keyHeight, edges) }
        }
        .ignoresSafeArea(.container, edges: hidden ? .bottom : [])
    }

    private func landscapeKeyBar(_ keyHeight: CGFloat, _ edges: Edge.Set) -> some View {
        KeyBar(gameKeys: true) { menu }
            .environment(\.keyHeight, keyHeight)
            .ignoresSafeArea(.container, edges: edges)
    }

    /// Fire at one edge, stick at the other, as chosen (left- or right-handed)
    private func sides(@ViewBuilder fire: () -> some View, @ViewBuilder stick: () -> some View) -> some View {
        HStack(alignment: .bottom, spacing: 0) {
            if emu.fireOnLeft { fire() } else { stick() }
            Spacer(minLength: 0)
            if emu.fireOnLeft { stick() } else { fire() }
        }
    }

    /// Narrow column beside the picture: only the stick (nothing when swiping,
    /// the swipe area is larger) or only the fire buttons, vertically centered
    @ViewBuilder
    private func padColumn(fire: Bool, width: CGFloat) -> some View {
        Group {
            if fire {
                FireButtons(size: max(40, min(84, width - 12)))
            } else if emu.stickMode == .swipe {
                Color.clear
            } else {
                StickView(size: max(40, min(maxStick, width - 12)))
            }
        }
        .frame(width: width)
        .frame(maxHeight: .infinity)
        .background(Color(white: 0.12))
    }

    private var screenArea: some View {
        ZStack(alignment: .top) {
            ScreenRepresentable(emulator: emu)
                .aspectRatio(emu.shownBorder.aspect, contentMode: .fit)
                .frame(maxWidth: .infinity, maxHeight: .infinity)
            if let note = emu.note {
                Text(note)
                    .font(.footnote)
                    .padding(.horizontal, 12)
                    .padding(.vertical, 6)
                    .background(.thinMaterial, in: Capsule())
                    .padding(.top, 8)
            }
        }
    }

    @ViewBuilder
    private func controls(twoRows: Bool = false, padHeight: CGFloat = 170) -> some View {
        if emu.joystickMode {
            JoystickRow(height: padHeight, maxStick: maxStick) { menu }
        } else {
            KeyBar(twoRows: twoRows) { menu }
        }
    }

    private var menu: some View {
        Menu {
            Section(emu.title.isEmpty ? "C64" : emu.title) {
                Button(emu.keyboardShown ? "Hide Keyboard" : "Show Keyboard",
                       systemImage: "keyboard") { emu.toggleKeyboard() }
                Button("RESTORE", systemImage: "arrow.uturn.backward.circle") {
                    emu.restore(true)
                    emu.restore(false)
                }
            }
            if emu.demo {
                Button("Leave Demo", systemImage: "xmark.circle") { emu.leaveDemo() }
            } else {
            Button("Games …", systemImage: "square.grid.2x2") { showGames = true }
            Button("Open and Start …", systemImage: "play.circle") { start(.start) }
            Button("Insert Disk …", systemImage: "opticaldisc") { start(.insert) }
            Button("New Blank Disk …", systemImage: "plus.circle") {
                diskName = ""
                askDiskName = true
            }
            Button("Eject Disk", systemImage: "eject") { emu.ejectDisk() }
            }
            if emu.tune != nil {
                Divider()
                Button("Next Tune", systemImage: "forward") { emu.switchSong(1) }
                Button("Previous Tune", systemImage: "backward") { emu.switchSong(-1) }
            }
            Section("Saved Games") {
                Button("Save Game …", systemImage: "square.and.arrow.down.on.square") {
                    saveName = emu.saveName
                    askSaveName = true
                }
                Button("Load Saved Game", systemImage: "list.bullet.rectangle") { showSaveGames = true }
                Button("Quick Save", systemImage: "square.and.arrow.down") { emu.quickSave() }
                Button("Quick Load", systemImage: "square.and.arrow.up") { emu.quickLoad() }
            }
            Button("Paste Text (Typed)", systemImage: "doc.on.clipboard") { emu.paste() }
            Toggle("On-Screen Joystick", systemImage: "gamecontroller", isOn: $emu.joystickMode)
            Picker(selection: Binding(get: { emu.stickMode }, set: { emu.choose($0) })) {
                ForEach(StickMode.allCases, id: \.self) { Text($0.title).tag($0) }
            } label: {
                Label("Joystick Control", systemImage: "hand.draw")
            }
            .pickerStyle(.menu)
            if emu.stickMode == .swipe {
                Picker(selection: Binding(get: { emu.swipeSpeed }, set: { emu.choose($0) })) {
                    ForEach(SwipeSpeed.allCases, id: \.self) { Text($0.title).tag($0) }
                } label: {
                    Label("Swipe Speed", systemImage: "speedometer")
                }
                .pickerStyle(.menu)
            }
            if !barStays {
                Toggle("Hide Key Bar", systemImage: "keyboard.chevron.compact.down",
                       isOn: $emu.keyBarHidden)
            }
            Toggle("Maximize Picture (Joystick on Top)", systemImage: "arrow.up.left.and.arrow.down.right",
                   isOn: $emu.bigPicture)
            Toggle("Left-Handed (Fire on the Right)", systemImage: "hand.raised", isOn: $emu.leftHanded)
            Picker("Joystick", selection: $emu.joystickPort) {
                Text("Joystick in Port 1").tag(Int32(1))
                Text("Joystick in Port 2").tag(Int32(2))
            }
            Picker(selection: $emu.mousePort) {
                ForEach(MousePort.allCases, id: \.self) { Text($0.title).tag($0) }
            } label: {
                Label("Mouse", systemImage: "computermouse")
            }
            .pickerStyle(.menu)
            Picker(selection: $emu.sidModel) {
                Text("SID 6581 (Old C64)").tag(Int32(SID_6581))
                Text("SID 8580 (C64C)").tag(Int32(SID_8580))
            } label: {
                Label("SID Chip", systemImage: "waveform")
            }
            .pickerStyle(.menu)
            if !emu.demo {
                Picker(selection: Binding(get: { emu.video }, set: { emu.choose($0) })) {
                    ForEach(VideoStandard.allCases, id: \.self) { Text($0.title).tag($0) }
                } label: {
                    Label("PAL / NTSC", systemImage: "tv")
                }
                .pickerStyle(.menu)
                Toggle("Real 1541 floppy (original speed)", systemImage: "externaldrive", isOn: $emu.trueDrive)
            }
            Picker(selection: $emu.screenFilter) {
                ForEach(ScreenFilter.allCases, id: \.self) { Text($0.title).tag($0) }
            } label: {
                Label("Screen Filter", systemImage: "camera.filters")
            }
            .pickerStyle(.menu)
            Toggle(MixDither.title, systemImage: "checkerboard.rectangle", isOn: $emu.mixDither)
            Picker(selection: $emu.screenBorder) {
                ForEach(ScreenBorder.allCases, id: \.self) { Text($0.title).tag($0) }
            } label: {
                Label("Border", systemImage: "rectangle.dashed")
            }
            .pickerStyle(.menu)
            Button("RUN/STOP + RESTORE", systemImage: "stop.circle") { emu.stopRestore() }
            Button("Reset", systemImage: "power") { emu.reset() }
            Divider()
            if !emu.demo {
                Button("Change ROM Files …", systemImage: "cpu") { start(.roms) }
                Button("Built-in Demo", systemImage: "sparkles.tv") { emu.askForDemo() }
                if case .trial = shop.access {
                    Button("\(shop.status) …", systemImage: "cart") { showShop = true }
                }
            }
            Button("About moepC64 …", systemImage: "info.circle") { showAbout = true }
        } label: {
            MenuCapLabel()
        }
        .menuIndicator(.hidden)
        .accessibilityLabel("Menu")
    }

    private func start(_ mode: ImportMode) {
        importMode = mode
        importing = true
    }
}

/// Start without ROMs: shows which of the three are missing; the user brings
/// their own files, from the Files app or iCloud Drive.
struct RomSetupView: View {
    @EnvironmentObject var emu: Emulator
    @EnvironmentObject var shop: Shop
    @State private var showAbout = false
    @State private var showShop = false
    @State private var importing = false
    @State private var choosingFolder = false

    var body: some View {
        ScrollView {
            VStack(alignment: .leading, spacing: 16) {
                Text("Welcome to moepC64")
                    .font(.title2.bold())
                Button {
                    emu.startDemo()
                } label: {
                    Label("Play the Built-in Demo", systemImage: "play.fill")
                        .frame(maxWidth: .infinity)
                }
                .buttonStyle(.borderedProminent)
                Text("ROM Files Missing")
                    .font(.headline)
                    .padding(.top, 8)
                Text("""
                    The C64 needs three ROM files. They are protected by copyright \
                    and therefore not part of the app. Choose your own files; the names \
                    don't matter, the app recognizes them by their content.
                    """)
                VStack(alignment: .leading, spacing: 8) {
                    ForEach(emu.romStatus) { rom in
                        Label {
                            Text(rom.title) + Text(rom.ok ? "  found" : "  missing").foregroundStyle(.secondary)
                        } icon: {
                            Image(systemName: rom.ok ? "checkmark.circle.fill" : "xmark.circle.fill")
                                .foregroundStyle(rom.ok ? .green : .red)
                        }
                    }
                }
                .padding(12)
                .frame(maxWidth: .infinity, alignment: .leading)
                .background(RoundedRectangle(cornerRadius: 10).fill(Color(white: 0.12)))
                Button {
                    importing = true
                } label: {
                    Label("Choose ROM Files …", systemImage: "doc.badge.plus")
                        .frame(maxWidth: .infinity)
                }
                .buttonStyle(.bordered)
                Button {
                    choosingFolder = true
                } label: {
                    Label("Choose Folder (iCloud Drive, Files) …", systemImage: "folder")
                        .frame(maxWidth: .infinity)
                }
                .buttonStyle(.bordered)
                Text("""
                    Or put them in the Files app under “On My \(Emulator.device) › moepC64”. \
                    A chosen folder is remembered; games in it show up later under “Games …”.
                    """)
                    .font(.footnote)
                    .foregroundStyle(.secondary)
                if Shop.enabled {
                    Text("With your ROM files everything is free for \(Shop.trialDays) days, then the full version "
                         + "is a one-time purchase\(shop.price.isEmpty ? "" : " of \(shop.price)"). The demo is always free.")
                        .font(.footnote)
                        .foregroundStyle(.secondary)
                    Button(shop.access == .full ? "Full Version …" : "Free Trial and Full Version …") { showShop = true }
                }
                HStack {
                    Button("Check Again") { emu.loadROMs() }
                    Spacer()
                    Button("About …") { showAbout = true }
                }
            }
            .padding(24)
            .frame(maxWidth: 520)
            .frame(maxWidth: .infinity)
        }
        .fileImporter(isPresented: $importing, allowedContentTypes: [.item],
                      allowsMultipleSelection: true) { result in
            if case .success(let urls) = result { emu.importROMs(urls) }
        }
        .sheet(isPresented: $showAbout) { AboutView().environmentObject(shop) }
        .sheet(isPresented: $showShop) {
            ShopView(asSheet: true).environmentObject(emu).environmentObject(shop)
        }
        .background(Color.clear.fileImporter(isPresented: $choosingFolder, allowedContentTypes: [.folder]) { result in
            if case .success(let url) = result { emu.chooseLibraryFolder(url) }
        })
    }
}
