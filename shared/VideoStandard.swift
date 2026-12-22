// VideoStandard.swift – European (PAL) or American (NTSC) C64, remembered for
// each game (macOS and iOS).
//
// The American C64 shows 60 instead of 50 frames per second with fewer lines.
// Games made for one of them can run too fast or slow, flicker or crash on the
// other, and nothing in the file says which one it needs.

import Foundation

enum VideoStandard: Int, CaseIterable {
    case pal = 0, ntsc = 1

    /// Menu title
    var title: String {
        switch self {
        case .pal: return "PAL (Europe, 50 Hz)"
        case .ntsc: return "NTSC (USA, 60 Hz)"
        }
    }

    private static let key = "videoStandards"

    /// Name of a game: its file without extension
    static func game(_ url: URL) -> String { url.deletingPathExtension().lastPathComponent.lowercased() }

    /// The choice made for this game, else the suggested one
    static func of(game: String) -> VideoStandard {
        let all = UserDefaults.standard.dictionary(forKey: key) ?? [:]
        return (all[game] as? Int).flatMap(VideoStandard.init) ?? suggested(for: game)
    }

    static func remember(_ standard: VideoStandard, for game: String) {
        guard !game.isEmpty else { return }
        var all = UserDefaults.standard.dictionary(forKey: key) ?? [:]
        all[game] = standard.rawValue
        UserDefaults.standard.set(all, forKey: key)
    }

    /// Bruce Lee hangs on a PAL C64 after a few falls, on NTSC only rarely
    static func suggested(for game: String) -> VideoStandard {
        ["brucelee", "bruce lee", "bruce_lee"].contains(game) ? .ntsc : .pal
    }
}
