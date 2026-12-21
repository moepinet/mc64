// GameList.swift – games (.d64, .t64, .prg, .sid) on the iPhone, in the chosen
// folder (Files app, iCloud Drive) and the app's disks; tap to load and start.

import SwiftUI
import UniformTypeIdentifiers

struct GameList: View {
    @EnvironmentObject var emu: Emulator
    @Environment(\.dismiss) private var dismiss
    @State private var sections: [Emulator.GameSection] = []
    @State private var choosingFolder = false

    var body: some View {
        NavigationStack {
            List {
                if sections.allSatisfy({ $0.games.isEmpty }) {
                    Text("""
                        Noch keine Spiele. Lege .d64-, .t64-, .prg- oder .sid-Dateien in der Dateien-App \
                        unter „Auf meinem iPhone › moepC64 › Spiele“ ab oder wähle oben einen Ordner, \
                        zum Beispiel in iCloud Drive.
                        """)
                        .foregroundStyle(.secondary)
                }
                ForEach(sections) { section in
                    if !section.games.isEmpty {
                        Section(section.title) {
                            ForEach(section.games, id: \.self) { url in
                                Button { start(url) } label: { row(url) }
                                    .buttonStyle(.plain)
                            }
                        }
                    }
                }
            }
            .navigationTitle("Spiele")
            .navigationBarTitleDisplayMode(.inline)
            .toolbar {
                ToolbarItem(placement: .cancellationAction) {
                    Button("Fertig") { dismiss() }
                }
                ToolbarItem(placement: .primaryAction) {
                    Button("Ordner wählen …", systemImage: "folder.badge.plus") { choosingFolder = true }
                }
            }
            .fileImporter(isPresented: $choosingFolder, allowedContentTypes: [.folder]) { result in
                if case .success(let url) = result {
                    emu.chooseLibraryFolder(url)
                    sections = emu.games()
                }
            }
        }
        .onAppear { sections = emu.games() }
    }

    private func row(_ url: URL) -> some View {
        let ext = url.pathExtension.lowercased()
        return HStack(spacing: 12) {
            Image(systemName: ext == "d64" ? "opticaldisc" : ext == "t64" ? "recordingtape"
                              : ext == "sid" ? "music.note" : "doc")
                .frame(width: 28)
                .foregroundStyle(.secondary)
            VStack(alignment: .leading, spacing: 2) {
                Text(url.deletingPathExtension().lastPathComponent)
                Text(ext == "d64" ? "Diskette" : ext == "t64" ? "Band" : ext == "sid" ? "Musik" : "Programm")
                    .font(.caption)
                    .foregroundStyle(.secondary)
            }
            Spacer(minLength: 0)
        }
        .contentShape(Rectangle())
    }

    private func start(_ url: URL) {
        dismiss()
        // start after the sheet is gone, so that messages can appear
        DispatchQueue.main.asyncAfter(deadline: .now() + 0.4) { emu.open(url, autostart: true) }
    }
}
