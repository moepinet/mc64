// SaveGameList.swift – list of the save games: picture, name, date, SID chip
// and disk; tap to load, swipe to delete.

import SwiftUI

struct SaveGameList: View {
    @EnvironmentObject var emu: Emulator
    @Environment(\.dismiss) private var dismiss
    @State private var games: [SaveGame] = []

    var body: some View {
        NavigationStack {
            List {
                if games.isEmpty {
                    Text("Noch keine Spielstände. „Spiel speichern …“ im Menü legt einen an.")
                        .foregroundStyle(.secondary)
                }
                ForEach(games) { game in
                    Button {
                        dismiss()
                        // load after the sheet is gone, so that questions can appear
                        DispatchQueue.main.asyncAfter(deadline: .now() + 0.4) { emu.loadGame(game) }
                    } label: {
                        row(game)
                    }
                    .buttonStyle(.plain)
                    .disabled(!game.loadable)
                }
                .onDelete { offsets in
                    offsets.map { games[$0] }.forEach(emu.deleteGame)
                    games = emu.savedGames()
                }
            }
            .navigationTitle("Spiel laden")
            .navigationBarTitleDisplayMode(.inline)
            .toolbar {
                ToolbarItem(placement: .cancellationAction) {
                    Button("Fertig") { dismiss() }
                }
            }
        }
        .onAppear { games = emu.savedGames() }
    }

    private func row(_ game: SaveGame) -> some View {
        HStack(spacing: 12) {
            picture(game)
                .frame(width: 96, height: 68)
                .clipShape(RoundedRectangle(cornerRadius: 4))
            VStack(alignment: .leading, spacing: 2) {
                Text(game.name).font(.headline)
                Text(game.date.formatted(date: .abbreviated, time: .shortened))
                    .font(.subheadline)
                if !game.summary.isEmpty {
                    Text(game.summary).font(.caption).foregroundStyle(.secondary)
                }
            }
            .foregroundStyle(game.loadable ? .primary : .secondary)
        }
    }

    @ViewBuilder
    private func picture(_ game: SaveGame) -> some View {
        if let image = UIImage(contentsOfFile: game.pictureURL.path) {
            Image(uiImage: image).resizable().interpolation(.none)
        } else {
            Rectangle().fill(Color.gray.opacity(0.3))
        }
    }
}
