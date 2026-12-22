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

    var body: some View {
        GeometryReader { geo in
            layout(in: geo.size, bottomInset: geo.safeAreaInsets.bottom)
                .frame(width: geo.size.width, height: geo.size.height, alignment: .top)
        }
        .background(FoldProbe { fold = $0 })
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
    /// key bar and iPhone keyboard (or the joystick); like a book, the picture
    /// on the left, the controls on the right. Otherwise the layout with the
    /// larger picture wins. In joystick mode in landscape: stick and fire
    /// in narrow columns left and right of the picture, the key bar below.
    @ViewBuilder
    private func layout(in size: CGSize, bottomInset: CGFloat) -> some View {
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
                controls(padHeight: min(300, max(140, free)))
                    .environment(\.keyHeight, min(56, max(28, free - 2 * KeyBar<EmptyView>.spacing)))
                    .ignoresSafeArea(.container, edges: .horizontal)
                Spacer(minLength: 0)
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
            joystickBeside(in: size, aspect: aspect, bottomInset: bottomInset)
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
            let spare = size.height - imageBelow / aspect - barBelow
            VStack(spacing: 0) {
                screenArea
                controls(padHeight: min(240, padHeight + max(0, spare) * 0.5))
                    .environment(\.keyHeight, spare > 160 ? 46 : 38)
                    .ignoresSafeArea(.container, edges: .horizontal)
            }
        }
    }

    /// Joystick in landscape: stick and fire in narrow columns beside the
    /// picture, the key bar below. Where hiding the bar makes the picture
    /// larger (normal iPhones), a button at the top of the right column
    /// hides and shows it; hidden, the picture is as large as the height allows.
    @ViewBuilder
    private func joystickBeside(in size: CGSize, aspect: CGFloat, bottomInset: CGFloat) -> some View {
        let keyHeight: CGFloat = size.height < 500 ? 38 : 44
        let bar = keyHeight + 2 * KeyBar<EmptyView>.spacing
        // columns only as wide as their controls (small screens: larger picture);
        // space left over beside the picture is split in the same ratio
        let small = size.width < 700
        let fireCol: CGFloat = small ? 72 : 80, stickCol: CGFloat = small ? 100 : 150
        let leftCol = emu.fireOnLeft ? fireCol : stickCol
        let canHide = (size.height - bar) * aspect < size.width - fireCol - stickCol
        let showBar = !(canHide && emu.keyBarHidden)
        // bar hidden: the picture takes the full height down to the screen edge
        // (behind the home indicator), the columns get what is left
        let colPicW = max(0, min(size.width - fireCol - stickCol,
                                 (showBar ? size.height - bar : size.height + bottomInset) * aspect))
        let colLeft = (size.width - colPicW) * leftCol / (fireCol + stickCol)
        let colRight = size.width - colPicW - colLeft
        if emu.bigPicture {
            // picture as large as possible; the space left beside it is split
            // between fire (narrow) and stick (wide), so both fit beside the
            // picture where they can; otherwise they lie over its edges
            let fireSize: CGFloat = 64, stickSize: CGFloat = 130
            let height = max(1, size.height - bar)
            let picW = min(size.width, height * aspect)
            let gap = max(0, size.width - picW)
            let left = gap * leftCol / (fireCol + stickCol)
            let right = gap - left
            VStack(spacing: 0) {
                ZStack(alignment: .bottom) {
                    HStack(spacing: 0) {
                        Color.clear.frame(width: left)
                        screenArea.frame(width: picW)
                        Color.clear.frame(width: right)
                    }
                    HStack(alignment: .bottom, spacing: 0) {
                        padOverlay(fire: emu.fireOnLeft, size: emu.fireOnLeft ? fireSize : stickSize)
                            .frame(width: max(left, leftCol))
                        Spacer(minLength: 0)
                        padOverlay(fire: !emu.fireOnLeft, size: emu.fireOnLeft ? stickSize : fireSize)
                            .frame(width: max(right, fireCol + stickCol - leftCol))
                    }
                    .padding(.bottom, 16)
                }
                KeyBar(gameKeys: true) { menu }
                    .environment(\.keyHeight, keyHeight)
                    .ignoresSafeArea(.container, edges: .horizontal)
            }
        } else {
        VStack(spacing: 0) {
            HStack(spacing: 0) {
                padColumn(fire: emu.fireOnLeft, width: colLeft)
                screenArea
                padColumn(fire: !emu.fireOnLeft, width: colRight, barToggle: canHide)
            }
            .ignoresSafeArea(.container, edges: showBar ? [] : .bottom)
            if showBar {
                KeyBar(gameKeys: true) { menu }
                    .environment(\.keyHeight, keyHeight)
                    .ignoresSafeArea(.container, edges: .horizontal)
            }
        }
        }
    }

    /// Stick or fire buttons over the picture (large picture), half transparent
    @ViewBuilder
    private func padOverlay(fire: Bool, size: CGFloat) -> some View {
        Group {
            if fire { FireButtons(size: size) } else { StickView(size: size) }
        }
        .opacity(0.6)
    }

    /// Narrow column beside the picture: only the stick or only the fire buttons,
    /// vertically centered
    @ViewBuilder
    private func padColumn(fire: Bool, width: CGFloat, barToggle: Bool = false) -> some View {
        Group {
            if fire {
                FireButtons(size: min(64, width - 16))
            } else {
                StickView(size: min(150, width - 12))
            }
        }
        .frame(width: width)
        .frame(maxHeight: .infinity)
        .overlay(alignment: .top) {
            if barToggle { KeyBarToggle().padding(.top, 8) }
        }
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
            JoystickRow(height: padHeight) { menu }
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
            Divider()
            Button("Save Game …", systemImage: "square.and.arrow.down.on.square") {
                saveName = emu.saveName
                askSaveName = true
            }
            Button("Load Game …", systemImage: "list.bullet.rectangle") { showSaveGames = true }
            Button("Quick Save", systemImage: "square.and.arrow.down") { emu.quickSave() }
            Button("Quick Load", systemImage: "square.and.arrow.up") { emu.quickLoad() }
            Divider()
            Button("Paste Text (Typed)", systemImage: "doc.on.clipboard") { emu.paste() }
            Toggle("On-Screen Joystick", systemImage: "gamecontroller", isOn: $emu.joystickMode)
            Toggle("Maximize Picture (Joystick on Top)", systemImage: "arrow.up.left.and.arrow.down.right",
                   isOn: $emu.bigPicture)
            Toggle("Left-Handed (Fire on the Right)", systemImage: "hand.raised", isOn: $emu.leftHanded)
            Picker("Joystick", selection: $emu.joystickPort) {
                Text("Joystick in Port 1").tag(Int32(1))
                Text("Joystick in Port 2").tag(Int32(2))
            }
            Picker(selection: $emu.sidModel) {
                Text("SID 6581 (Old C64)").tag(Int32(SID_6581))
                Text("SID 8580 (C64C)").tag(Int32(SID_8580))
            } label: {
                Label("SID Chip", systemImage: "waveform")
            }
            .pickerStyle(.menu)
            if !emu.demo {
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
            Button("Reset Button (Memory Kept)", systemImage: "arrow.counterclockwise") { emu.resetButton() }
            Button("Reset (Power Cycle)", systemImage: "power") { emu.reset() }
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
