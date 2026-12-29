package com.mobilebench.app.bench

import java.io.File
import org.json.JSONObject
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Assume.assumeTrue
import org.junit.Test

/**
 * core の CLI が出した JSON を、アプリのパーサ ([BenchmarkResult.parse]) に読ませる (docs/PHASE1_PLAN.md J7 の 2)。
 * JSON の形とパーサの食い違いを、実機に入れる前に CI で見つけるためのテスト。
 *
 * JSON のパスは環境変数 MB_CLI_JSON で渡す (.github/workflows/android.yml が、ホスト向けにビルドした
 * mobilebench_cli で `--only cpu.single.sieve --diagnostics --quiet` の JSON を作る)。未設定なら飛ばす。
 */
class BenchmarkResultParseTest {
    @Test
    fun parsesCliJsonWithDiagnostics() {
        val path = System.getenv("MB_CLI_JSON")
        assumeTrue("MB_CLI_JSON is not set; skipped", !path.isNullOrEmpty())
        val json = File(path!!).readText(Charsets.UTF_8)

        val result = BenchmarkResult.parse(json)  // 例外が出ないこと

        assertTrue("tests is empty", result.tests.isNotEmpty())
        assertTrue("summaryParts is empty", result.summaryParts.isNotEmpty())
        assertTrue("sweep (diagnostics.matmul_sweep) is empty", result.sweep.isNotEmpty())

        // schema 7 で足したキー。パーサは省略時の値で読むので、キーがあること自体も確かめる
        val root = JSONObject(json)
        assertEquals("schema_version", 9, root.getInt("schema_version"))
        for (key in listOf("interrupted", "interruption", "input")) {
            assertTrue("$key is missing", root.has(key))
        }
        assertFalse("interrupted (the CLI run is not interrupted)", result.interrupted)
        assertEquals("interruption", "", result.interruption)
        assertEquals("interrupted", root.getBoolean("interrupted"), result.interrupted)
        assertEquals("interruption", root.getString("interruption"), result.interruption)

        // schema 8 (固定時間方式): 窓ごとの値と、1 単位あたりの時間
        val t = result.tests.first()
        val tj = root.getJSONArray("tests").getJSONObject(0)
        assertTrue("median_ns_per_unit", t.medianNsPerUnit > 0)
        assertEquals("median_ns_per_unit", tj.getLong("median_ns_per_unit"), t.medianNsPerUnit)
        assertEquals("reference_ns_per_unit", tj.getLong("reference_ns_per_unit"), t.referenceNsPerUnit)
        assertEquals("window_ms", 200, t.windowMs)
        assertEquals("windows (warmup 1 + measured 5)", 6, t.windows.size)
        assertTrue("first window is the warmup", t.windows.first().warmup)
        assertTrue("measured windows have units", t.windows.drop(1).all { it.units > 0 && it.nsPerUnit > 0 })
        // ピーク段階は回復待ちの確認を 1 回以上する
        if (t.phase == "peak") assertTrue("check_ghz is empty", t.checkGhz.isNotEmpty())
        for (key in listOf("check_ghz", "recheck_budget_exhausted", "attempt_log", "checksum_ok")) {
            assertTrue("tests[0].$key is missing", tj.has(key))
        }
        for (key in listOf("median_ns", "runs_ns", "run_details", "reference_ns")) {
            assertFalse("tests[0].$key should be gone in schema 8", tj.has(key))
        }

        // schema 9: 状態の判定のクロックの求め方と、判定に使わない平均の値
        assertEquals("config.check_clock", "worker_max", result.checkClock)
        assertEquals("check_mean_ghz has one value per check", t.checkGhz.size, t.checkMeanGhz.size)
        val config = root.getJSONObject("config")
        for (key in listOf("start_touch_mean_ghz", "baseline_mean_ghz")) {
            assertTrue("config.$key is missing", config.has(key))
        }
        assertTrue("config.precondition.mean_ghz is missing", config.getJSONObject("precondition").has("mean_ghz"))
        assertTrue("tests[0].check_mean_ghz is missing", tj.has("check_mean_ghz"))
    }
}
