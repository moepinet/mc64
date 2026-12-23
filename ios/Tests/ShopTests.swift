// ShopTests.swift – trial and purchase of the App Store version, played through
// with Apple's local test store (Shop.storekit; no account, no money).
// With TEST_RUNNER_SNAPS=<folder> the screens are also saved as pictures.

import StoreKit
import StoreKitTest
import SwiftUI
import XCTest
@testable import mC64

@MainActor
final class ShopTests: XCTestCase {
    private var session: SKTestSession!
    private let day: TimeInterval = 86_400

    override func setUp() async throws {
        session = try SKTestSession(configurationFileNamed: "Shop")
        session.resetToDefaultState()
        session.disableDialogs = true
        session.clearTransactions()
    }

    override func tearDown() async throws {
        session.clearTransactions()
    }

    func testRule() {
        let now = Date()
        XCTAssertTrue(Shop.enabled, "the tests run with the App Store configuration")
        XCTAssertEqual(Shop.access(for: [:], now: now), .none)
        XCTAssertEqual(Shop.access(for: [Shop.trialID: now], now: now), .trial(until: now + 7 * day))
        XCTAssertTrue(Shop.access(for: [Shop.trialID: now], now: now + 7 * day - 1).isOpen)
        XCTAssertEqual(Shop.access(for: [Shop.trialID: now], now: now + 7 * day), .trialOver)
        XCTAssertFalse(Shop.access(for: [Shop.trialID: now], now: now + 7 * day).isOpen)
        XCTAssertEqual(Shop.access(for: [Shop.trialID: now, Shop.fullID: now], now: now + 900 * day), .full)
        XCTAssertEqual(Shop.daysLeft(until: now + 7 * day, now: now), 7)
        XCTAssertEqual(Shop.daysLeft(until: now + 7 * day, now: now + 6.5 * day), 1)
        XCTAssertEqual(Shop.daysLeft(until: now + 7 * day, now: now + 8 * day), 0)
    }

    func testTrialThenPurchaseThenRefund() async throws {
        let shop = Shop()
        await shop.loadProducts()
        await shop.refresh()
        XCTAssertEqual(shop.access, .none)
        let trial = try XCTUnwrap(shop.trialProduct), full = try XCTUnwrap(shop.fullProduct)
        XCTAssertEqual(trial.price, 0)
        XCTAssertEqual(full.price, 1.99)
        XCTAssertEqual(trial.displayName, "7-day Trial")       // the name Apple asks for

        await shop.buy(trial)
        guard case .trial(let end) = shop.access else { return XCTFail("no trial: \(shop.access)") }
        XCTAssertEqual(end.timeIntervalSinceNow, 7 * day, accuracy: 60)
        XCTAssertEqual(shop.status, "Free trial: 7 days left")
        await shop.refresh(now: Date() + 8 * day)
        XCTAssertEqual(shop.access, .trialOver)

        // a second trial is not possible: the first date counts
        await shop.buy(trial)
        await shop.refresh(now: Date() + 8 * day)
        XCTAssertEqual(shop.access, .trialOver)

        await shop.buy(full)
        XCTAssertEqual(shop.access, .full)
        await shop.refresh(now: Date() + 400 * day)
        XCTAssertEqual(shop.access, .full)

        // a new installation finds the purchase again
        let again = Shop()
        await again.refresh()
        XCTAssertEqual(again.access, .full)

        let bought = try XCTUnwrap(session.allTransactions().first { $0.productIdentifier == Shop.fullID })
        try session.refundTransaction(identifier: bought.identifier)
        try await Task.sleep(for: .seconds(1))
        await shop.refresh(now: Date() + 8 * day)
        XCTAssertEqual(shop.access, .trialOver)
    }

