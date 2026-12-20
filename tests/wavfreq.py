"""wavfreq.py – fundamental frequency of a WAV file via zero crossings (last second).
Usage: python3 -I tests/wavfreq.py file.wav [expected_hz]"""
import struct
import sys
import wave

with wave.open(sys.argv[1], 'rb') as w:
    rate = w.getframerate()
    data = w.readframes(w.getnframes())
samples = struct.unpack('<%dh' % (len(data) // 2), data)[-rate:]
if len(samples) < rate:
    print('zu kurz')
    sys.exit(1)
f = sum(1 for a, b in zip(samples, samples[1:]) if a < 0 <= b)
peak = max(abs(x) for x in samples)
print('%d Hz, Spitze %d' % (f, peak))
if len(sys.argv) > 2:
    ok = abs(f - float(sys.argv[2])) <= 3 and peak > 1000
    print('OK' if ok else 'ABWEICHUNG')
    sys.exit(0 if ok else 1)
