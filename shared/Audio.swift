// Audio.swift – Ton und Takt: Der Audio-Rückruf treibt die Emulation.
//
// AVAudioEngine fragt Samples ab, c64host_render() emuliert genau so lange,
// bis sie fertig sind. Ohne Tonausgabe (kein Gerät) übernimmt ein Zeitgeber
// den Takt. Für macOS und iOS.

import AVFoundation

final class EmulatorAudio {
    private let host: OpaquePointer
    private let engine = AVAudioEngine()
    private var source: AVAudioSourceNode?
    private var timer: DispatchSourceTimer?
    private var observer: NSObjectProtocol?
    private(set) var withSound = false
    private(set) var running = false

    init(host: OpaquePointer) {
        self.host = host
    }

    func start() {
        guard source == nil else {
            resume()
            return
        }
        #if os(iOS)
        try? AVAudioSession.sharedInstance().setCategory(.playback, mode: .default, options: [.mixWithOthers])
        try? AVAudioSession.sharedInstance().setActive(true)
        #endif
        let h = host
        guard let format = AVAudioFormat(standardFormatWithSampleRate: Double(C64_SAMPLE_RATE),
                                         channels: 1) else {
            startTimer()
            return
        }
        let src = AVAudioSourceNode(format: format) { _, _, frames, list -> OSStatus in
            let buffers = UnsafeMutableAudioBufferListPointer(list)
            guard let first = buffers.first,
                  let out = first.mData?.assumingMemoryBound(to: Float.self) else { return noErr }
            c64host_render(h, out, Int32(frames))
            for i in 1..<buffers.count {
                buffers[i].mData?.copyMemory(from: out, byteCount: Int(frames) * 4)
            }
            return noErr
        }
        source = src
        engine.attach(src)
        engine.connect(src, to: engine.mainMixerNode, format: format)
        observer = NotificationCenter.default.addObserver(
            forName: .AVAudioEngineConfigurationChange, object: engine, queue: .main
        ) { [weak self] _ in self?.restart() }
        running = true
        do {
            try engine.start()
            withSound = true
        } catch {
            startTimer()
        }
    }

    /// Emulation anhalten (z. B. App im Hintergrund)
    func pause() {
        guard running else { return }
        running = false
        if withSound { engine.pause() }
        timer?.suspend()
    }

    func resume() {
        guard !running, source != nil || timer != nil else { return }
        running = true
        if withSound {
            do {
                try engine.start()
            } catch {
                withSound = false
                startTimer()
            }
        } else {
            timer?.resume()
        }
    }

    // Gerät gewechselt (Kopfhörer, Bildschirm): neu starten
    private func restart() {
        guard running, timer == nil, !engine.isRunning else { return }
        do {
            try engine.start()
        } catch {
            withSound = false
            startTimer()
        }
    }

    private func startTimer() {
        guard timer == nil else { return }
        running = true
        let h = host
        let rate = Double(C64_SAMPLE_RATE)
        let t = DispatchSource.makeTimerSource(queue: DispatchQueue(label: "c64.emulation",
                                                                    qos: .userInteractive))
        var last = DispatchTime.now().uptimeNanoseconds
        var debt = 0.0
        t.schedule(deadline: .now(), repeating: .milliseconds(5), leeway: .milliseconds(1))
        t.setEventHandler {
            let now = DispatchTime.now().uptimeNanoseconds
            debt += Double(now - last) * rate / 1e9
            last = now
            if debt > rate { debt = rate / 10 }      // nach einer Pause nicht nachholen
            let n = Int(debt)
            if n > 0 {
                debt -= Double(n)
                c64host_render(h, nil, Int32(n))
            }
        }
        t.resume()
        timer = t
    }

    func stop() {
        if let o = observer { NotificationCenter.default.removeObserver(o) }
        observer = nil
        engine.stop()
        if let t = timer {
            if !running { t.resume() }  // angehaltene Zeitgeber dürfen nicht freigegeben werden
            t.cancel()
        }
        timer = nil
        running = false
    }
}
