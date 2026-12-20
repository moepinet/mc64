// Fold.swift – Lage des Knicks beim iPhone Duo.
//
// UIKit meldet den Knick als "reserved region" der Art .division, und zwar
// während eines Layout-Durchgangs (Apple: für das Layout diese Regionen
// verwenden, nicht die Scharnierwinkel). Eine unsichtbare Ansicht hinter
// dem Inhalt fragt sie ab und meldet sie an SwiftUI. Bei Geräten ohne
// Knick (oder ganz zu-/aufgeklappt) gibt es keine aktive Region.

import SwiftUI
import UIKit

struct FoldInfo: Equatable {
    var frame: CGRect       // im Koordinatensystem des Inhalts
    var horizontal: Bool    // Knick läuft waagrecht (oben/unten)
}

struct FoldProbe: UIViewRepresentable {
    var onChange: (FoldInfo?) -> Void

    func makeUIView(context: Context) -> FoldProbeView {
        let v = FoldProbeView()
        v.isUserInteractionEnabled = false
        v.onChange = onChange
        return v
    }

    func updateUIView(_ uiView: FoldProbeView, context: Context) {
        uiView.onChange = onChange
    }
}

final class FoldProbeView: UIView {
    var onChange: ((FoldInfo?) -> Void)?
    private var reported = false
    private var last: FoldInfo?

    override init(frame: CGRect) {
        super.init(frame: frame)
        if #available(iOS 27.1, *) {
            // Scharnierbewegung nur als Anstoß für einen neuen Layout-Durchgang
            addInteraction(UIHingeInteraction { [weak self] _, _ in self?.setNeedsLayout() })
        }
    }

    required init?(coder: NSCoder) {
        fatalError("init(coder:) wird nicht verwendet")
    }

    override func layoutSubviews() {
        super.layoutSubviews()
        var info: FoldInfo?
        if #available(iOS 27.1, *) {
            if let r = reservedRegions(kind: .division).first(where: { $0.isActive }) {
                info = FoldInfo(frame: r.frame, horizontal: r.frame.width >= r.frame.height)
            }
        }
        guard !reported || info != last else { return }
        reported = true
        last = info
        DispatchQueue.main.async { [weak self] in self?.onChange?(info) }
    }
}
