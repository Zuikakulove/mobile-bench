// core の CLI が出した JSON を、iOS アプリのパーサ (ios/MobileBench/Model/BenchmarkResult.swift) に読ませる検査。
// docs/PHASE1_PLAN.md J7 の 3。iOS の実機がない間、パーサを確かめる唯一の手段になる。
//
// .github/workflows/ios.yml が、BenchmarkResult.swift とこのファイルを swiftc でコンパイルして実行する:
//   swift_parse_check <JSON のパス>
// 読めない (例外が出る) か、tests / summary_parts / diagnostics.matmul_sweep が空か、
// interrupted / interruption (schema 7) か、窓ごとの値 (schema 8) か、判定のクロック (schema 9) が読めなければ、終了コード 1 で終わる。
import Foundation

let args = CommandLine.arguments
guard args.count == 2 else {
    FileHandle.standardError.write("usage: swift_parse_check <json>\n".data(using: .utf8)!)
    exit(2)
}

do {
    let text = try String(contentsOfFile: args[1], encoding: .utf8)
    let result = try BenchmarkResult.parse(text)
    var errors: [String] = []
    if result.tests.isEmpty { errors.append("tests is empty") }
    if (result.summaryParts ?? []).filter({ !$0.isEmpty }).isEmpty { errors.append("summary_parts is empty") }
    if (result.diagnostics?.matmulSweep ?? []).isEmpty { errors.append("diagnostics.matmul_sweep is empty") }
    // schema 7 で足したキー (モデルでは省略可能にしているので、読めたことを確かめる)
    if result.interrupted == nil { errors.append("interrupted is missing") }
    if result.interruption == nil { errors.append("interruption is missing") }
    // schema 9: 状態の判定のクロックの求め方
    if result.config.checkClock != "worker_max" { errors.append("config.check_clock is not worker_max") }
    // schema 8 (固定時間方式): 窓ごとの値 (省略可能にしているので、読めたことを確かめる)
    if let t = result.tests.first {
        if t.medianNsPerUnit <= 0 { errors.append("tests[0].median_ns_per_unit is not positive") }
        if (t.windows ?? []).count != result.config.warmupWindows + result.config.measuredWindows {
            errors.append("tests[0].windows has \((t.windows ?? []).count) windows")
        }
        if t.windowMs == nil { errors.append("tests[0].window_ms is missing") }
        if t.checkGhz == nil { errors.append("tests[0].check_ghz is missing") }
        // schema 9: 判定に使わない平均の値 (確認ごとに 1 つ)
        if t.checkMeanGhz == nil || t.checkMeanGhz?.count != t.checkGhz?.count {
            errors.append("tests[0].check_mean_ghz is missing or has a different length from check_ghz")
        }
        if t.recheckBudgetExhausted == nil { errors.append("tests[0].recheck_budget_exhausted is missing") }
    }
    print("benchmark_version \(result.benchmarkVersion), tests \(result.tests.count), " +
          "summary_parts \(result.summaryParts?.count ?? 0), matmul_sweep \(result.diagnostics?.matmulSweep.count ?? 0), " +
          "interrupted \(result.interrupted.map { String($0) } ?? "nil"), " +
          "build \(result.build.os) \(result.build.arch) \(result.build.compiler)")
    if !errors.isEmpty {
        for e in errors { print("ERROR: \(e)") }
        exit(1)
    }
    print("OK: BenchmarkResult.parse read the CLI JSON")
} catch {
    // DecodingError は、読めなかったキーのパスを含む
    print("ERROR: BenchmarkResult.parse failed: \(error)")
    exit(1)
}
