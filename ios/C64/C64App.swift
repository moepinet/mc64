// C64App.swift – der C64 als iOS-App (SwiftUI).

import SwiftUI
import UniformTypeIdentifiers

@main
struct C64App: App {
    @StateObject private var emu = Emulator()
    @Environment(\.scenePhase) private var phase

    var body: some Scene {
        WindowGroup {
            Group {
                if emu.romsLoaded {
                    MainView()
                } else {
                    RomSetupView()
                }
            }
            .environmentObject(emu)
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
        }
    }
}

struct MainView: View {
    @EnvironmentObject var emu: Emulator
    @State private var importing = false
    @State private var importMode = ImportMode.start
    @State private var askDiskName = false
    @State private var diskName = ""

    enum ImportMode { case start, insert, roms }

    @State private var fold: FoldInfo?

    var body: some View {
        GeometryReader { geo in
            layout(in: geo.size, bottomInset: geo.safeAreaInsets.bottom)
                .frame(width: geo.size.width, height: geo.size.height, alignment: .top)
        }
        .background(FoldProbe { fold = $0 })
        .onChange(of: fold) { _, f in
            // in die Laptop-Haltung gewechselt: Tastatur in die untere Hälfte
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
        .alert("Leere Diskette", isPresented: $askDiskName) {
            TextField("Name", text: $diskName)
            Button("Anlegen") { emu.newDisk(named: diskName) }
            Button("Abbrechen", role: .cancel) {}
        } message: {
            Text("SAVE \"NAME\",8 speichert dann darauf.")
        }
    }

    /// Anordnung je nach Gerät und Haltung. Beim iPhone Duo bleibt der Knick
    /// frei: halb aufgeklappt wie ein Laptop oben das ganze Bild, unten
    /// Tastenleiste und iPhone-Tastatur (oder der Joystick); wie ein Buch
    /// links Bild, rechts die Bedienung. Sonst gewinnt die Anordnung mit dem
    /// größeren Bild. Im Joystick-Modus im Querformat: Knüppel und Feuer
    /// links und rechts neben dem Bild.
    @ViewBuilder
    private func layout(in size: CGSize, bottomInset: CGFloat) -> some View {
        let aspect = CGFloat(FrameSource.width) / CGFloat(FrameSource.height)
        let joy = emu.joystickMode
        let oneRow = size.width >= KeyBar<EmptyView>.oneRowWidth
        let padHeight: CGFloat = 170
        let barBelow: CGFloat = joy ? padHeight : (oneRow ? 38 + 8 : 2 * 38 + 12)
        let sideWidth = joy ? 2 * max(120, size.width * 0.15) : min(380, size.width * 0.34)
        let imageBeside = min(size.width - sideWidth, size.height * aspect)
        let imageBelow = min(size.width, (size.height - barBelow) * aspect)

        if let f = fold, f.horizontal, f.frame.minY > 120 {
            // Platz zwischen Knick und iPhone-Tastatur bestimmt die Höhe der Bedienung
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
        } else if imageBeside > imageBelow * 1.05 {
            if joy {
                let column = max(120, (size.width - size.height * aspect) / 2)
                HStack(spacing: 0) {
                    sideColumn(fire: emu.fireOnLeft, width: column, height: size.height)
                    screenArea
                    sideColumn(fire: !emu.fireOnLeft, width: column, height: size.height)
                }
            } else {
                HStack(spacing: 0) {
                    screenArea
                    controls(twoRows: true)
                        .environment(\.keyHeight, 44)
                        .frame(width: sideWidth)
                        .frame(maxHeight: .infinity, alignment: .bottom)
                }
            }
        } else {
            // Bedienung darunter; bei viel Platz (Hochformat) größer
            let spare = size.height - imageBelow / aspect - barBelow
            VStack(spacing: 0) {
                screenArea
                controls(padHeight: min(240, padHeight + max(0, spare) * 0.5))
                    .environment(\.keyHeight, spare > 160 ? 46 : 38)
                    .ignoresSafeArea(.container, edges: .horizontal)
            }
        }
    }

    /// Querformat mit Joystick: eine Seite Knüppel (mittig), die andere oben
    /// die Tasten und darunter mittig die beiden Feuerknöpfe
    @ViewBuilder
    private func sideColumn(fire: Bool, width: CGFloat, height: CGFloat) -> some View {
        VStack(spacing: 8) {
            if fire {
                JoystickKeys(columns: 2) { menu }
                    .environment(\.keyHeight, 34)
                Spacer(minLength: 0)
                FireButtons(size: min(width - 24, (height - 3 * 38 - 40) / 1.9))
                Spacer(minLength: 0)
            } else {
                Spacer(minLength: 0)
                StickView(size: min(width - 16, height * 0.6))
                Spacer(minLength: 0)
            }
        }
        .padding(8)
        .frame(width: width)
        .frame(maxHeight: .infinity)
        .background(Color(white: 0.12))
    }

    private var screenArea: some View {
        ZStack(alignment: .top) {
            ScreenRepresentable(emulator: emu)
                .aspectRatio(CGFloat(FrameSource.width) / CGFloat(FrameSource.height), contentMode: .fit)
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
                Button(emu.keyboardShown ? "Tastatur ausblenden" : "Tastatur zeigen",
                       systemImage: "keyboard") { emu.toggleKeyboard() }
                Button("RESTORE", systemImage: "arrow.uturn.backward.circle") {
                    emu.restore(true)
                    emu.restore(false)
                }
            }
            Button("Öffnen und starten …", systemImage: "play.circle") { start(.start) }
            Button("Diskette einlegen …", systemImage: "opticaldisc") { start(.insert) }
            Button("Leere Diskette anlegen …", systemImage: "plus.circle") {
                diskName = ""
                askDiskName = true
            }
            Button("Diskette auswerfen", systemImage: "eject") { emu.ejectDisk() }
            if emu.tune != nil {
                Divider()
                Button("Nächstes Lied", systemImage: "forward") { emu.switchSong(1) }
                Button("Voriges Lied", systemImage: "backward") { emu.switchSong(-1) }
            }
            Divider()
            Button("Spielstand speichern", systemImage: "square.and.arrow.down") { emu.quickSave() }
            Button("Spielstand laden", systemImage: "square.and.arrow.up") { emu.quickLoad() }
            Divider()
            Button("Text einsetzen (tippen)", systemImage: "doc.on.clipboard") { emu.paste() }
            Toggle("Joystick am Bildschirm", systemImage: "gamecontroller", isOn: $emu.joystickMode)
            Toggle("Linkshänder (Feuer rechts)", systemImage: "hand.raised", isOn: $emu.leftHanded)
            Picker("Joystick", selection: $emu.joystickPort) {
                Text("Joystick an Port 1").tag(Int32(1))
                Text("Joystick an Port 2").tag(Int32(2))
            }
            Picker(selection: $emu.sidModel) {
                Text("SID 6581 (alter C64)").tag(Int32(SID_6581))
                Text("SID 8580 (C64C)").tag(Int32(SID_8580))
            } label: {
                Label("SID-Chip", systemImage: "waveform")
            }
            .pickerStyle(.menu)
            Button("RUN/STOP + RESTORE", systemImage: "stop.circle") { emu.stopRestore() }
            Button("Reset (Aus und Ein)", systemImage: "power") { emu.reset() }
            Divider()
            Button("ROM-Dateien neu wählen …", systemImage: "cpu") { start(.roms) }
        } label: {
            MenuCapLabel()
        }
        .menuIndicator(.hidden)
        .accessibilityLabel("Menü")
    }

