// SaveGames.swift – save games: files with preview pictures, the check before
// loading and its warnings (macOS and iOS).
//
// A save game is a snapshot (name.c64snap) plus the screen at saving time
// (name.png). Before loading, c64host_snapshot_check compares its header with
// the running machine: a snapshot from another program version cannot be
// loaded; other ROMs or a missing disk or tape need a confirmation; another
// SID chip is only mentioned. A missing disk is looked for by name and ID, a
// missing tape by the CRC32 of its image, and inserted if found.

import CoreGraphics
import Foundation
import ImageIO

/// Result of the check before loading, with the texts for the dialogs
/// (the app UI is German)
struct SnapshotCheck {
    let flags: Int32
    let info: c64_snapinfo

    init(host: OpaquePointer, data: Data) {
        var i = c64_snapinfo()
        flags = data.withUnsafeBytes { raw in
            c64host_snapshot_check(host, raw.bindMemory(to: UInt8.self).baseAddress, raw.count, &i)
        }
        info = i
    }

    private func has(_ flag: Int) -> Bool { flags & Int32(flag) != 0 }

    var diskMissing: Bool { has(C64SNAP_DISK_MISSING) }
    var diskName: String { SnapshotCheck.string(info.disk_name) }
    var diskID: String { SnapshotCheck.string(info.disk_id) }
    var tapeMissing: Bool { has(C64SNAP_TAPE_MISSING) }
    /// Name for the tape: its first program, else the tape name
    var tapeLabel: String {
        let program = SnapshotCheck.string(info.tape_program)
        return program.isEmpty ? SnapshotCheck.string(info.tape_name) : program
    }

    /// Title and text if the snapshot cannot be loaded at all
    var refusal: (title: String, text: String)? {
        if has(C64SNAP_NOT_SNAPSHOT) {
            return ("Kein Spielstand", "Die Datei ist kein Spielstand dieses Emulators.")
        }
        if has(C64SNAP_INCOMPATIBLE) {
            return ("Spielstand passt nicht",
                    "Er stammt von einer anderen Version des Emulators (Format \(info.version)) "
                    + "und lässt sich mit dieser Version nicht mehr laden.")
        }
        return nil
    }

    /// Warnings that need a confirmation before loading
    var warnings: [String] {
        var w: [String] = []
        if has(C64SNAP_OTHER_ROMS) {
            w.append("Er wurde mit anderen ROM-Dateien gespeichert. Das Programm kann abstürzen.")
        }
        if diskMissing {
            w.append("Die Diskette „\(diskName)“ ist nicht eingelegt. Lädt das Spiel etwas nach, "
                     + "findet es sie nicht.")
        }
        if tapeMissing {
            w.append("Das Band „\(tapeLabel)“ ist nicht eingelegt. Das Spiel läuft meist trotzdem; "
                     + "lädt es etwas vom Band nach, findet es das nicht.")
        }
        if has(C64SNAP_NEEDS_1541) {
            w.append("Er wurde mit der echten 1541 gespeichert, ihr ROM fehlt hier. Er läuft mit dem "
                     + "schnellen Laufwerk weiter; lädt das Spiel mit eigenem Schnelllader nach, hängt es.")
        }
        return w
    }

    /// Note after loading (the SID setting stays as it is)
    var note: String? {
        guard has(C64SNAP_OTHER_SID) else { return nil }
        return info.sid_model == SID_8580 ? "gespeichert mit SID 8580" : "gespeichert mit SID 6581"
    }

    /// Short description for lists: SID chip and disk
    var summary: String {
        if refusal != nil { return "passt nicht zu dieser Version" }
        var parts: [String] = []
        if info.sid_model >= 0 { parts.append(info.sid_model == SID_8580 ? "SID 8580" : "SID 6581") }
        if info.has_disk != 0 { parts.append("Diskette „\(diskName)“") }
        if info.has_tape != 0 { parts.append("Band „\(tapeLabel)“") }
        return parts.joined(separator: " · ")
    }

    /// Saving time from the header (version 1 files have none)
    var date: Date? { info.time > 0 ? Date(timeIntervalSince1970: TimeInterval(info.time)) : nil }

