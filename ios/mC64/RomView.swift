// RomView.swift – the ROMs the C64 runs with: the built-in ones or the user's
// own files, from the Files app or iCloud Drive.

import SwiftUI
import UniformTypeIdentifiers

struct RomView: View {
    @EnvironmentObject var emu: Emulator
    @Environment(\.dismiss) private var dismiss
    @State private var importing = false
    @State private var choosingFolder = false
    @State private var wanted: RomSet?          // waits for the user's confirmation
    @State private var message: String?

    var body: some View {
        NavigationStack {
            List {
                Section {
                    row(.builtin, "Made for this app, no files needed")
                    row(.files, emu.hasRomFiles ? "BASIC, KERNAL and character set found" : "Not complete, see below")
                        .disabled(!emu.hasRomFiles)
                } header: {
                    Text("The C64 Runs With")
                } footer: {
                    Text("""
                        Most programs run the same with both. A change switches the C64 off and on. \
                        A saved game brings the ROMs it was saved with.
                        """)
                }
                Section {
                    ForEach(emu.romStatus) { rom in
                        Label {
                            HStack {
                                Text(rom.title)
                                Spacer()
                                Text(rom.ok ? "found" : "missing").foregroundStyle(.secondary)
                            }
                        } icon: {
                            Image(systemName: rom.ok ? "checkmark.circle.fill" : rom.optional ? "circle.dashed"
                                              : "xmark.circle.fill")
                                .foregroundStyle(rom.ok ? .green : .secondary)
                        }
                    }
                    Button("Choose ROM Files …", systemImage: "doc.badge.plus") { importing = true }
                    Button("Choose Folder (iCloud Drive, Files) …", systemImage: "folder") { choosingFolder = true }
                } header: {
                    Text("Your Own ROM Files")
                } footer: {
                    Text("""
                        The original ROMs are protected by copyright and not part of the app. You can use files \
                        of your own; the names don't matter, the app recognizes them by their content. They can \
                        also be put in the Files app under “On My \(Emulator.device) › moepC64”. The ROM of the \
                        1541 is for “Real 1541 floppy”; without it the drive uses the built-in one.
                        """)
                }
            }
            .navigationTitle("C64 ROMs")
            .navigationBarTitleDisplayMode(.inline)
            .toolbar {
                ToolbarItem(placement: .confirmationAction) { Button("Done") { dismiss() } }
            }
            .fileImporter(isPresented: $importing, allowedContentTypes: [.item], allowsMultipleSelection: true) { result in
                guard case .success(let urls) = result else { return }
                let answer = emu.importROMs(urls)
                message = answer.message
                if answer.complete == true { select(.files) }
            }
            .background(Color.clear.fileImporter(isPresented: $choosingFolder, allowedContentTypes: [.folder]) { result in
                if case .success(let url) = result { emu.chooseLibraryFolder(url) }
            })
            .alert("Switch to the Other ROMs?", isPresented: Binding(get: { wanted != nil }, set: { if !$0 { wanted = nil } }),
                   presenting: wanted) { set in
                Button("Switch") { emu.choose(set) }
                Button("Cancel", role: .cancel) {}
            } message: { _ in
                Text("The C64 is switched off and on\(emu.willRestart ? " and the game starts again" : ""). "
                     + "Save your game first if you want to keep it.")
            }
            .background(Color.clear.alert("ROM Files", isPresented: Binding(get: { message != nil },
                                                                             set: { if !$0 { message = nil } })) {
                Button("OK", role: .cancel) {}
            } message: {
                Text(message ?? "")
            })
        }
        .onAppear {
            emu.findROMs()
            emu.syncROMs()
        }
    }

    private func row(_ set: RomSet, _ detail: String) -> some View {
        Button {
            if set != emu.romSet { select(set) }
        } label: {
            HStack {
                VStack(alignment: .leading, spacing: 2) {
                    Text(set.title)
                    Text(detail).font(.caption).foregroundStyle(.secondary)
                }
                Spacer()
                if set == emu.romSet { Image(systemName: "checkmark").foregroundStyle(.tint) }
            }
            .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .accessibilityAddTraits(set == emu.romSet ? .isSelected : [])
    }

    private func select(_ set: RomSet) {
        if emu.isInGame { wanted = set } else { emu.choose(set) }
    }
}
