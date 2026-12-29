// 要約の分割 (docs/DESIGN.md §5.6) と、0.2.1 で診断に足した計測のテスト。
#include <algorithm>
#include <chrono>
#include <atomic>
#include <set>
#include <string>
#include <vector>

#include "clock_probe.h"
#include "diagnostics.h"
#include "mini_test.h"
#include "mobilebench/runner.h"
#include "mobilebench/version.h"
#include "summary.h"
#include "tests/cpu_kernels.h"

using namespace mb;

namespace {

std::vector<std::string> split_lines(const std::string& text) {
  std::vector<std::string> lines;
  size_t pos = 0;
  while (pos < text.size()) {
    size_t nl = text.find('\n', pos);
    if (nl == std::string::npos) nl = text.size();
    lines.push_back(text.substr(pos, nl - pos));
    pos = nl + 1;
  }
  return lines;
}

bool starts_with(const std::string& s, const std::string& prefix) { return s.rfind(prefix, 0) == 0; }

WorkerTelemetry worker(int id, std::int64_t units) {
  WorkerTelemetry w;
  w.worker = id;
  w.units = units;
  w.ghz_before = 2.345;
  w.ghz_after = 2.456;
  return w;
}

WindowWorkerTelemetry window_worker(std::int64_t units, int cpu) {
  WindowWorkerTelemetry x;
  x.units = units;
  x.ns = 200'123'456;
  x.cpus = {cpu, (cpu + 3) % 16};
  x.unit_ns_min = 1'234'567;
  x.unit_ns_max = 12'345'678;
  return x;
}

// §5.6 の 7: テスト 9 本 x 2 段階、診断あり、論理コア 16 個 (周波数がすべて違う)。
// 0.3.0 (docs/PHASE1_PLAN.md P4.4 の作業 4): どのテストも 3 回測り、採用しなかった回が 2 つある
SuiteResult large_result() {
  constexpr int kCores = 16;
  SuiteResult r;
  r.benchmark_version = kBenchmarkVersion;
  r.started_utc = "2026-11-15T01:23:45Z";
  r.device = {{"app_version", "0.2.2"}, {"app_build", "123"}, {"git_sha", "abcdef0"}, {"manufacturer", "Maker"},
              {"model", "Model-X"}, {"soc_model", "SOC1234"}, {"platform", "android"}, {"os_version", "16"},
              {"os_build", "BP2A.250605.031.A3 release-keys"}, {"os_build_id", "BP2A.250605.031.A3"},
              {"os_incremental", "1234567890"}, {"os_security_patch", "2026-10-05"},
              {"os_fingerprint", "maker/model_x/model_x:16/BP2A.250605.031.A3/1234567890:user/release-keys"}};
  r.build.arch = "arm64";
  r.build.compiler = "clang 18.0.3 (https://android.googlesource.com/toolchain/llvm-project)";
  r.build.flags = "-O2 -ffp-contract=on";
  r.build.optimized = true;
  r.warmup_windows = 1;
  r.measured_windows = 5;
  r.start_touch_ghz = 3.5;
  r.start_wait_ms = 10000;
  r.baseline_ghz = 2.4;
  r.baseline_mean_ghz = 2.26;
  r.recheck = {2, 3000, 30000, 30000, true};
  r.logical_cores = kCores;
  r.diagnostics_enabled = true;
  r.phases = {{"peak", 1234.5, true, true}, {"sustained", 1100.0, true, false}};
  r.interrupted = true;
  r.interruption = "left_foreground";
  r.input.touches = 250;
  for (std::size_t i = 0; i < kMaxTouchTimes; ++i) r.input.touch_ms.push_back(123'456 + static_cast<std::int64_t>(i) * 1000);
  for (int c = 0; c < kCores; ++c) {
    r.topology.max_khz.push_back(1'000'000 + c * 123'400);
    r.topology.capacity.push_back(100 + c * 50);
  }
  const Conditions base{{"battery_level", "68"}, {"battery_temp_c", "25.0"}, {"charging", "false"},
                        {"power_save", "false"}, {"thermal_headroom_10s", "0.31"}, {"thermal_status", "NONE"}};
  for (const char* phase : {"peak", "sustained"}) {
    for (int i = 0; i < 9; ++i) {
      TestResult t;
      t.phase = phase;
      t.id = "cpu.test" + std::to_string(i) + (i % 2 ? ".multi" : ".single");
      t.threads = i % 2 ? kCores : 1;
      t.window_ms = 200;
      t.reference_ns_per_unit = 1'330'000;
      t.median_ns_per_unit = 12'345'678;
      t.score = 999.9;
      t.spread = 0.123;
      t.attempts = 3;
      t.ghz = 2.51;
      const bool peak = std::string(phase) == "peak";
      t.wait_ms = peak ? 8000 : -1;
      t.recovered = i != 3;
      t.recheck_budget_exhausted = i == 5;
      t.recovery_ghz = 2.2;
      if (peak) t.check_ghz = {2.11, 2.12, 2.13};
      if (peak) t.check_mean_ghz = {1.91, 1.92, 1.93};  // 要約には出さない (JSON だけ)
      t.touches = 99;
      t.valid = true;
      t.conditions_before = base;
      t.conditions_after = base;
      t.conditions_after["thermal_headroom_10s"] = "0.3" + std::to_string(i);
      t.conditions_after["battery_temp_c"] = "26." + std::to_string(i);
      for (int c = 0; c < kCores; ++c) {
        t.cpu_khz_after.push_back(900'000 + c * 100'000);
        // 偶数番のテストだけ、上限が最大周波数と違う
        t.cpu_cap_khz.push_back(i % 2 ? r.topology.max_khz[static_cast<size_t>(c)] : 800'000 + c * 10'000);
      }
      for (int w = 0; w < t.threads; ++w) t.workers.push_back(worker(w, 750 + w));
      for (int k = 0; k < 6; ++k) {
        WindowRecord win;
        win.warmup = k == 0;
        win.units = 12'345 + k;
        win.ns_per_unit = 12'345'678 + k;
        win.units_per_sec = 81.0;
        for (int w = 0; w < t.threads; ++w) win.workers.push_back(window_worker(100 + w, w));
        t.windows.push_back(std::move(win));
      }
      for (int a = 1; a <= 3; ++a) {
        AttemptRecord rec;
        rec.attempt = a;
        rec.adopted = a == 2;
        rec.wait_ms = t.wait_ms;
        rec.check_ghz = t.check_ghz;
        rec.check_mean_ghz = t.check_mean_ghz;
        rec.recovered = t.recovered;
        rec.recheck_budget_exhausted = t.recheck_budget_exhausted;
        rec.valid = a != 3;
        rec.spread = 0.2;
        rec.median_ns_per_unit = 12'345'678;
        rec.ns_per_unit = {12'345'671, 12'345'672, 12'345'673, 12'345'674, 12'345'675};
        rec.units = {12'345, 12'346, 12'347, 12'348, 12'349};
        rec.touches = 33;
        t.attempt_log.push_back(rec);
      }
      r.tests.push_back(std::move(t));
    }
  }
  auto& d = r.diagnostics;
  d.conditions_before = base;
  d.conditions_after = base;
  d.conditions_after["battery_temp_c"] = "28.0";
  for (int idle : {1000, 4000}) {
    BoostTrace b;
    b.idle_ms = idle;
    for (int t = 0; t < 2000; t += 60) b.samples.push_back({t, 62.4, 7, 2.51});
    d.boost.push_back(b);
  }
  d.clock_probe.workers = kCores;
  d.clock_probe.rest_ms = 2000;
  d.clock_probe.load_ms = 100;
  d.clock_probe.inload_at_ms = 85;
  for (int i = 0; i < 12; ++i) d.clock_probe.samples.push_back({i * 2100, 2.27, 1.80, 2.52, 2.11, 1.80, 2.51});
  for (const auto& cpus : detail::cpu_clusters(r.topology, kCores)) {
    ClusterResult c;
    c.cpus = cpus;
    c.max_khz = r.topology.max_khz[static_cast<size_t>(cpus.front())];
    c.capacity = r.topology.capacity[static_cast<size_t>(cpus.front())];
    for (const char* k : {"sieve", "matmul128", "sieve1m", "matmul576p", "sieve1m@0", "sieve1m@16", "sieve1m@32",
                          "sieve1m@48"}) {
      for (int threads : {1, static_cast<int>(cpus.size())}) {
        ClusterMeasure m;
        m.kernel = k;
        m.threads = threads;
        m.pinned = true;
        m.ms_per_unit = 62.61;
        m.max_ms_per_unit = 99.99;
        m.ghz_load = 2.5;
        m.mcycles_per_unit = 156.6;
        if (k[0] == 'm') {
          m.gflops = 5.76;
          m.flops_per_cycle = 2.3;
        }
        m.cpus = cpus;
        c.measures.push_back(m);
      }
    }
    d.clusters.push_back(c);
  }
  for (int n : {64, 128, 192, 256, 384, 576, 768}) {
    MatmulSweepPoint p;
    p.n = n;
    p.threads = kCores;
    p.st_working_set_bytes = 98304;
    p.mt_working_set_bytes = 589824;
    p.st_gflops = 7.3;
    p.mt_gflops = 30.1;
    p.valid = true;
    for (int w = 0; w < kCores; ++w) p.mt_workers.push_back(worker(w, 40 + w));
    p.st_ghz_load = 2.51;
    p.mt_ghz_load = 2.2;
    p.st_cpus = {7};
    d.matmul_sweep.push_back(p);
  }
  d.freq.interval_ms = 100;
  for (int s = 0; s < 50; ++s) {
    std::vector<std::int64_t> row;
    for (int c = 0; c < kCores; ++c) row.push_back(500'000 + c * 100'000 + s * 1000);
    d.freq.khz.push_back(row);
    d.freq.t_ms.push_back(s * 100);
  }
  return r;
}

// パートを検査し、見出しと終端の行を除いた本文の行を返す
std::vector<std::string> check_parts(const std::vector<std::string>& parts, const std::string& header,
                                     std::size_t max_chars) {
  std::vector<std::string> body;
  const std::string n = std::to_string(parts.size());
  for (size_t i = 0; i < parts.size(); ++i) {
    const std::string& part = parts[i];
    const std::string label = "part " + std::to_string(i + 1) + "/" + n;
    EXPECT_TRUE(part.size() <= max_chars);
    EXPECT_TRUE(!part.empty() && part.back() == '\n');
    auto lines = split_lines(part);
    EXPECT_TRUE(lines.size() >= 3);
    if (lines.size() < 3) continue;
    EXPECT_EQ(lines.front(), header + " | " + label);
    // 終端の行の chars は、見出しから終端の行の直前まで (改行を含む) の文字数
    const std::string& end = lines.back();
    const std::string end_prefix = "END " + label + " chars=";
    EXPECT_TRUE(starts_with(end, end_prefix));
    const std::size_t before_end = part.size() - end.size() - 1;
    EXPECT_EQ(end.substr(end_prefix.size()), std::to_string(detail::utf8_char_count(part.substr(0, before_end))));
    body.insert(body.end(), lines.begin() + 1, lines.end() - 1);
  }
  return body;
}

}  // namespace

TEST(summary_parts_fit_limit_and_keep_every_line) {
  const SuiteResult r = large_result();
  const auto parts = make_summary_parts(r);
  EXPECT_TRUE(parts.size() >= 2);
  const auto body = check_parts(parts, detail::summary_run_header(r), kSummaryPartMaxChars);
  // つなぐと全部の行がそろう (順番も同じ)
  std::vector<std::string> expected;
  for (const auto& b : detail::summary_blocks(r)) expected.insert(expected.end(), b.begin(), b.end());
  EXPECT_TRUE(body == expected);
  // テストの行と診断の各項目がそろっている
  int test_heads = 0, clusters = 0;
  for (const auto& l : body) {
    if (starts_with(l, "[peak ") || starts_with(l, "[sustained ")) ++test_heads;
    if (starts_with(l, "  cpu") && l.back() == ':') ++clusters;
  }
  EXPECT_EQ(test_heads, 18);
  EXPECT_EQ(clusters, 16);
  EXPECT_TRUE(std::find(body.begin(), body.end(), "[diagnostics] cond = -> battery_temp_c=28.0") != body.end());
  EXPECT_TRUE(starts_with(body.back(), "  freq min/max MHz (50 samples @100ms)"));
  EXPECT_EQ(make_summary_text(r), [&] {
    std::string s;
    for (const auto& p : parts) s += p;
    return s;
  }());
}

TEST(summary_blocks_are_not_split_across_parts) {
  const SuiteResult r = large_result();
  const auto parts = make_summary_parts(r);
  // 本文の各行が、どのパートに入ったか (見出しと終端の行を除く)
  std::vector<size_t> part_of_line;
  for (size_t i = 0; i < parts.size(); ++i) {
    const auto lines = split_lines(parts[i]);
    for (size_t k = 1; k + 1 < lines.size(); ++k) part_of_line.push_back(i);
  }
  // まとまり (テスト 1 本、診断の 1 項目) の行は、すべて同じパートにある
  size_t offset = 0;
  for (const auto& block : detail::summary_blocks(r)) {
    EXPECT_TRUE(offset + block.size() <= part_of_line.size());
    if (offset + block.size() > part_of_line.size()) break;
    for (size_t k = 1; k < block.size(); ++k) EXPECT_EQ(part_of_line[offset + k], part_of_line[offset]);
    offset += block.size();
  }
  EXPECT_EQ(offset, part_of_line.size());
}

TEST(summary_splits_oversized_block_by_lines) {
  const SuiteResult r = large_result();
  constexpr std::size_t kSmall = 900;  // テスト 1 本ぶんより小さい上限
  const auto parts = make_summary_parts(r, kSmall);
  const auto body = check_parts(parts, detail::summary_run_header(r), kSmall);
  std::vector<std::string> expected;
  for (const auto& b : detail::summary_blocks(r)) expected.insert(expected.end(), b.begin(), b.end());
  EXPECT_TRUE(body == expected);
}

TEST(summary_compresses_conditions_and_cap) {
  const SuiteResult r = large_result();
  const std::string text = make_summary_text(r);
  EXPECT_TRUE(text.find("\ncond(base) battery_level=68 battery_temp_c=25.0 charging=false power_save=false "
                        "thermal_headroom_10s=0.31 thermal_status=NONE\n") != std::string::npos);
  EXPECT_TRUE(text.find("\n  cond = -> battery_temp_c=26.0 thermal_headroom_10s=0.30\n") != std::string::npos);
  // cap は最大周波数と違うテスト (偶数番) の ghz の行にだけ出る
  int ghz_lines = 0, with_cap = 0, windows = 0, rejected = 0;
  for (const auto& l : split_lines(text)) {
    if (starts_with(l, "  W ") || starts_with(l, "  #")) ++windows;
    if (starts_with(l, "  rej ")) ++rejected;
    if (!starts_with(l, "  ghz ")) continue;
    ++ghz_lines;
    if (l.find(" cap ") != std::string::npos) ++with_cap;
  }
  EXPECT_EQ(ghz_lines, 18);
  EXPECT_EQ(with_cap, 2 * 5);
  EXPECT_EQ(windows, 18 * 6);
  EXPECT_EQ(rejected, 18 * 2);
  // OS のビルドの情報
  EXPECT_TRUE(text.find(" os_version") == std::string::npos);
  EXPECT_TRUE(text.find("android 16 build=BP2A.250605.031.A3 release-keys | arm64") != std::string::npos);
  EXPECT_TRUE(text.find("\nos build_id=BP2A.250605.031.A3 incremental=1234567890 security_patch=2026-10-05 "
                        "fingerprint=maker/") != std::string::npos);
}

TEST(summary_conditions_diff_marks_missing_keys) {
  SuiteResult r;
  r.benchmark_version = kBenchmarkVersion;
  TestResult a;
  a.phase = "peak";
  a.id = "a";
  a.conditions_before = {{"x", "1"}, {"y", "2"}};
  a.conditions_after = {{"x", "1"}};
  r.tests.push_back(a);
  const std::string text = make_summary_text(r);
  EXPECT_TRUE(text.find("\n  cond = -> y=(none)\n") != std::string::npos);
  // 状態が記録されていなければ cond の行は出さない
  SuiteResult empty;
  empty.tests.push_back(TestResult{});
  EXPECT_TRUE(make_summary_text(empty).find("\ncond(base)") == std::string::npos);
  EXPECT_TRUE(make_summary_text(empty).find("\n  cond ") == std::string::npos);
  // 見出しに実行の時刻が入る (取れなければ ?)
  EXPECT_TRUE(starts_with(make_summary_text(empty), "MobileBench v | app ? build ? (?) | run ? | part 1/1\n"));
}

TEST(summary_ends_with_end_line_for_single_part) {
  SuiteResult r;
  r.benchmark_version = kBenchmarkVersion;
  r.started_utc = "2026-11-15T00:00:00Z";
  const auto parts = make_summary_parts(r);
  EXPECT_EQ(parts.size(), 1u);
  check_parts(parts, detail::summary_run_header(r), kSummaryPartMaxChars);
}

TEST(utf8_char_count_counts_code_points) {
  EXPECT_EQ(detail::utf8_char_count("abc"), 3u);
  EXPECT_EQ(detail::utf8_char_count("\xE6\x97\xA5\xE6\x9C\xAC"), 2u);  // 日本
  EXPECT_EQ(detail::utf8_char_count(""), 0u);
}

// ---- 診断に足した計測 ---------------------------------------------------------------

TEST(sieve_one_million_prime_count) {
  detail::SieveScratch s;
  EXPECT_EQ(detail::count_primes_segmented(1'000'000, detail::kSieveSegmentBytes, s), 78'498u);
  EXPECT_EQ(detail::count_primes_simple(1'000'000), 78'498u);
}

TEST(cluster_measure_supports_score_units) {
  ClusterMeasure s = detail::run_cluster_measure("sieve1m", {{}}, 3);
  EXPECT_TRUE(s.error.empty());
  EXPECT_EQ(s.kernel, std::string("sieve1m"));
  EXPECT_TRUE(s.ms_per_unit > 0);
  EXPECT_TRUE(s.max_ms_per_unit >= s.ms_per_unit);
  EXPECT_EQ(s.gflops, 0.0);
  // 行列積の片: ウォームアップ (既定 81 片) の後、行列積 1 回ぶん + 途中まで。途中の行列積は finish が完成させて照合する
  ClusterMeasure m = detail::run_cluster_measure("matmul576p", {{}, {}}, 90);
  EXPECT_TRUE(m.error.empty());
  EXPECT_EQ(m.threads, 2);
  EXPECT_EQ(m.units_per_thread, 90);
  EXPECT_TRUE(m.ms_per_unit > 0);
  EXPECT_TRUE(m.max_ms_per_unit >= m.ms_per_unit);
  EXPECT_TRUE(m.gflops > 0);
  // ウォームアップを指定できる (0 = なし)
  ClusterMeasure m0 = detail::run_cluster_measure("matmul576p", {{}}, 5, 0);
  EXPECT_TRUE(m0.error.empty());
  EXPECT_TRUE(detail::run_cluster_measure("matmul576", {{}}, 1).error == "unknown kernel");  // 0.2.x の名前はない
  ClusterMeasure bad = detail::run_cluster_measure("nope", {{}}, 1);
  EXPECT_EQ(bad.error, std::string("unknown kernel"));
}

TEST(cluster_measure_supports_sieve_variants) {
  // 篩の変種 (§6 V24。0.4.0)。どれも照合が通る (上限 100 万、78,498 個)
  for (const char* k : {"sieve1m@0", "sieve1m@16", "sieve1m@32", "sieve1m@48"}) {
    ClusterMeasure v = detail::run_cluster_measure(k, {{}}, 2);
    EXPECT_TRUE(v.error.empty());
    EXPECT_EQ(v.kernel, std::string(k));
    EXPECT_TRUE(v.ms_per_unit > 0);
    EXPECT_EQ(v.gflops, 0.0);
  }
  EXPECT_EQ(detail::run_cluster_measure("sieve1m@8", {{}}, 1).error, std::string("unknown kernel"));
}

TEST(busy_spin_until_spins_until_deadline) {
  using clock = std::chrono::steady_clock;
  const auto t0 = clock::now();
  detail::busy_spin_until(t0 + std::chrono::milliseconds(20));
  EXPECT_TRUE(clock::now() - t0 >= std::chrono::milliseconds(20));
  // 過ぎた時刻なら、負荷をかけずにすぐ戻る (上限は共有環境なので緩く)
  const auto t1 = clock::now();
  detail::busy_spin_until(t1 - std::chrono::milliseconds(5));
  EXPECT_TRUE(clock::now() - t1 < std::chrono::milliseconds(100));
}

TEST(worker_clock_uses_positive_values_only) {
  // 状態の判定のクロック: 正の値の最大。平均 (記録だけ) も正の値だけから求める
  const detail::WorkerClock c = detail::summarize_worker_clock({1.80, 0.0, 2.52, 2.40, -1.0});
  EXPECT_EQ(c.max_ghz, 2.52);
  EXPECT_NEAR(c.mean_ghz, (1.80 + 2.52 + 2.40) / 3, 1e-12);
  const detail::WorkerClock one = detail::summarize_worker_clock({2.0});
  EXPECT_EQ(one.max_ghz, 2.0);
  EXPECT_EQ(one.mean_ghz, 2.0);
  // 正の値がなければ 0 (推定できない環境)
  for (const auto& v : {std::vector<double>{}, std::vector<double>{0.0, 0.0}, std::vector<double>{-1.0}}) {
    EXPECT_EQ(detail::summarize_worker_clock(v).max_ghz, 0.0);
    EXPECT_EQ(detail::summarize_worker_clock(v).mean_ghz, 0.0);
  }
}

TEST(clock_probe_inload_time) {
  EXPECT_EQ(detail::clock_probe_inload_at_ms(100), 85);  // 既定 (ピーク段階の確認と同じ 100 ms)
  EXPECT_EQ(detail::clock_probe_inload_at_ms(20), 10);   // 短い負荷では半分
  EXPECT_EQ(detail::clock_probe_inload_at_ms(30), 15);
}

TEST(clock_probe_comparison_records_current_and_inload) {
  std::atomic<bool> cancelled{false};
  int steps = 0;
  const ClockProbeComparison cp =
      detail::run_clock_probe_comparison(2, 3, 10, 20, cancelled, [&](const std::string&) { ++steps; });
  EXPECT_EQ(steps, 3);
  EXPECT_EQ(cp.workers, 2);
  EXPECT_EQ(cp.rest_ms, 10);
  EXPECT_EQ(cp.load_ms, 20);
  EXPECT_EQ(cp.inload_at_ms, 10);
  EXPECT_EQ(cp.samples.size(), 3u);
  // 各回は rest_ms 休んでから始まり、負荷は load_ms 以上かかる
  for (size_t i = 1; i < cp.samples.size(); ++i) EXPECT_TRUE(cp.samples[i].t_ms >= cp.samples[i - 1].t_ms + 30);
#if defined(__x86_64__) || defined(__aarch64__) || defined(__arm64__)
  for (const auto& s : cp.samples) {
    EXPECT_TRUE(s.current_ghz > 0.3 && s.current_ghz < 7.0);
    EXPECT_TRUE(s.inload_ghz > 0.3 && s.inload_ghz < 7.0);
    // 最小 <= 平均 <= 最大
    EXPECT_TRUE(s.current_min <= s.current_ghz + 1e-9 && s.current_ghz <= s.current_max + 1e-9);
    EXPECT_TRUE(s.inload_min <= s.inload_ghz + 1e-9 && s.inload_ghz <= s.inload_max + 1e-9);
  }
#else
  for (const auto& s : cp.samples) EXPECT_EQ(s.inload_ghz, 0.0);
#endif
  // 取り消されたら途中で止まる
  std::atomic<bool> stop{true};
  EXPECT_TRUE(detail::run_clock_probe_comparison(2, 5, 10, 20, stop, [](const std::string&) {}).samples.empty());
}

TEST(summary_probe_lines_show_current_and_candidates) {
  SuiteResult r;
  r.benchmark_version = kBenchmarkVersion;
  r.diagnostics_enabled = true;
  auto& cp = r.diagnostics.clock_probe;
  cp.workers = 8;
  cp.rest_ms = 2000;
  cp.load_ms = 100;
  cp.inload_at_ms = 85;
  cp.samples.push_back({2020, 2.308, 1.80, 2.52, 2.116, 1.80, 2.52});
  cp.samples.push_back({4120, 2.200, 1.80, 2.48, 2.100, 1.79, 2.50});
  const std::string text = make_summary_text(r);
  EXPECT_TRUE(text.find("\n  probe rest 2000ms load 100ms workers 8 | current = mean of per-worker estimate after load "
                        "(record only), (a) current-max = max of the same (used for checks), "
                        "inload = mean of per-worker estimate at 85ms while all workers keep loading "
                        "(GHz, per-worker min-max)\n") != std::string::npos);
  EXPECT_TRUE(text.find("\n    2020ms current 2.308 (1.80-2.52) inload 2.116 (1.80-2.52)\n") != std::string::npos);
  // 平均と幅: current (2.308, 2.200) -> 2.254, 4.8%。(a) current-max (2.52, 2.48) -> 2.500, 1.6%。
  // (b) inload (2.116, 2.100) -> 2.108, 0.8%。inload-max (2.52, 2.50) -> 2.510, 0.8%
  EXPECT_TRUE(text.find("\n  probe 2 samples: current mean 2.254 range 4.8% | (a) current-max mean 2.500 range 1.6% | "
                        "(b) inload mean 2.108 range 0.8% | inload-max mean 2.510 range 0.8% "
                        "(range = (max-min)/mean)\n") != std::string::npos);
}

TEST(large_summary_includes_interrupt_and_touch_lines) {
  const SuiteResult r = large_result();
  const std::string text = make_summary_text(r);
  EXPECT_TRUE(text.find(" valid=no INTERRUPTED(left_foreground) cores=16 diag=yes\n") != std::string::npos);
  EXPECT_TRUE(text.find("\ninput touches 250 at_ms 123456 124456 ") != std::string::npos);
  EXPECT_TRUE(text.find(" attempts 3 wait 8000ms chk 2.11 2.12 2.13 touches 99\n") != std::string::npos);
  EXPECT_TRUE(text.find(" attempts 3 wait 8000ms(NOT recovered) chk 2.11 2.12 2.13 touches 99\n") != std::string::npos);
  EXPECT_TRUE(text.find(" attempts 3 wait 8000ms(budget) chk ") != std::string::npos);
  EXPECT_TRUE(text.find("\nclock touch 3.50GHz -> wait 10000ms -> baseline 2.40GHz(max-worker, mean 2.26) | recheck used "
                        "30000/30000ms"
                        " | precondition 0ms -> 0.00GHz not-settled\n") != std::string::npos);
}

TEST(diagnostics_steps_include_new_measures) {
  detail::DiagnosticsOptions o;
  o.probe_samples = 12;
  // ブースト 2 + クロック比較 12 + クラスタ 3 x 16 (カーネル 8 個 x 1T と NT。0.4.0 で篩の変種 4 個を足した)
  // + 掃引 7 x 2 (サイズごとに 1T と MT の 1 回ずつ)
  EXPECT_EQ(detail::diagnostics_steps(3, o), 2 + 12 + 48 + 14);
  EXPECT_EQ(detail::diagnostics_steps(0, o), 2 + 12 + 16 + 14);
}

TEST(matmul_sweep_uses_pieces_and_windows) {
  std::atomic<bool> cancelled{false};
  int steps = 0;
  const auto points = detail::run_matmul_sweep(2, cancelled, [&](const std::string&) { ++steps; }, /*window_ms=*/10);
  EXPECT_EQ(points.size(), 7u);
  EXPECT_EQ(steps, 14);
  for (const auto& p : points) {
    EXPECT_TRUE(p.valid);
    EXPECT_TRUE(p.st_gflops > 0 && p.mt_gflops > 0);
    EXPECT_EQ(p.threads, 2);
    EXPECT_EQ(p.mt_workers.size(), 2u);
    EXPECT_EQ(p.st_working_set_bytes, static_cast<std::int64_t>(p.n) * p.n * 8 * 3);
  }
  EXPECT_EQ(points.front().n, 64);
  EXPECT_EQ(points.back().n, 768);
  // 取り消されたら途中で止まる
  std::atomic<bool> stop{true};
  EXPECT_TRUE(detail::run_matmul_sweep(2, stop, [](const std::string&) {}, 10).empty());
}

TEST(summary_cluster_line_shows_longest_unit) {
  SuiteResult r;
  r.benchmark_version = kBenchmarkVersion;
  r.diagnostics_enabled = true;
  ClusterResult c;
  c.cpus = {0, 1, 2, 3};
  c.max_khz = 1'804'800;
  c.capacity = 378;
  ClusterMeasure m;
  m.kernel = "matmul576p";
  m.threads = 4;
  m.pinned = true;
  m.ms_per_unit = 7.05;
  m.max_ms_per_unit = 7.31;
  m.ghz_load = 1.80;
  m.mcycles_per_unit = 12.7;
  m.gflops = 2.68;
  m.flops_per_cycle = 0.37;
  m.cpus = {0, 1, 2, 3};
  c.measures.push_back(m);
  r.diagnostics.clusters.push_back(c);
  const std::string text = make_summary_text(r);
  EXPECT_TRUE(text.find("\n    matmul576p 4T 7.05ms max 7.31ms @1.80G = 12.7Mc | 2.68GF 0.37f/c cpu0-3\n") !=
              std::string::npos);
}