    /// Looks for the snapshot's disk (name and ID) among the .d64 files
    func findDisk(in candidates: [URL]) -> URL? {
        guard info.has_disk != 0 else { return nil }
        for url in candidates where url.pathExtension.lowercased() == "d64" {
            guard let data = try? Data(contentsOf: url) else { continue }
            var name = [CChar](repeating: 0, count: 17), id = [CChar](repeating: 0, count: 3)
            let rc = data.withUnsafeBytes { raw in
                c64host_disk_ident(raw.bindMemory(to: UInt8.self).baseAddress, raw.count, &name, &id)
            }
            if rc == 0, String(cString: name) == diskName, String(cString: id) == diskID { return url }
        }
        return nil
    }

    /// Looks for the snapshot's tape (CRC32 of the image) among the .t64 files
    func findTape(in candidates: [URL], read: (URL) -> Data? = { try? Data(contentsOf: $0) }) -> URL? {
        guard info.has_tape != 0 else { return nil }
        for url in candidates where url.pathExtension.lowercased() == "t64" {
            guard let data = read(url) else { continue }
            var crc: UInt32 = 0
            let rc = data.withUnsafeBytes { raw in
                c64host_tape_ident(raw.bindMemory(to: UInt8.self).baseAddress, raw.count, &crc)
            }
            if rc == 0, crc == info.tape_crc { return url }
        }
        return nil
    }

    private static func string<T>(_ tuple: T) -> String {
        withUnsafeBytes(of: tuple) { raw in
            String(decoding: raw.prefix { $0 != 0 }, as: UTF8.self)
        }
    }
}

/// A save game in the save game folder
struct SaveGame: Identifiable {
    let url: URL
    let name: String
    let date: Date
    let summary: String
    let loadable: Bool
    var id: URL { url }
    var pictureURL: URL { url.deletingPathExtension().appendingPathExtension("png") }
}

enum SaveGames {
    /// All save games in the folder, newest first
    static func list(in dir: URL, host: OpaquePointer) -> [SaveGame] {
        let files = (try? FileManager.default.contentsOfDirectory(
            at: dir, includingPropertiesForKeys: [.contentModificationDateKey])) ?? []
        return files.filter { $0.pathExtension.lowercased() == "c64snap" }.compactMap { url in
            guard let data = try? Data(contentsOf: url) else { return nil }
            let check = SnapshotCheck(host: host, data: data)
            let modified = (try? url.resourceValues(forKeys: [.contentModificationDateKey]))?
                .contentModificationDate ?? Date.distantPast
            return SaveGame(url: url, name: url.deletingPathExtension().lastPathComponent,
                            date: check.date ?? modified, summary: check.summary,
                            loadable: check.refusal == nil)
        }.sorted { $0.date > $1.date }
    }

    /// File name from a name typed by the user
    static func fileName(_ raw: String) -> String {
        let cleaned = raw.trimmingCharacters(in: .whitespacesAndNewlines)
            .filter { !"/\\:*?\"<>|".contains($0) && !$0.isNewline }
        return cleaned.isEmpty ? "Spielstand" : String(cleaned.prefix(60))
    }

    /// Unused file name in the folder (name, name 2, name 3, …)
    static func newURL(for name: String, in dir: URL) -> URL {
        let base = fileName(name)
        var url = dir.appendingPathComponent(base).appendingPathExtension("c64snap")
        var n = 2
        while FileManager.default.fileExists(atPath: url.path) {
            url = dir.appendingPathComponent("\(base) \(n)").appendingPathExtension("c64snap")
            n += 1
        }
        return url
    }

    /// Writes the snapshot and, with picture, the current screen next to it
    static func save(host: OpaquePointer, to url: URL, picture: Bool) throws {
        var len = 0
        guard let p = c64host_snapshot_save(host, &len) else {
            throw CocoaError(.fileWriteUnknown)
        }
        let data = Data(bytes: p, count: len)
        free(p)
        try data.write(to: url, options: .atomic)
        if picture, let image = FrameSource.currentImage(host: host) {
            let png = url.deletingPathExtension().appendingPathExtension("png")
            if let dest = CGImageDestinationCreateWithURL(png as CFURL, "public.png" as CFString, 1, nil) {
                CGImageDestinationAddImage(dest, image, nil)
                CGImageDestinationFinalize(dest)
            }
        }
    }

    static func delete(_ game: SaveGame) {
        try? FileManager.default.removeItem(at: game.url)
        try? FileManager.default.removeItem(at: game.pictureURL)
    }
}
