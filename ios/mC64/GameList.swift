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
                        No games yet. Put .d64, .t64, .prg or .sid files in the Files app \
                        under “On My \(Emulator.device) › moepC64 › Games” or choose a folder above, \
                        for example in iCloud Drive.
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
            .navigationTitle("Games")
            .navigationBarTitleDisplayMode(.inline)
            .toolbar {
                ToolbarItem(placement: .cancellationAction) {
                    Button("Done") { dismiss() }
                }
                ToolbarItem(placement: .primaryAction) {
                    Button("Choose Folder …", systemImage: "folder.badge.plus") { choosingFolder = true }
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
                Text(ext == "d64" ? "Disk" : ext == "t64" ? "Tape" : ext == "sid" ? "Music" : "Program")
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