    private func start(_ mode: ImportMode) {
        importMode = mode
        importing = true
    }
}

/// Erster Start: Der Nutzer bringt seine eigenen ROM-Dateien mit.
struct RomSetupView: View {
    @EnvironmentObject var emu: Emulator
    @State private var importing = false

    var body: some View {
        VStack(alignment: .leading, spacing: 16) {
            Text("ROM-Dateien fehlen")
                .font(.title2.bold())
            Text("""
                Der C64 braucht drei ROM-Dateien: BASIC, KERNAL und den Zeichensatz. \
                Sie sind urheberrechtlich geschützt und deshalb nicht in der App. \
                Wähle deine eigenen Dateien; die Namen sind egal, die App erkennt sie am Inhalt.
                """)
            Text("Alternativ in der Dateien-App unter „Auf meinem iPhone › C64 › roms“ ablegen.")
                .foregroundStyle(.secondary)
            if !emu.romError.isEmpty {
                Text(emu.romError)
                    .font(.footnote)
                    .foregroundStyle(.secondary)
            }
            Button {
                importing = true
            } label: {
                Label("ROM-Dateien wählen …", systemImage: "folder")
                    .frame(maxWidth: .infinity)
            }
            .buttonStyle(.borderedProminent)
            Button("Erneut prüfen") { emu.loadROMs() }
                .frame(maxWidth: .infinity)
        }
        .padding(24)
        .frame(maxWidth: 520)
        .fileImporter(isPresented: $importing, allowedContentTypes: [.item],
                      allowsMultipleSelection: true) { result in
            if case .success(let urls) = result { emu.importROMs(urls) }
        }
    }
}
