import Foundation

/// core が返す JSON (schema_version 9) の表示用モデル。
/// スコア計算などは一切行わず、JSON の値をそのまま読むだけ。
struct BenchmarkResult: Decodable {
    struct Config: Decodable {
        let warmupWindows: Int
        let measuredWindows: Int
        let logicalCores: Int
        /// 状態の判定に使ったクロックの求め方 ("worker_max" = ワーカーごとの推定値の最大。schema 9。省略可能)
        let checkClock: String?
    }

    struct Build: Decodable {
        let os: String
        let arch: String
        let compiler: String
        let flagsProfile: Int
        let flags: String
        let optimized: Bool
    }

    /// 窓 1 つの、ワーカー 1 本の記録
    struct WindowWorker: Decodable {
        let units: Int64
        let ns: Int64
        let cpus: [Int]
        let unitNsMin: Int64
        let unitNsMax: Int64
    }

    /// 窓 1 つの内訳 (ウォームアップの窓を含む)
    struct Window: Decodable {
        let warmup: Bool
        let units: Int64
        let nsPerUnit: Int64
        let unitsPerSec: Double
        let workers: [WindowWorker]
    }

    struct TestEntry: Decodable, Identifiable {
        let phase: String?
        let id: String
        let name: String
        let threads: Int
        /// 本計測の窓の「1 単位あたりの時間」の中央値 (ns)。スコア = referenceNsPerUnit / medianNsPerUnit * 1000
        let medianNsPerUnit: Int64
        let referenceNsPerUnit: Int64
        let windowMs: Int?
        let score: Double
        let valid: Bool
        let error: String?
        /// 採用した回の窓 (ウォームアップの窓を含む)
        let windows: [Window]?
        let stable: Bool?
        let spread: Double?
        let attempts: Int?
        let ghz: Double?
        let waitMs: Int?
        let recovered: Bool?
        /// 回復待ちの確認ごとのクロック (GHz)。ワーカーごとの推定値の最大 (schema 8 以前は平均)
        let checkGhz: [Double]?
        /// 同じ確認の平均 (GHz)。記録だけで、判定には使われない (schema 9。省略可能)
        let checkMeanGhz: [Double]?
        /// 確かめ直しの合計の上限で打ち切ったか
        let recheckBudgetExhausted: Bool?
        /// peak と sustained で同じ id のテストがあるため、一覧の識別子は段階込みにする
        var key: String { (phase ?? "") + "/" + id }
    }

    struct PhaseScore: Decodable {
        let score: Double
        let valid: Bool
        let stable: Bool
    }

    struct Scores: Decodable {
        let peak: PhaseScore?
        let sustained: PhaseScore?
        let retention: Double
    }

    struct PerfLevel: Decodable {
        let name: String
        let logicalCpus: Int
        let l1dBytes: Int64
        let l2Bytes: Int64
        let cpusPerL2: Int
    }

    struct Topology: Decodable {
        let source: String
        let perfLevels: [PerfLevel]
    }

    struct SweepPoint: Decodable, Identifiable {
        let n: Int
        let threads: Int
        let stWorkingSetBytes: Int64
        let mtWorkingSetBytes: Int64
        let stGflops: Double
        let mtGflops: Double
        let valid: Bool
        var id: Int { n }
    }

    struct Diagnostics: Decodable {
        let matmulSweep: [SweepPoint]
    }

    let benchmarkVersion: String
    let overallScore: Double
    let scores: Scores?
    let valid: Bool
    let cancelled: Bool
    /// 計測中にアプリが前面を離れたなどで中断され、無効になったか (schema 7。省略可能)
    let interrupted: Bool?
    /// 中断の理由 ("left_foreground")。なければ空 (schema 7。省略可能)
    let interruption: String?
    let config: Config
    let build: Build
    let tests: [TestEntry]
    let cpuTopology: Topology?
    let diagnostics: Diagnostics?
    let summaryText: String?
    /// 要約のパート (貼り付けで切れないよう core が分けたもの)。パートごとにコピーする
    let summaryParts: [String]?

    /// コピーボタンに出すパート (schema 5 以前の JSON では summary_text の 1 つ)
    var copyableSummaryParts: [String] {
        if let parts = summaryParts?.filter({ !$0.isEmpty }), !parts.isEmpty { return parts }
        if let text = summaryText, !text.isEmpty { return [text] }
        return []
    }

    private struct ErrorOnly: Decodable { let error: String? }

    static func parse(_ json: String) throws -> BenchmarkResult {
        let data = Data(json.utf8)
        let decoder = JSONDecoder()
        decoder.keyDecodingStrategy = .convertFromSnakeCase
        if let e = try? decoder.decode(ErrorOnly.self, from: data), let message = e.error {
            throw NSError(domain: "MobileBench", code: 1, userInfo: [NSLocalizedDescriptionKey: message])
        }
        return try decoder.decode(BenchmarkResult.self, from: data)
    }

    static func formatBytes(_ bytes: Int64) -> String {
        if bytes < 0 { return "?" }
        if bytes >= 1024 * 1024 {
            return String(format: "%.1fMB", locale: Locale(identifier: "en_US_POSIX"), Double(bytes) / 1024 / 1024)
        }
        return "\(bytes / 1024)KB"
    }
}