    /// The machine only runs with the demo or with trial/purchase
    func testMachineIsLocked() throws {
        let emu = Emulator()
        emu.setActive(true)
        XCTAssertFalse(emu.audio.running, "no trial, no demo: nothing runs")
        emu.startDemo()
        XCTAssertTrue(emu.audio.running)
        RunLoop.main.run(until: Date() + 1.5)
        var text = [CChar](repeating: 0, count: 25 * 41 + 1)
        c64host_screen_text(emu.host, &text, text.count)
        XCTAssertTrue(String(cString: text).contains("NO ROM FILES NEEDED"))
        emu.saveGame(named: "Demo Test")
        emu.quickSave()
        emu.saveGame(named: "Quicksave")
        XCTAssertEqual(Set(emu.savedGames().map(\.name)), ["Demo Test", "Quicksave"], "without the quick save itself")
        emu.savedGames().forEach(emu.deleteGame)
        emu.leaveDemo()
        XCTAssertFalse(emu.audio.running)
        XCTAssertTrue(emu.savedGames().allSatisfy { $0.name != "Demo Test" })

        emu.setActive(true)
        XCTAssertFalse(emu.audio.running, "the C64 without trial or purchase stays locked")
        emu.unlocked = true
        XCTAssertTrue(emu.audio.running)
        emu.unlocked = false
        XCTAssertFalse(emu.audio.running)
        emu.audio.stop()
    }

    /// The C64 starts without any files; the user's choice of the ROMs is kept
    func testBuiltinROMs() throws {
        let old = RomSet.saved
        defer { RomSet.saved = old }
        RomSet.saved = .builtin
        let emu = Emulator()
        emu.unlocked = true
        emu.setActive(true)
        XCTAssertEqual(emu.romSet, .builtin)
        RunLoop.main.run(until: Date() + 2)
        var text = [CChar](repeating: 0, count: 25 * 41 + 1)
        c64host_screen_text(emu.host, &text, text.count)
        XCTAssertTrue(String(cString: text).contains("38911 BYTES FREE"))
        let drive = emu.trueDrive
        emu.trueDrive = true
        XCTAssertTrue(emu.trueDrive, "the real 1541 needs no ROM file")
        XCTAssertEqual(c64host_true_drive(emu.host), 1)
        XCTAssertEqual(c64host_own_dos(emu.host), 1)
        // switched off, it takes over when a program needs it, until the next restart
        emu.trueDrive = false
        let saved = UserDefaults.standard.bool(forKey: "trueDrive")
        XCTAssertEqual(c64host_new_disk(emu.host, "TEST"), 0)
        RunLoop.main.run(until: Date() + 1)
        XCTAssertFalse(emu.trueDrive)
        c64host_paste(emu.host, "open15,8,15,\"s:nothing\"\r")
        RunLoop.main.run(until: Date() + 4)
        XCTAssertTrue(emu.trueDrive, "the real 1541 takes over")
        XCTAssertEqual(UserDefaults.standard.bool(forKey: "trueDrive"), saved, "without changing the setting")
        emu.reset()
        RunLoop.main.run(until: Date() + 1)
        XCTAssertFalse(emu.trueDrive, "a restart brings the fast drive back")
        c64host_eject_disk(emu.host)
        emu.trueDrive = drive
        if !emu.hasRomFiles {
            emu.choose(.files)
            XCTAssertEqual(emu.romSet, .builtin, "no files, no change")
            XCTAssertEqual(RomSet.saved, .builtin)
        }
        emu.audio.stop()
    }

    /// Save games are offered with date and time; the game is found again without them
    func testSaveNames() {
        let date = Calendar.current.date(from: DateComponents(year: 2026, month: 12, day: 22, hour: 18, minute: 5))!
        let name = SaveGames.suggestedName(for: "Wizball", at: date)
        XCTAssertEqual(name, "Wizball 2026-12-22 18.05")
        XCTAssertEqual(SaveGames.fileName(name), name)
        XCTAssertEqual(SaveGames.gameName(name), "Wizball")
        XCTAssertEqual(SaveGames.gameName(name + " 2"), "Wizball")
        XCTAssertEqual(SaveGames.gameName("Level 3"), "Level 3")
        XCTAssertEqual(SaveGames.gameName(title: "Paradroid.d64 („PARADROID“)"), "Paradroid")
        XCTAssertEqual(SaveGames.gameName(title: "Wizard of Wor.t64"), "Wizard of Wor")
        XCTAssertEqual(SaveGames.gameName(title: ""), "Saved game")
        let long = SaveGames.suggestedName(for: String(repeating: "x", count: 90), at: date)
        XCTAssertTrue(SaveGames.fileName(long).hasSuffix(" 2026-12-22 18.05"), "date and time are never cut off")
    }

