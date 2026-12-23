// Shop.swift – the App Store version: 7 days free with everything, then a
// one-time purchase. Builds without the flag APPSTORE (from the source code)
// have no shop and no limits.
//
// Apple's rule for trials outside subscriptions (guideline 3.1.1): a free
// non-consumable purchase named "7-day Trial" starts it, a second one unlocks
// the app for good. Both belong to the Apple account, so they survive a new
// installation, and no server is needed. The built-in demo is always free.

import StoreKit
import SwiftUI

/// What the App Store purchases allow at the moment
enum Access: Equatable {
    case checking               // just started, purchases not read yet
    case none                   // neither trial nor purchase
    case trial(until: Date)
    case trialOver
    case full

    var isOpen: Bool {
        switch self {
        case .full, .trial: return true
        default: return false
        }
    }
}

@MainActor
final class Shop: ObservableObject {
    #if APPSTORE
    static let enabled = true
    #else
    static let enabled = false
    #endif

    static let trialID = "net.moepi.moepc64.trial7"
    static let fullID = "net.moepi.moepc64.full"
    static let trialDays = 7

    @Published private(set) var access: Access = Shop.enabled ? .checking : .full
    @Published private(set) var trialProduct: Product?
    @Published private(set) var fullProduct: Product?
    @Published private(set) var busy = false
    @Published var message = ""

    private var updates: Task<Void, Never>?

    init() {
        guard Shop.enabled else { return }
        updates = Task { [weak self] in
            await self?.refresh()
            await self?.loadProducts()
            // purchases from other devices, approvals by a parent, refunds
            for await result in Transaction.updates {
                if case .verified(let t) = result { await t.finish() }
                await self?.refresh()
            }
        }
    }

    deinit { updates?.cancel() }

    /// The rule itself: product ids with the date of their first purchase
    nonisolated static func access(for purchases: [String: Date], now: Date) -> Access {
        if purchases[fullID] != nil { return .full }
        guard let start = purchases[trialID] else { return .none }
        let end = start.addingTimeInterval(TimeInterval(trialDays * 86_400))
        return now < end ? .trial(until: end) : .trialOver
    }

    /// Full days left, rounded up: 7 on the first day, 1 on the last
    nonisolated static func daysLeft(until end: Date, now: Date) -> Int {
        max(0, Int((end.timeIntervalSince(now) / 86_400).rounded(.up)))
    }

    /// Reads the purchases (works offline, too). Called at the start and when
    /// the app comes to the front, so a running game is never interrupted.
    func refresh(now: Date = Date()) async {
        guard Shop.enabled else { return }
        var purchases: [String: Date] = [:]
        for await result in Transaction.currentEntitlements {
            if case .verified(let t) = result, t.revocationDate == nil {
                purchases[t.productID] = t.originalPurchaseDate
            }
        }
        access = Shop.access(for: purchases, now: now)
    }

    func loadProducts() async {
        guard Shop.enabled, trialProduct == nil || fullProduct == nil else { return }
        let products = (try? await Product.products(for: [Shop.trialID, Shop.fullID])) ?? []
        trialProduct = products.first { $0.id == Shop.trialID }
        fullProduct = products.first { $0.id == Shop.fullID }
        message = products.count == 2 ? "" : "The App Store can't be reached at the moment."
    }

    func buy(_ product: Product) async {
        busy = true
        message = ""
        defer { busy = false }
        do {
            switch try await product.purchase() {
            case .success(.verified(let t)):
                await t.finish()
                await refresh()
            case .success(.unverified):
                message = "The purchase could not be verified."
            case .pending:
                message = "The purchase is waiting for approval."
            case .userCancelled:
                break
            @unknown default:
                break
            }
        } catch {
            message = error.localizedDescription
        }
    }

    func restore() async {
        busy = true
        message = ""
        defer { busy = false }
        do { try await AppStore.sync() } catch { return }     // cancelled at the sign-in
        await refresh()
        if !access.isOpen { message = "No purchase of the full version was found." }
    }

    var price: String { fullProduct?.displayPrice ?? "" }

    /// One line for the menu and the About page
    var status: String {
        switch access {
        case .full: return "Full Version"
        case .trial(let end):
            let days = Shop.daysLeft(until: end, now: Date())
            return days == 1 ? "Free trial: last day" : "Free trial: \(days) days left"
        case .trialOver: return "The free trial is over"
        case .none, .checking: return "Not bought yet"
        }
    }
}

/// Shown at the start without trial or purchase; as a sheet from the menu during
/// the trial
struct ShopView: View {
    @EnvironmentObject var emu: Emulator
    @EnvironmentObject var shop: Shop
    /// Opened from the menu (sheet) instead of taking the whole screen
    var asSheet = false
    @Environment(\.dismiss) private var dismiss

