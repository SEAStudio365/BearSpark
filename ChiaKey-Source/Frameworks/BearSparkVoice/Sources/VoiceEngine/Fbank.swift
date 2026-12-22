import Accelerate
import Foundation

/// Kaldi-compatible 80-bin log mel filterbank, matching kaldi_native_fbank with
/// the options FireRedASR2 uses: 25 ms Povey window every 10 ms, no dither, DC
/// removal, 0.97 pre-emphasis, 512-point FFT, power spectrum, Kaldi mel scale
/// from 20 Hz to Nyquist, log floored at FLT_EPSILON, snip_edges.
///
/// Samples are expected at int16 scale (±32768), not ±1: the model was trained
/// on features computed that way.
struct Fbank {
    static let sampleRate = 16_000
    static let frameLength = 400   // 25 ms
    static let frameShift = 160    // 10 ms
    static let fftSize = 512
    static let bins = 80

    private let window: [Float]
    private let melBanks: [[(index: Int, weight: Float)]]
    private let dft: vDSP.DiscreteFourierTransform<Float>

    init() {
        let n = Fbank.frameLength
        let a = 2.0 * Double.pi / Double(n - 1)
        window = (0..<n).map { Float(pow(0.5 - 0.5 * cos(a * Double($0)), 0.85)) }
        melBanks = Fbank.makeMelBanks()
        dft = try! vDSP.DiscreteFourierTransform(
            count: Fbank.fftSize, direction: .forward, transformType: .complexComplex, ofType: Float.self)
    }

    private static func mel(_ hz: Double) -> Double { 1127.0 * log(1.0 + hz / 700.0) }

    private static func makeMelBanks() -> [[(index: Int, weight: Float)]] {
        let fftBins = fftSize / 2  // Kaldi leaves the Nyquist bin out
        let binWidth = Double(sampleRate) / Double(fftSize)
        let melLow = mel(20), melHigh = mel(Double(sampleRate) / 2)
        let delta = (melHigh - melLow) / Double(bins + 1)
        return (0..<bins).map { b in
            let left = melLow + Double(b) * delta
            let center = left + delta
            let right = center + delta
            var row: [(Int, Float)] = []
            for i in 0..<fftBins {
                let m = mel(binWidth * Double(i))
                guard m > left, m < right else { continue }
                let w = m <= center ? (m - left) / (center - left) : (right - m) / (right - center)
                row.append((i, Float(w)))
            }
            return row
        }
    }

    static func frameCount(samples: Int) -> Int {
        samples < frameLength ? 0 : 1 + (samples - frameLength) / frameShift
    }

    /// Row-major (frames × 80) log mel energies.
    func compute(_ samples: [Float]) -> [Float] {
        let frames = Fbank.frameCount(samples: samples.count)
        var out = [Float](repeating: 0, count: frames * Fbank.bins)
        var frame = [Float](repeating: 0, count: Fbank.frameLength)
        var real = [Float](repeating: 0, count: Fbank.fftSize)
        let zeros = [Float](repeating: 0, count: Fbank.fftSize)
        var outReal = [Float](repeating: 0, count: Fbank.fftSize)
        var outImag = [Float](repeating: 0, count: Fbank.fftSize)
        var power = [Float](repeating: 0, count: Fbank.fftSize / 2)
        let eps = Float.ulpOfOne

        for f in 0..<frames {
            let start = f * Fbank.frameShift
            for i in 0..<Fbank.frameLength { frame[i] = samples[start + i] }
            let mean = vDSP.mean(frame)
            vDSP.add(-mean, frame, result: &frame)
            for i in stride(from: Fbank.frameLength - 1, to: 0, by: -1) { frame[i] -= 0.97 * frame[i - 1] }
            frame[0] -= 0.97 * frame[0]
            vDSP.multiply(frame, window, result: &frame)

            for i in 0..<Fbank.fftSize { real[i] = i < Fbank.frameLength ? frame[i] : 0 }
            dft.transform(inputReal: real, inputImaginary: zeros, outputReal: &outReal, outputImaginary: &outImag)
            for i in 0..<Fbank.fftSize / 2 { power[i] = outReal[i] * outReal[i] + outImag[i] * outImag[i] }

            for b in 0..<Fbank.bins {
                var e: Float = 0
                for (i, w) in melBanks[b] { e += power[i] * w }
                out[f * Fbank.bins + b] = log(max(e, eps))
            }
        }
        return out
    }
}

/// Per-bin mean and variance normalisation from the model's training statistics.
struct CMVN {
    let means: [Float]
    let inverseStd: [Float]

    /// cmvn.txt: a comment line, then 80 means, then 80 inverse standard deviations.
    init(contentsOf url: URL) throws {
        let lines = try String(contentsOf: url, encoding: .utf8)
            .split(separator: "\n").filter { !$0.hasPrefix("#") }
        guard lines.count >= 2 else { throw VoiceError.badResource(url.lastPathComponent) }
        means = lines[0].split(separator: " ").compactMap { Float($0) }
        inverseStd = lines[1].split(separator: " ").compactMap { Float($0) }
        guard means.count == Fbank.bins, inverseStd.count == Fbank.bins else {
            throw VoiceError.badResource(url.lastPathComponent)
        }
    }

    func apply(_ feats: inout [Float]) {
        let frames = feats.count / Fbank.bins
        for f in 0..<frames {
            for b in 0..<Fbank.bins {
                let i = f * Fbank.bins + b
                feats[i] = (feats[i] - means[b]) * inverseStd[b]
            }
        }
    }
}