    /// The edge at the hinge stays free on the iPhone Duo's outer screen, also
    /// when "Shift Left Edge" made it narrower, and on no other screen
    func testCaseEdge() {
        for w in [466.0, 461.0] {
            XCTAssertEqual(MainView.caseEdge(screen: CGSize(width: w, height: 678), lowCamera: false), .leading)
            XCTAssertEqual(MainView.caseEdge(screen: CGSize(width: 678, height: w), lowCamera: true), .top)
            XCTAssertEqual(MainView.caseEdge(screen: CGSize(width: 678, height: w), lowCamera: false), [])
        }
        for (w, h) in [(402.0, 874.0), (440.0, 956.0), (669.0, 951.0), (1032.0, 1376.0), (0.0, 0.0)] {
            XCTAssertEqual(MainView.caseEdge(screen: CGSize(width: w, height: h), lowCamera: false), [])
            XCTAssertEqual(MainView.caseEdge(screen: CGSize(width: h, height: w), lowCamera: true), [])
        }
    }

    /// PAL or NTSC is remembered for each game
    func testVideoStandard() {
        let old = UserDefaults.standard.dictionary(forKey: "videoStandards")
        defer { UserDefaults.standard.set(old, forKey: "videoStandards") }
        UserDefaults.standard.removeObject(forKey: "videoStandards")
        let bruce = VideoStandard.game(URL(fileURLWithPath: "/x/BruceLee.d64"))
        XCTAssertEqual(VideoStandard.of(game: bruce), .ntsc)
        XCTAssertEqual(VideoStandard.of(game: "bruceleefixed"), .pal)
        VideoStandard.remember(.pal, for: bruce)
        VideoStandard.remember(.ntsc, for: "wizball")
        XCTAssertEqual(VideoStandard.of(game: bruce), .pal)
        XCTAssertEqual(VideoStandard.of(game: "wizball"), .ntsc)
        XCTAssertEqual(VideoStandard.of(game: "paradroid"), .pal)
    }

    func testPictures() async throws {
        guard let dir = ProcessInfo.processInfo.environment["SNAPS"] else { throw XCTSkip("SNAPS not set") }
        let emu = Emulator(), shop = Shop()
        await shop.loadProducts()
        await shop.refresh()
        try await snap(RomView(), emu, shop, dir + "/roms.png")
        try await snap(NavigationStack { LicensesView() }, emu, shop, dir + "/licenses.png")
        try await snap(ShopView(), emu, shop, dir + "/shop.png")
        await shop.buy(try XCTUnwrap(shop.trialProduct))
        try await snap(ShopView(asSheet: true), emu, shop, dir + "/trial.png")
        try await snap(AboutView(), emu, shop, dir + "/about.png")
        await shop.refresh(now: Date() + 8 * day)
        try await snap(ShopView(), emu, shop, dir + "/over.png")
        await shop.buy(try XCTUnwrap(shop.fullProduct))
        try await snap(ShopView(asSheet: true), emu, shop, dir + "/full.png")
        emu.audio.stop()
    }

    private func snap(_ view: some View, _ emu: Emulator, _ shop: Shop, _ path: String) async throws {
        let scene = try XCTUnwrap(UIApplication.shared.connectedScenes.first as? UIWindowScene)
        let window = UIWindow(windowScene: scene)
        window.rootViewController = UIHostingController(
            rootView: view.environmentObject(emu).environmentObject(shop).preferredColorScheme(.dark))
        window.overrideUserInterfaceStyle = .dark
        window.makeKeyAndVisible()
        try await Task.sleep(for: .seconds(1))
        let image = UIGraphicsImageRenderer(bounds: window.bounds).image { _ in
            window.drawHierarchy(in: window.bounds, afterScreenUpdates: true)
        }
        try XCTUnwrap(image.pngData()).write(to: URL(fileURLWithPath: path))
        window.isHidden = true
    }
}