    var body: some View {
        ScrollView {
            VStack(alignment: .leading, spacing: 18) {
                Text(title).font(.title.bold())
                Text(intro)
                VStack(alignment: .leading, spacing: 10) {
                    Label("Your own programs, disks and tapes", systemImage: "opticaldisc")
                    Label("Save games with a picture of the screen", systemImage: "square.and.arrow.down")
                    Label("Joystick, game controller and keyboard", systemImage: "gamecontroller")
                    Label("Pay once: no subscription, no ads, no tracking", systemImage: "checkmark.seal")
                }
                .padding(14)
                .frame(maxWidth: .infinity, alignment: .leading)
                .background(RoundedRectangle(cornerRadius: 12).fill(Color(white: 0.14)))

                if shop.access == .none, let trial = shop.trialProduct {
                    Button {
                        Task { await shop.buy(trial) }
                    } label: {
                        Text("Start the 7-Day Free Trial").frame(maxWidth: .infinity)
                    }
                    .buttonStyle(.borderedProminent)
                }
                if shop.access != .full, let full = shop.fullProduct {
                    Button {
                        Task { await shop.buy(full) }
                    } label: {
                        Text("Buy the Full Version for \(full.displayPrice)").frame(maxWidth: .infinity)
                    }
                    .buttonStyle(.bordered)
                    .tint(shop.access == .none ? nil : .accentColor)
                }
                if !shop.message.isEmpty {
                    Text(shop.message).foregroundStyle(.orange)
                }
                if shop.access != .full && shop.fullProduct == nil {
                    Button("Try Again") { Task { await shop.loadProducts() } }
                }
                if shop.access != .full { Text(terms).font(.footnote).foregroundStyle(.secondary) }
                HStack {
                    Button("Restore Purchase") { Task { await shop.restore() } }
                    Spacer()
                    if asSheet {
                        Button(shop.access.isOpen ? "Done" : "Not Now") { dismiss() }
                    } else {
                        Button("Play the Demo") { emu.startDemo() }
                    }
                }
                Link("Privacy Policy", destination: AboutView.privacy).font(.footnote)
            }
            .controlSize(.large)
            .disabled(shop.busy)
            .padding(24)
            .frame(maxWidth: 520)
            .frame(maxWidth: .infinity)
        }
        .overlay { if shop.busy { ProgressView().controlSize(.large) } }
        .task { await shop.loadProducts() }
        .onChange(of: shop.access) { _, access in
            if asSheet && access == .full { dismiss() }
        }
    }

    private var title: String {
        switch shop.access {
        case .trialOver: return "The Free Trial Is Over"
        case .trial, .full: return shop.status
        default: return "Try Everything for 7 Days"
        }
    }

    private var intro: String {
        switch shop.access {
        case .trialOver:
            return "Buy the full version to go on. Your files and save games are still there."
        case .trial:
            return "You can use everything until the trial ends. With the full version you keep it for good."
        case .full:
            return "Thank you! Everything is unlocked for good, on all devices with your Apple account."
        default:
            return "The free trial has no limits and does not turn into a purchase."
        }
    }

    /// What Apple asks for before a trial starts: how long, what is locked afterwards, the price
    private var terms: String {
        let price = shop.price.isEmpty ? "" : " for a single payment of \(shop.price)"
        return "The trial lasts 7 days. When it ends, the C64 with your own programs, disks and "
            + "save games is locked until you buy the full version\(price). Nothing is charged "
            + "automatically. The built-in demo stays free, and your files stay on your device."
    }
}

/// Version, help, privacy and the purchase
struct AboutView: View {
    static let privacy = URL(string: "https://github.com/moepinet/mc64/blob/main/appstore/PRIVACY.md")!
    static let help = URL(string: "https://github.com/moepinet/mc64/blob/main/appstore/SUPPORT.md")!
    static let source = URL(string: "https://github.com/moepinet/mc64")!

    @EnvironmentObject var shop: Shop
    @Environment(\.dismiss) private var dismiss

    private var version: String {
        Bundle.main.object(forInfoDictionaryKey: "CFBundleShortVersionString") as? String ?? ""
    }

    var body: some View {
        NavigationStack {
            List {
                Section {
                    LabeledContent("Version", value: version)
                    if Shop.enabled {
                        LabeledContent("Status", value: shop.status)
                        Button("Restore Purchase") { Task { await shop.restore() } }
                        if !shop.message.isEmpty { Text(shop.message).foregroundStyle(.orange) }
                    }
                }
                Section {
                    Link("Help", destination: AboutView.help)
                    Link("Privacy Policy", destination: AboutView.privacy)
                    Link("Source Code (MIT License)", destination: AboutView.source)
                    NavigationLink("Licenses") { LicensesView() }
                } footer: {
                    Text("""
                        © 2026 Stephan Günther. BASIC © Microsoft Corporation. The app contains no \
                        original ROM files of the C64 and no games. It is an independent project and \
                        not connected with Commodore or the owners of its trademarks.
                        """)
                }
            }
            .navigationTitle("moepC64")
            .navigationBarTitleDisplayMode(.inline)
            .toolbar {
                ToolbarItem(placement: .confirmationAction) { Button("Done") { dismiss() } }
            }
        }
    }
}

struct LicensesView: View {
    var body: some View {
        List {
            Section("moepC64 – MIT License") { Text(Licenses.app + "\n\n" + Licenses.mit).font(.footnote) }
            Section("BASIC – MIT License") { Text(Licenses.basic + "\n\n" + Licenses.mit).font(.footnote) }
            Section("Built-in ROMs") { Text(Licenses.builtinROMs).font(.footnote) }
        }
        .textSelection(.enabled)
        .navigationTitle("Licenses")
        .navigationBarTitleDisplayMode(.inline)
    }
}
