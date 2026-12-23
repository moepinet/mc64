// RomSet.swift – which ROMs the C64 runs with: the ones built into the app or
// the user's own files (Mac and iPhone app), and the licenses to show for them.

import Foundation

enum RomSet: Int, CaseIterable {
    case builtin, files         // C64HOST_ROMS_BUILTIN, C64HOST_ROMS_FILES

    var title: String {
        switch self {
        case .builtin: return "Built-in ROMs"
        case .files: return "Your Own ROM Files"
        }
    }

    /// The user's choice. nil on the first start: then files that are already
    /// there stay in use, otherwise the C64 starts with the built-in ROMs.
    static var saved: RomSet? {
        get { (UserDefaults.standard.object(forKey: "romSet") as? Int).flatMap(RomSet.init) }
        set { UserDefaults.standard.set(newValue?.rawValue, forKey: "romSet") }
    }
}

/// Shown in the About pages. The notice for BASIC has to go along with the app.
enum Licenses {
    static let builtinROMs = """
        The built-in ROMs were made for this app and are not the C64's original ones. BASIC is \
        Microsoft's BASIC for the 6502 processor (1978), published by Microsoft under the MIT License, \
        with changes for the C64 by Stephan Günther. KERNAL and characters were written anew.
        """

    static let app = "Copyright (c) 2026 Stephan Günther"
    static let basic = "Copyright (c) Microsoft Corporation"

    static let mit = """
        Permission is hereby granted, free of charge, to any person obtaining a copy of this software \
        and associated documentation files (the "Software"), to deal in the Software without \
        restriction, including without limitation the rights to use, copy, modify, merge, publish, \
        distribute, sublicense, and/or sell copies of the Software, and to permit persons to whom the \
        Software is furnished to do so, subject to the following conditions:

        The above copyright notice and this permission notice shall be included in all copies or \
        substantial portions of the Software.

        THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING \
        BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND \
        NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, \
        DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, \
        OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
        """
}
