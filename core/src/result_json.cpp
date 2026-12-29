#include "json_writer.h"
#include "mobilebench/result.h"

namespace mb {

namespace {

using detail::JsonWriter;

template <class T>
void write_int_array(JsonWriter& w, const std::vector<T>& values) {
  w.begin_inline_array();
  for (auto v : values) w.value(static_cast<std::int64_t>(v));
  w.end_array();
}

void write_fixed_array(JsonWriter& w, const std::vector<double>& values, int decimals) {
  w.begin_inline_array();
  for (double v : values) w.value_fixed(v, decimals);
  w.end_array();
}

// ワーカーごとのクロック (tests[].workers、diagnostics.matmul_sweep[].mt_workers)。units は掃引でだけ出す
void write_workers(JsonWriter& w, const std::vector<WorkerTelemetry>& workers, bool with_units) {
  w.begin_array();
  for (const auto& wk : workers) {
    w.begin_object();
    w.key("worker"); w.value(wk.worker);
    if (with_units) {
      w.key("units"); w.value(wk.units);
    }
    w.key("ghz_before"); w.value_fixed(wk.ghz_before, 3);
    w.key("ghz_after"); w.value_fixed(wk.ghz_after, 3);
    if (wk.ghz_load_avg > 0) {
      w.key("ghz_load_avg"); w.value_fixed(wk.ghz_load_avg, 3);
      w.key("ghz_load_max"); w.value_fixed(wk.ghz_load_max, 3);
    }
    w.end_object();
  }
  w.end_array();
}

void write_windows(JsonWriter& w, const std::vector<WindowRecord>& windows) {
  w.begin_array();
  for (const auto& win : windows) {
    w.begin_object();
    w.key("warmup"); w.value(win.warmup);
    w.key("units"); w.value(win.units);
    w.key("ns_per_unit"); w.value(win.ns_per_unit);
    w.key("units_per_sec"); w.value_fixed(win.units_per_sec, 3);
    w.key("workers");
    w.begin_array();
    for (const auto& x : win.workers) {
      w.begin_inline_object();
      w.key("units"); w.value(x.units);
      w.key("ns"); w.value(x.ns);
      w.key("cpus"); write_int_array(w, x.cpus);
      w.key("unit_ns_min"); w.value(x.unit_ns_min);
      w.key("unit_ns_max"); w.value(x.unit_ns_max);
      w.end_object();
    }
    w.end_array();
    w.end_object();
  }
  w.end_array();
}

void write_attempts(JsonWriter& w, const std::vector<AttemptRecord>& attempts) {
  w.begin_array();
  for (const auto& a : attempts) {
    w.begin_object();
    w.key("attempt"); w.value(a.attempt);
    w.key("adopted"); w.value(a.adopted);
    w.key("wait_ms"); w.value(a.wait_ms);
    w.key("check_ghz"); write_fixed_array(w, a.check_ghz, 3);
    w.key("check_mean_ghz"); write_fixed_array(w, a.check_mean_ghz, 3);
    w.key("recovered"); w.value(a.recovered);
    w.key("recheck_budget_exhausted"); w.value(a.recheck_budget_exhausted);
    w.key("valid"); w.value(a.valid);
    w.key("stable"); w.value(a.stable);
    w.key("spread"); w.value_fixed(a.spread, 4);
    w.key("median_ns_per_unit"); w.value(a.median_ns_per_unit);
    w.key("ns_per_unit"); write_int_array(w, a.ns_per_unit);
    w.key("units"); write_int_array(w, a.units);
    w.key("touches"); w.value(a.touches);
    w.key("t_start_ms"); w.value(a.t_start_ms);
    w.end_object();
  }
  w.end_array();
}

void write_conditions(JsonWriter& w, const Conditions& c) {
  w.begin_object();
  for (const auto& [k, v] : c) {
    w.key(k);
    w.value(v);
  }
  w.end_object();
}

void write_topology(JsonWriter& w, const CpuTopology& t) {
  w.begin_object();
  w.key("source"); w.value(t.source);
  w.key("max_khz"); write_int_array(w, t.max_khz);
  w.key("capacity"); write_int_array(w, t.capacity);
  w.key("caches");
  w.begin_array();
  for (const auto& c : t.caches) {
    w.begin_object();
    w.key("level"); w.value(c.level);
    w.key("type"); w.value(c.type);
    w.key("size_bytes"); w.value(c.size_bytes);
    w.key("shared_cpus"); w.value(c.shared_cpus);
    w.end_object();
  }
  w.end_array();
  w.key("perf_levels");
  w.begin_array();
  for (const auto& pl : t.perf_levels) {
    w.begin_object();
    w.key("name"); w.value(pl.name);
    w.key("logical_cpus"); w.value(pl.logical_cpus);
    w.key("l1d_bytes"); w.value(pl.l1d_bytes);
    w.key("l2_bytes"); w.value(pl.l2_bytes);
    w.key("cpus_per_l2"); w.value(pl.cpus_per_l2);
    w.end_object();
  }
  w.end_array();
  w.end_object();
}

void write_diagnostics(JsonWriter& w, const Diagnostics& d) {
  w.begin_object();
  w.key("boost");
  w.begin_array();
  for (const auto& b : d.boost) {
    std::vector<std::int64_t> t_ms;
    std::vector<int> cpus;
    std::vector<double> unit_ms, ghz;
    for (const auto& s : b.samples) {
      t_ms.push_back(s.t_ms);
      cpus.push_back(s.cpu);
      unit_ms.push_back(s.unit_ms);
      ghz.push_back(s.ghz);
    }
    w.begin_object();
    w.key("idle_ms"); w.value(b.idle_ms);
    w.key("t_ms"); write_int_array(w, t_ms);
    w.key("unit_ms"); write_fixed_array(w, unit_ms, 2);
    w.key("cpu"); write_int_array(w, cpus);
    w.key("ghz"); write_fixed_array(w, ghz, 2);
    w.end_object();
  }
  w.end_array();
  w.key("clock_probe");
  w.begin_object();
  w.key("workers"); w.value(d.clock_probe.workers);
  w.key("rest_ms"); w.value(d.clock_probe.rest_ms);
  w.key("load_ms"); w.value(d.clock_probe.load_ms);
  w.key("inload_at_ms"); w.value(d.clock_probe.inload_at_ms);
  w.key("samples");
  w.begin_array();
  for (const auto& s : d.clock_probe.samples) {
    w.begin_object();
    w.key("t_ms"); w.value(s.t_ms);
    w.key("current_ghz"); w.value_fixed(s.current_ghz, 3);
    w.key("current_min"); w.value_fixed(s.current_min, 3);
    w.key("current_max"); w.value_fixed(s.current_max, 3);
    w.key("inload_ghz"); w.value_fixed(s.inload_ghz, 3);
    w.key("inload_min"); w.value_fixed(s.inload_min, 3);
    w.key("inload_max"); w.value_fixed(s.inload_max, 3);
    w.end_object();
  }
  w.end_array();
  w.end_object();
  w.key("clusters");
  w.begin_array();
  for (const auto& c : d.clusters) {
    w.begin_object();
    w.key("cpus"); write_int_array(w, c.cpus);
    w.key("max_khz"); w.value(c.max_khz);
    w.key("capacity"); w.value(c.capacity);
    w.key("measures");
    w.begin_array();
    for (const auto& m : c.measures) {
      w.begin_object();
      w.key("kernel"); w.value(m.kernel);
      w.key("threads"); w.value(m.threads);
      w.key("pinned"); w.value(m.pinned);
      w.key("units_per_thread"); w.value(m.units_per_thread);
      w.key("ms_per_unit"); w.value_fixed(m.ms_per_unit, 4);
      w.key("max_ms_per_unit"); w.value_fixed(m.max_ms_per_unit, 4);
      w.key("ghz_load"); w.value_fixed(m.ghz_load, 3);
      w.key("mcycles_per_unit"); w.value_fixed(m.mcycles_per_unit, 3);
      w.key("gflops"); w.value_fixed(m.gflops, 3);
      w.key("flops_per_cycle"); w.value_fixed(m.flops_per_cycle, 3);
      w.key("cpus"); write_int_array(w, m.cpus);
      if (!m.error.empty()) {
        w.key("error"); w.value(m.error);
      }
      w.end_object();
    }
    w.end_array();
    w.end_object();
  }
  w.end_array();
  w.key("matmul_sweep");
  w.begin_array();
  for (const auto& p : d.matmul_sweep) {
    w.begin_object();
    w.key("n"); w.value(p.n);
    w.key("threads"); w.value(p.threads);
    w.key("st_working_set_bytes"); w.value(p.st_working_set_bytes);
    w.key("mt_working_set_bytes"); w.value(p.mt_working_set_bytes);
    w.key("st_gflops"); w.value_fixed(p.st_gflops, 3);
    w.key("mt_gflops"); w.value_fixed(p.mt_gflops, 3);
    w.key("valid"); w.value(p.valid);
    w.key("st_ghz_load"); w.value_fixed(p.st_ghz_load, 3);
    w.key("mt_ghz_load"); w.value_fixed(p.mt_ghz_load, 3);
    w.key("st_cpus"); write_int_array(w, p.st_cpus);
    w.key("mt_workers"); write_workers(w, p.mt_workers, /*with_units=*/true);
    w.end_object();
  }
  w.end_array();
  w.key("conditions_before"); write_conditions(w, d.conditions_before);
  w.key("conditions_after"); write_conditions(w, d.conditions_after);
  w.key("freq_samples");
  w.begin_object();
  w.key("interval_ms"); w.value(d.freq.interval_ms);
  w.key("t_ms"); write_int_array(w, d.freq.t_ms);
  w.key("khz");
  w.begin_array();
  for (const auto& row : d.freq.khz) write_int_array(w, row);
  w.end_array();
  w.end_object();
  w.end_object();
}

}  // namespace

// JSON スキーマ (schema_version を変えたら UI 側のパーサも更新すること)
//
// {
//   "schema_version": 9,
//   "benchmark_version": "0.4.0",
//   "score_formula": "reference_ns_per_unit / median_ns_per_unit * 1000",
//   "overall_score": 1234.567,          // 最初の段階 (peak) のスコア (各テストスコアの幾何平均)
//   "scores": { "peak": {...}, "sustained": {...}, "retention" },
//   "valid": true, "cancelled": false, "interrupted": false, "interruption": "",
//   "input": { "touches": 0, "touch_ms": [...] },   // 計測中の画面へのタッチ (判定には使わない)
//   "config": { "warmup_windows": 1, "measured_windows": 5, "logical_cores": 8, "diagnostics",
//               "check_clock": "worker_max", "start_touch_ghz", "start_touch_mean_ghz", "start_wait_ms",
//               "baseline_ghz", "baseline_mean_ghz",
//               "recheck": { "max_per_attempt", "interval_ms", "budget_ms", "used_ms", "exhausted" },
//               "precondition": { "ms", "ghz", "mean_ghz", "settled" } },
//   "build":  { "os", "arch", "compiler", "flags_profile", "flags", "optimized" },
//   "device": { ...プラットフォーム層から渡された情報... },
//   "tests": [ { "phase", "id", "name", "category", "threads", "window_ms", "reference_ns_per_unit",
//                "median_ns_per_unit", "score", "valid", "checksum_ok", "stable", "spread", "attempts", "ghz",
//                "wait_ms", "recovered", "recovery_ghz", "check_ghz", "check_mean_ghz", "recheck_budget_exhausted",
//                "touches",
//                "checksum", "expected_checksum", "t_start_ms", "cpu_khz_before", "cpu_khz_after", "cpu_cap_khz",
//                "workers": [ { "worker", "ghz_before", "ghz_after" } ],
//                "windows": [ { "warmup", "units", "ns_per_unit", "units_per_sec",
//                               "workers": [ { "units", "ns", "cpus", "unit_ns_min", "unit_ns_max" } ] } ],
//                "attempt_log": [ { "attempt", "adopted", "wait_ms", "check_ghz", "check_mean_ghz", ... } ] } ],
//   "cpu_topology": { "source", "max_khz", "capacity", "caches", "perf_levels" },
//   "diagnostics": { "boost", "clock_probe", "clusters", "matmul_sweep", "freq_samples", ... }   // 診断モード時のみ
//   "summary_parts": [ "...", ... ], "summary_text": "..."
// }
// schema 2 (benchmark 0.1.1): run_details / cpu_topology / diagnostics を追加
// schema 3 (benchmark 0.1.1): cpu_cap_khz / conditions_before,after / summary_text を追加。
//                             数値配列を 1 行で出力 (計測区間は変更なし)
// schema 4 (benchmark 0.1.1): diagnostics に boost / clusters、負荷中クロック (ghz_load_*) を追加
// schema 5 (benchmark 0.2.0): peak / sustained の 2 段階。scores / config.baseline_ghz / config.precondition、
//                             tests[].phase / stable / spread / attempts / ghz / wait_ms / recovered を追加
// schema 6 (benchmark 0.2.1): 要約をパートに分割 (summary_parts。summary_text は全パートをつないだもの)。
//                             started_utc、diagnostics.clock_probe を追加。diagnostics.clusters[].measures[].kernel に
//                             "sieve1m" / "matmul576" が加わった。device に OS のビルド (os_build など) が入る
// schema 7 (benchmark 0.2.2): interrupted / interruption (前面を離れたなどの中断)、input (画面へのタッチの数と時刻)、
//                             tests[].touches、diagnostics.clock_probe.inload_at_ms と samples[].inload_ghz / inload_min /
//                             inload_max を追加。diagnostics.clock_probe.count_from_ms と samples[].counted_* を削除
// schema 8 (benchmark 0.3.0): 固定時間方式 (docs/PHASE1_PLAN.md P3.14)。score_formula を 1 単位あたりの時間の式に。
//                             config.warmup_runs / measured_runs を warmup_windows / measured_windows に。
//                             config.start_touch_ghz / start_wait_ms / recheck を追加。
//                             tests[].reference_ns / warmup_ns / runs_ns / median_ns / run_details を削除し、
//                             window_ms / reference_ns_per_unit / median_ns_per_unit / checksum_ok / check_ghz /
//                             recheck_budget_exhausted / t_start_ms / cpu_khz_* / cpu_cap_khz / workers / windows /
//                             attempt_log を追加。tests[].category は "cpu_single" / "cpu_multi"。
//                             diagnostics.clusters[].measures[].max_ms_per_unit を追加し、kernel の "matmul576" を
//                             "matmul576p" (n=576 の 1 片) に。diagnostics.matmul_sweep[] の st_units / mt_units /
//                             st_runs_ns / mt_runs_ns / st_median_ns / mt_median_ns を削除
// schema 9 (benchmark 0.4.0): 状態の判定のクロック (start_touch_ghz / baseline_ghz / precondition.ghz / check_ghz /
//                             recovery_ghz) を、ワーカーごとの推定値の平均から最大に替えた (docs/DESIGN.md §5.5)。
//                             config.check_clock ("worker_max") と、判定に使わない平均の値 (config.start_touch_mean_ghz /
//                             baseline_mean_ghz / precondition.mean_ghz、tests[].check_mean_ghz、
//                             attempt_log[].check_mean_ghz) を追加
std::string to_json(const SuiteResult& r, bool pretty) {
  detail::JsonWriter w(pretty);
  w.begin_object();
  w.key("schema_version"); w.value(9);
  w.key("benchmark_version"); w.value(r.benchmark_version);
  w.key("started_utc"); w.value(r.started_utc);
  w.key("score_formula"); w.value("reference_ns_per_unit / median_ns_per_unit * 1000");
  w.key("overall_score"); w.value_fixed(r.overall_score, 3);  // = scores.peak.score (互換用)
  w.key("scores");
  w.begin_object();
  for (const auto& ph : r.phases) {
    w.key(ph.name);
    w.begin_object();
    w.key("score"); w.value_fixed(ph.score, 3);
    w.key("valid"); w.value(ph.valid);
    w.key("stable"); w.value(ph.stable);
    w.end_object();
  }
  w.key("retention"); w.value_fixed(r.retention, 4);
  w.end_object();
  w.key("valid"); w.value(r.valid);
  w.key("cancelled"); w.value(r.cancelled);
  w.key("interrupted"); w.value(r.interrupted);
  w.key("interruption"); w.value(r.interruption);
  w.key("input");
  w.begin_object();
  w.key("touches"); w.value(r.input.touches);
  w.key("touch_ms"); write_int_array(w, r.input.touch_ms);
  w.end_object();

  w.key("config");
  w.begin_object();
  w.key("warmup_windows"); w.value(r.warmup_windows);
  w.key("measured_windows"); w.value(r.measured_windows);
  w.key("logical_cores"); w.value(r.logical_cores);
  w.key("diagnostics"); w.value(r.diagnostics_enabled);
  w.key("check_clock"); w.value(kCheckClock);
  w.key("start_touch_ghz"); w.value_fixed(r.start_touch_ghz, 3);
  w.key("start_touch_mean_ghz"); w.value_fixed(r.start_touch_mean_ghz, 3);
  w.key("start_wait_ms"); w.value(r.start_wait_ms);
  w.key("baseline_ghz"); w.value_fixed(r.baseline_ghz, 3);
  w.key("baseline_mean_ghz"); w.value_fixed(r.baseline_mean_ghz, 3);
  w.key("recheck");
  w.begin_object();
  w.key("max_per_attempt"); w.value(r.recheck.max_per_attempt);
  w.key("interval_ms"); w.value(r.recheck.interval_ms);
  w.key("budget_ms"); w.value(r.recheck.budget_ms);
  w.key("used_ms"); w.value(r.recheck.used_ms);
  w.key("exhausted"); w.value(r.recheck.exhausted);
  w.end_object();
  w.key("precondition");
  w.begin_object();
  w.key("ms"); w.value(r.precondition.ms);
  w.key("ghz"); w.value_fixed(r.precondition.ghz, 3);
  w.key("mean_ghz"); w.value_fixed(r.precondition.mean_ghz, 3);
  w.key("settled"); w.value(r.precondition.settled);
  w.end_object();
  w.end_object();

  w.key("build");
  w.begin_object();
  w.key("os"); w.value(r.build.os);
  w.key("arch"); w.value(r.build.arch);
  w.key("compiler"); w.value(r.build.compiler);
  w.key("flags_profile"); w.value(r.build.flags_profile);
  w.key("flags"); w.value(r.build.flags);
  w.key("optimized"); w.value(r.build.optimized);
  w.end_object();

  w.key("device");
  w.begin_object();
  for (const auto& [k, v] : r.device) {
    w.key(k);
    w.value(v);
  }
  w.end_object();

  w.key("cpu_topology");
  write_topology(w, r.topology);

  w.key("tests");
  w.begin_array();
  for (const auto& t : r.tests) {
    w.begin_object();
    w.key("phase"); w.value(t.phase);
    w.key("id"); w.value(t.id);
    w.key("name"); w.value(t.name);
    w.key("category"); w.value(t.category);
    w.key("threads"); w.value(t.threads);
    w.key("window_ms"); w.value(t.window_ms);
    w.key("reference_ns_per_unit"); w.value(t.reference_ns_per_unit);
    w.key("median_ns_per_unit"); w.value(t.median_ns_per_unit);
    w.key("score"); w.value_fixed(t.score, 3);
    w.key("valid"); w.value(t.valid);
    w.key("checksum_ok"); w.value(t.checksum_ok);
    w.key("stable"); w.value(t.stable);
    w.key("spread"); w.value_fixed(t.spread, 4);
    w.key("attempts"); w.value(t.attempts);
    w.key("ghz"); w.value_fixed(t.ghz, 3);
    w.key("wait_ms"); w.value(t.wait_ms);
    w.key("recovered"); w.value(t.recovered);
    w.key("recovery_ghz"); w.value_fixed(t.recovery_ghz, 3);
    w.key("check_ghz"); write_fixed_array(w, t.check_ghz, 3);
    w.key("check_mean_ghz"); write_fixed_array(w, t.check_mean_ghz, 3);
    w.key("recheck_budget_exhausted"); w.value(t.recheck_budget_exhausted);
    w.key("touches"); w.value(t.touches);
    // 64bit 値は JavaScript/Swift の Double で精度落ちしないよう文字列で出す
    w.key("checksum"); w.value(std::to_string(t.checksum));
    w.key("expected_checksum"); w.value(std::to_string(t.expected_checksum));
    if (!t.error.empty()) {
      w.key("error");
      w.value(t.error);
    }
    w.key("t_start_ms"); w.value(t.t_start_ms);
    w.key("cpu_khz_before"); write_int_array(w, t.cpu_khz_before);
    w.key("cpu_khz_after"); write_int_array(w, t.cpu_khz_after);
    w.key("cpu_cap_khz"); write_int_array(w, t.cpu_cap_khz);
    w.key("conditions_before"); write_conditions(w, t.conditions_before);
    w.key("conditions_after"); write_conditions(w, t.conditions_after);
    w.key("workers"); write_workers(w, t.workers, /*with_units=*/false);
    w.key("windows"); write_windows(w, t.windows);
    w.key("attempt_log"); write_attempts(w, t.attempt_log);
    w.end_object();
  }
  w.end_array();

  if (r.diagnostics_enabled) {
    w.key("diagnostics");
    write_diagnostics(w, r.diagnostics);
  }

  // チャット等に貼るための要約 (内容は JSON の他のフィールドと同じ情報)。パートごとにコピーする
  w.key("summary_parts");
  w.begin_array();
  for (const auto& part : r.summary_parts) w.value(part);
  w.end_array();
  w.key("summary_text"); w.value(r.summary_text);

  w.end_object();
  return w.str();
}

}  // namespace mb
