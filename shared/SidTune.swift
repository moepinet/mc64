// SidTune.swift – SID music file with song selection (macOS and iOS).

import Foundation

struct SidTune {
    let data: Data
    let info: psid_info
    var song: Int

    init?(data: Data) {
        var i = psid_info()
        let ok = data.withUnsafeBytes { raw in
            psid_parse(raw.bindMemory(to: UInt8.self).baseAddress, raw.count, &i) == 0
        }
        guard ok, i.basic == 0 else { return nil }
        self.data = data
        self.info = i
        self.song = Int(i.start_song)
    }

    var songs: Int { Int(info.songs) }

    private static func string<T>(_ tuple: T) -> String {
        withUnsafeBytes(of: tuple) { raw in
            String(decoding: raw.prefix { $0 != 0 }, as: UTF8.self)
        }
    }

    /// "Krakout – Ben Daglish, Lied 1/22"
    var title: String {
        "\(SidTune.string(info.name)) – \(SidTune.string(info.author)), Lied \(song)/\(songs)"
    }

    /// Start the song on the C64
    @discardableResult
    func play(on host: OpaquePointer) -> Bool {
        data.withUnsafeBytes { raw in
            c64host_play_sid(host, raw.bindMemory(to: UInt8.self).baseAddress, raw.count, Int32(song)) == 0
        }
    }
}
