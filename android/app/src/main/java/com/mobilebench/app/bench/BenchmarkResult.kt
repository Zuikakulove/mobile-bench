package com.mobilebench.app.bench

import org.json.JSONArray
import org.json.JSONObject

/**
 * core が返す JSON (schema_version 9) の表示用モデル。
 * スコア計算などは一切行わず、JSON の値を読んで表示しやすい形にまとめるだけ。
 */
data class BenchmarkResult(
    val benchmarkVersion: String,
    val overallScore: Double,
    val peakScore: Double,
    val sustainedScore: Double,
    val retention: Double,          // 持続率 (sustained / peak)
    val peakStable: Boolean,
    val sustainedStable: Boolean,
    val valid: Boolean,
    val cancelled: Boolean,
    /** 計測中にアプリが前面を離れたなどで中断され、無効になったか (schema 7) */
    val interrupted: Boolean,
    /** 中断の理由 ("left_foreground")。なければ空 */
    val interruption: String,
    val logicalCores: Int,
    /** 状態の判定に使ったクロックの求め方 ("worker_max" = ワーカーごとの推定値の最大)。schema 8 以前の JSON では空 */
    val checkClock: String,
    val build: Map<String, String>,
    val tests: List<TestEntry>,
    val topology: Topology,
    val sweep: List<SweepPoint>,
    val freqSampleCount: Int,
    val summaryText: String,
    /** 要約のパート (貼り付けで切れないよう core が分けたもの)。パートごとにコピーする */
    val summaryParts: List<String>,
) {
    data class TestEntry(
        val phase: String,             // "peak" / "sustained"
        val id: String,
        val name: String,
        val threads: Int,
        /** 本計測の窓の「1 単位あたりの時間」の中央値 (ns)。スコア = referenceNsPerUnit / medianNsPerUnit * 1000 */
        val medianNsPerUnit: Long,
        val referenceNsPerUnit: Long,
        val windowMs: Int,
        val score: Double,
        val valid: Boolean,
        val error: String?,
        /** 採用した回の窓 (ウォームアップの窓を含む) */
        val windows: List<WindowEntry>,
        val stable: Boolean,
        val spread: Double,
        val attempts: Int,
        val ghz: Double,
        val waitMs: Int,
        val recovered: Boolean,
        /** 回復待ちの確認ごとのクロック (GHz)。ワーカーごとの推定値の最大 (schema 8 以前は平均) */
        val checkGhz: List<Double>,
        /** 同じ確認の平均 (GHz)。記録だけで、判定には使われない (schema 9) */
        val checkMeanGhz: List<Double>,
        /** 確かめ直しの合計の上限で打ち切ったか */
        val recheckBudgetExhausted: Boolean,
    )

    /** 窓 1 つの内訳。 */
    data class WindowEntry(
        val warmup: Boolean,
        val units: Long,
        val nsPerUnit: Long,
        val cpus: List<Int>,
        val unitsPerWorker: List<Long>,
    )

    data class Topology(
        val maxKhz: List<Long>,
        val capacity: List<Int>,
        val caches: List<String>,
    )

    data class SweepPoint(
        val n: Int,
        val threads: Int,
        val stWorkingSetBytes: Long,
        val mtWorkingSetBytes: Long,
        val stGflops: Double,
        val mtGflops: Double,
        val valid: Boolean,
    )

    companion object {
        fun parse(json: String): BenchmarkResult {
            val root = JSONObject(json)
            root.optString("error").takeIf { it.isNotEmpty() }?.let { throw IllegalStateException(it) }
            val buildObj = root.getJSONObject("build")
            val build = buildObj.keys().asSequence().associateWith { buildObj.get(it).toString() }
            val testsArr = root.getJSONArray("tests")
            val tests = (0 until testsArr.length()).map { i ->
                val t = testsArr.getJSONObject(i)
                TestEntry(
                    phase = t.optString("phase", "peak"),
                    id = t.getString("id"),
                    name = t.getString("name"),
                    threads = t.getInt("threads"),
                    medianNsPerUnit = t.getLong("median_ns_per_unit"),
                    referenceNsPerUnit = t.getLong("reference_ns_per_unit"),
                    windowMs = t.optInt("window_ms", 0),
                    score = t.getDouble("score"),
                    valid = t.getBoolean("valid"),
                    error = t.optString("error").takeIf { it.isNotEmpty() },
                    windows = t.optJSONArray("windows")?.objects()?.map(::parseWindow).orEmpty(),
                    stable = t.optBoolean("stable", true),
                    spread = t.optDouble("spread", 0.0),
                    attempts = t.optInt("attempts", 1),
                    ghz = t.optDouble("ghz", 0.0),
                    waitMs = t.optInt("wait_ms", -1),
                    recovered = t.optBoolean("recovered", true),
                    checkGhz = t.optJSONArray("check_ghz")?.doubles().orEmpty(),
                    checkMeanGhz = t.optJSONArray("check_mean_ghz")?.doubles().orEmpty(),
                    recheckBudgetExhausted = t.optBoolean("recheck_budget_exhausted", false),
                )
            }
            val diag = root.optJSONObject("diagnostics")
            val scores = root.optJSONObject("scores")
            val peak = scores?.optJSONObject("peak")
            val sustained = scores?.optJSONObject("sustained")
            return BenchmarkResult(
                benchmarkVersion = root.getString("benchmark_version"),
                overallScore = root.getDouble("overall_score"),
                peakScore = peak?.optDouble("score", 0.0) ?: root.getDouble("overall_score"),
                sustainedScore = sustained?.optDouble("score", 0.0) ?: 0.0,
                retention = scores?.optDouble("retention", 0.0) ?: 0.0,
                peakStable = peak?.optBoolean("stable", true) ?: true,
                sustainedStable = sustained?.optBoolean("stable", true) ?: true,
                valid = root.getBoolean("valid"),
                cancelled = root.getBoolean("cancelled"),
                interrupted = root.optBoolean("interrupted", false),
                interruption = root.optString("interruption", ""),
                logicalCores = root.getJSONObject("config").getInt("logical_cores"),
                checkClock = root.getJSONObject("config").optString("check_clock"),
                build = build,
                tests = tests,
                topology = parseTopology(root.optJSONObject("cpu_topology")),
                sweep = diag?.optJSONArray("matmul_sweep")?.objects()?.map(::parseSweep).orEmpty(),
                freqSampleCount = diag?.optJSONObject("freq_samples")?.optJSONArray("t_ms")?.length() ?: 0,
                summaryText = root.optString("summary_text"),
                summaryParts = root.optJSONArray("summary_parts")?.strings()?.filter { it.isNotEmpty() }
                    ?.takeIf { it.isNotEmpty() }
                    ?: listOfNotNull(root.optString("summary_text").takeIf { it.isNotEmpty() }),
            )
        }

        private fun parseWindow(w: JSONObject): WindowEntry {
            val workers = w.optJSONArray("workers")?.objects().orEmpty()
            val cpus = workers.flatMap { it.optJSONArray("cpus")?.ints().orEmpty() }.filter { it >= 0 }.distinct().sorted()
            return WindowEntry(
                warmup = w.optBoolean("warmup"),
                units = w.optLong("units"),
                nsPerUnit = w.optLong("ns_per_unit"),
                cpus = cpus,
                unitsPerWorker = workers.map { it.optLong("units") },
            )
        }

        private fun parseTopology(t: JSONObject?): Topology {
            if (t == null) return Topology(emptyList(), emptyList(), emptyList())
            val caches = t.optJSONArray("caches")?.objects().orEmpty()
                .filter { it.optInt("level") >= 2 }
                .map { c -> "L${c.optInt("level")} ${formatBytes(c.optLong("size_bytes"))} (cpu ${c.optString("shared_cpus")})" }
            return Topology(
                maxKhz = t.optJSONArray("max_khz")?.longs().orEmpty(),
                capacity = t.optJSONArray("capacity")?.ints().orEmpty(),
                caches = caches,
            )
        }

        private fun parseSweep(p: JSONObject) = SweepPoint(
            n = p.optInt("n"),
            threads = p.optInt("threads"),
            stWorkingSetBytes = p.optLong("st_working_set_bytes"),
            mtWorkingSetBytes = p.optLong("mt_working_set_bytes"),
            stGflops = p.optDouble("st_gflops", 0.0),
            mtGflops = p.optDouble("mt_gflops", 0.0),
            valid = p.optBoolean("valid"),
        )

        fun formatBytes(bytes: Long): String = when {
            bytes < 0 -> "?"
            bytes >= 1024L * 1024 -> "%.1fMB".format(java.util.Locale.ROOT, bytes / 1024.0 / 1024.0)
            else -> "${bytes / 1024}KB"
        }

        private fun JSONArray.objects(): List<JSONObject> = (0 until length()).map { getJSONObject(it) }
        private fun JSONArray.ints(): List<Int> = (0 until length()).map { getInt(it) }
        private fun JSONArray.longs(): List<Long> = (0 until length()).map { getLong(it) }
        private fun JSONArray.doubles(): List<Double> = (0 until length()).map { getDouble(it) }
        private fun JSONArray.strings(): List<String> = (0 until length()).map { getString(it) }
    }
}
