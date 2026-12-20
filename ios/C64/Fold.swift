// Fold.swift – position of the fold on the iPhone Duo.
//
// UIKit reports the fold as a "reserved region" of kind .division, during
// a layout pass (Apple: use these regions for layout,
// not the hinge angles). An invisible view behind
// the content queries it and reports it to SwiftUI. On devices without a
// fold (or fully closed/open) there is no active region.

import SwiftUI
import UIKit

struct FoldInfo: Equatable {
    var frame: CGRect       // in the content's coordinate system
    var horizontal: Bool    // fold runs horizontally (top/bottom)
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
            // hinge movement only as a trigger for a new layout pass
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
