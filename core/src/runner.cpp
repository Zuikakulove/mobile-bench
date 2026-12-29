#include "mobilebench/runner.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <exception>
#include <memory>
#include <thread>

#include "mobilebench/build_profile.h"
#include "mobilebench/version.h"
#include "clock_probe.h"
#include "diagnostics.h"
#include "freq_sampler.h"
#include "platform.h"
#include "worker_pool.h"

namespace mb {

namespace {

std::int64_t now_ns() {
  using clock = std::chrono::steady_clock;
  return std::chrono::duration_cast<std::chrono::nanoseconds>(clock::now().time_since_epoch()).count();
}

}  // namespace

BuildInfo current_build_info() {
  BuildInfo b;
  b.os = platform::os_name();
  b.arch = platform::arch_name();
  b.compiler = platform::compiler_name();
  b.flags_profile = kFlagsProfile;
  b.flags = kFlagsProfileDescription;
#if defined(__OPTIMIZE__) && !defined(__OPTIMIZE_SIZE__)
  b.optimized = true;
#else
  b.optimized = false;
#endif
  return b;
}

int logical_core_count() { return platform::logical_cpu_count(); }

CpuTopology current_cpu_topology() { return platform::read_cpu_topology(platform::logical_cpu_count()); }

Runner::Runner(RunConfig config) : config_(std::move(config)) {}

Conditions Runner::probe_conditions() {
  if (!condition_probe_) return {};
  try {
    return condition_probe_();
  } catch (...) {
    return {{"error", "condition probe failed"}};
  }
}

void Runner::interrupt(const std::string& reason) {
  {
    std::lock_guard<std::mutex> lock(input_mutex_);
    if (!interrupted_) {  // 最初の理由を残す
      interrupted_ = true;
      interruption_ = reason;
    }
  }
  stop_.store(true);
}

void Runner::note_touch() {
  const std::int64_t t = now_ns();
  std::lock_guard<std::mutex> lock(input_mutex_);
  if (!running_) return;
  ++touches_;
  if (touch_ms_.size() < kMaxTouchTimes) touch_ms_.push_back((t - run_t0_ns_) / 1'000'000);
}

int Runner::touch_count() {
  std::lock_guard<std::mutex> lock(input_mutex_);
  return touches_;
}

namespace {

// 全コアに load_ms だけ負荷をかけてクロックを上げ、その直後の実効クロックを返す。
// 状態の判定には、ワーカーごとの推定値の最大 (max_ghz) を使う (docs/DESIGN.md §5.5 の候補 (a)。v0.4.0〜)。
// 平均 (mean_ghz) は記録だけ。OS に依存しない (iOS でも同じ方法で判定できる)
detail::WorkerClock loaded_probe(detail::WorkerPool& pool, int load_ms) {
  std::vector<double> ghz(static_cast<size_t>(pool.size()), 0.0);
  pool.run([&](int w) {
    detail::busy_spin_ms(load_ms);
    ghz[static_cast<size_t>(w)] = detail::estimate_clock_ghz();
  });
  return detail::summarize_worker_clock(ghz);
}

// stop を見ながら眠る (50 ms 刻み)
void sleep_ms(int ms, const std::atomic<bool>& cancelled) {
  for (int slept = 0; slept < ms && !cancelled.load(); slept += 50) {
    std::this_thread::sleep_for(std::chrono::milliseconds(std::min(50, ms - slept)));
  }
}

double spread_of(const std::vector<std::int64_t>& values) {
  if (values.empty()) return 0.0;
  const auto [lo, hi] = std::minmax_element(values.begin(), values.end());
  const std::int64_t med = median(values);
  return med > 0 ? static_cast<double>(*hi - *lo) / static_cast<double>(med) : 0.0;
}

// テストの実効クロック = 計測区間の前後の推定値 (全ワーカー) のうち、正の値の平均。
// マルチでは、状態の指標に使わない (docs/DESIGN.md §4-Q3)
double test_ghz(const std::vector<WorkerTelemetry>& workers) {
  std::vector<double> v;
  for (const auto& w : workers) {
    v.push_back(w.ghz_before);
    v.push_back(w.ghz_after);
  }
  return detail::summarize_worker_clock(v).mean_ghz;
}

struct PhasePlan {
  std::string name;
  bool gate = false;          // テスト前に回復を待つ
  bool precondition = false;  // 段階の最初に事前負荷をかける
};

}  // namespace

SuiteResult Runner::run(const ProgressCallback& progress) {
  return run_impl([this] { return create_default_suite(config_); }, progress, kWarmupWindows, kMeasuredWindows,
                  /*full_procedure=*/true, config_.diagnostics);
}

std::string Runner::run_json(const ProgressCallback& progress) { return to_json(run(progress)); }

SuiteResult Runner::run_with_factory(const SuiteFactory& factory, const ProgressCallback& progress) {
  return run_impl(factory, progress, kWarmupWindows, kMeasuredWindows, /*full_procedure=*/true,
                  /*diagnostics=*/false);
}

SuiteResult Runner::run_tests(std::vector<TestPtr> tests, const ProgressCallback& progress, int warmup_windows,
                              int measured_windows) {
  auto shared = std::make_shared<std::vector<TestPtr>>(std::move(tests));
  return run_impl([shared] { return std::move(*shared); }, progress, warmup_windows, measured_windows,
                  /*full_procedure=*/false, /*diagnostics=*/false);
}

SuiteResult Runner::run_impl(const SuiteFactory& factory, const ProgressCallback& progress, int warmup_windows,
                             int measured_windows, bool full_procedure, bool diagnostics) {
  // 計測スレッドの設定を core の 1 か所にする (iOS は QoS を USER_INITIATED。Android / Linux は何もしない。
  // docs/PHASE1_PLAN.md P3.12)。ワーカーのスレッドは WorkerPool が同じ設定にする
  platform::configure_benchmark_thread();
  const std::int64_t suite_t0 = now_ns();
  const RunPolicy& policy = config_.policy;
  SuiteResult suite;
  suite.benchmark_version = kBenchmarkVersion;
  suite.started_utc = platform::utc_timestamp();
  suite.build = current_build_info();
  suite.device = config_.device;
  suite.warmup_windows = warmup_windows;
  suite.measured_windows = measured_windows;
  suite.logical_cores = logical_core_count();
  suite.topology = platform::read_cpu_topology(suite.logical_cores);
  suite.diagnostics_enabled = diagnostics;
  suite.recheck.max_per_attempt = policy.max_rechecks;
  suite.recheck.interval_ms = policy.check_interval_ms;
  suite.recheck.budget_ms = policy.recheck_budget_ms;
  {
    std::lock_guard<std::mutex> lock(input_mutex_);
    running_ = true;
    run_t0_ns_ = suite_t0;
    touches_ = 0;
    touch_ms_.clear();
    touch_ms_.reserve(kMaxTouchTimes);
  }

  detail::FreqSampler sampler;
  if (diagnostics) sampler.start(suite.logical_cores, /*interval_ms=*/100, suite_t0);

  TestContext ctx;
  ctx.threads = config_.threads > 0 ? config_.threads : suite.logical_cores;
  ctx.scratch_dir = config_.scratch_dir;

  std::vector<PhasePlan> plans;
  if (full_procedure) {
    if (policy.peak_phase) plans.push_back({kPhasePeak, /*gate=*/true, /*precondition=*/false});
    if (policy.sustained_phase) plans.push_back({kPhaseSustained, /*gate=*/false, /*precondition=*/true});
  } else {
    plans.push_back({kPhasePeak, false, false});
  }
  // 開始のタッチ直後のクロック、開始待ち、基準クロック (docs/DESIGN.md §5.5 手順 1〜3)。ピーク段階があるときだけ
  const bool start_procedure = full_procedure && policy.peak_phase;

  // 段階ごとにテストを作る (同じ定義のテストを別インスタンスで測る)
  std::vector<std::vector<TestPtr>> phase_tests;
  for (size_t i = 0; i < plans.size(); ++i) phase_tests.push_back(factory());

  const auto clusters = detail::cpu_clusters(suite.topology, suite.logical_cores);
  // 診断のクロック比較は、ピーク段階の確認と同じ休みと負荷の長さで行う (判定には使わない)
  detail::DiagnosticsOptions diag_options;
  diag_options.probe_rest_ms = policy.min_rest_ms;
  diag_options.probe_load_ms = policy.probe_load_ms;
  Progress p;
  p.total_steps = 0;
  for (size_t i = 0; i < plans.size(); ++i) {
    const int n = static_cast<int>(phase_tests[i].size());
    // テストごとに: 回復待ち 1 (peak) + 計測 1。段階ごとに: 事前負荷 1 (sustained)
    p.total_steps += n * (1 + (plans[i].gate ? 1 : 0)) + (plans[i].precondition ? 1 : 0);
  }
  if (start_procedure) p.total_steps += 3;  // 開始のタッチ直後のクロック、開始待ち、基準クロック
  if (diagnostics) p.total_steps += detail::diagnostics_steps(clusters.size(), diag_options);

  auto report = [&] {
    if (progress) progress(p);
  };

  // 状態判定・事前負荷用のスレッドプール (計測区間では使わない)
  std::unique_ptr<detail::WorkerPool> load_pool;
  if (full_procedure) load_pool = std::make_unique<detail::WorkerPool>(ctx.threads);

  if (start_procedure) {
    // 1. 開始のタッチ直後のクロック (記録するだけ)
    p.phase = "prepare";
    p.test_id = "start_touch";
    p.test_name = "Measuring clock after the start touch";
    report();
    const detail::WorkerClock touch = loaded_probe(*load_pool, policy.probe_load_ms);
    suite.start_touch_ghz = touch.max_ghz;
    suite.start_touch_mean_ghz = touch.mean_ghz;
    ++p.step;
    // 2. 開始待ち: 負荷をかけずに待つ。1 秒ごとに進捗を通知する
    p.phase = "start_wait";
    p.test_id = "start_wait";
    p.test_name = "Waiting before the baseline clock (put the device down and do not touch the screen)";
    p.wait_limit_ms = policy.start_wait_ms;
    suite.start_wait_ms = policy.start_wait_ms;
    for (int elapsed = 0; elapsed < policy.start_wait_ms && !stop_.load();) {
      p.wait_ms = elapsed;
      report();
      const int chunk = std::min(1000, policy.start_wait_ms - elapsed);
      sleep_ms(chunk, stop_);
      elapsed += chunk;
    }
    p.wait_ms = -1;
    p.wait_limit_ms = -1;
    ++p.step;
    // 3. 基準クロック (回復の判定の基準)
    p.phase = "prepare";
    p.test_id = "baseline";
    p.test_name = "Measuring baseline clock";
    report();
    if (!stop_.load()) {
      const detail::WorkerClock baseline = loaded_probe(*load_pool, policy.probe_load_ms);
      suite.baseline_ghz = baseline.max_ghz;
      suite.baseline_mean_ghz = baseline.mean_ghz;
    }
    ++p.step;
  }

  const int windows_per_run = warmup_windows + measured_windows;
  bool aborted = false;
  for (size_t pi = 0; pi < plans.size() && !aborted && !stop_.load(); ++pi) {
    const PhasePlan& plan = plans[pi];
    std::vector<TestPtr>& tests = phase_tests[pi];
    p.phase = plan.name;
    p.test_count = static_cast<int>(tests.size());
    p.test_index = 0;
    p.wait_ms = -1;
    p.wait_limit_ms = -1;
    p.attempt = 1;

    // sustained: 全コアに負荷をかけ、クロックが落ち着くまで続ける
    if (plan.precondition && load_pool) {
      p.test_id = "precondition";
      p.test_name = "Preconditioning (all-core load)";
      p.wait_limit_ms = policy.precondition_max_ms;
      double prev = 0.0;
      int elapsed = 0;
      while (!stop_.load()) {
        p.wait_ms = elapsed;
        report();
        const detail::WorkerClock load_clock = loaded_probe(*load_pool, policy.precondition_chunk_ms);
        const double g = load_clock.max_ghz;
        elapsed += policy.precondition_chunk_ms;
        suite.precondition.ghz = g;
        suite.precondition.mean_ghz = load_clock.mean_ghz;
        const bool settled = prev > 0 && g > 0 && std::abs(g - prev) / prev <= policy.precondition_settle;
        if (elapsed >= policy.precondition_min_ms && (settled || g <= 0)) {
          suite.precondition.settled = settled;
          break;
        }
        if (elapsed >= policy.precondition_max_ms) break;
        prev = g;
      }
      suite.precondition.ms = elapsed;
      p.wait_ms = -1;
      p.wait_limit_ms = -1;
      ++p.step;
    }

    std::vector<double> scores;
    bool phase_valid = !tests.empty();
    bool phase_stable = true;
    for (size_t ti = 0; ti < tests.size() && !stop_.load(); ++ti) {
      BenchmarkTest& test = *tests[ti];
      const TestInfo info = test.info();
      const std::int64_t window_ns = static_cast<std::int64_t>(info.window_ms) * 1'000'000;
      p.test_index = static_cast<int>(ti);
      p.test_id = info.id;
      p.test_name = info.name;
      const int step_at_test_start = p.step;
      // このテストのタッチの数: 最初の休みの開始から、最後の計測の終わりまで (どちらも計測区間の外で読む)
      const int touches_at_test_start = touch_count();
      int touches_at_last_run_end = touches_at_test_start;

      TestResult best;
      bool have_best = false;
      size_t best_index = 0;
      std::vector<AttemptRecord> log;
      int attempts = 0;
      for (int attempt = 1; attempt <= 1 + policy.max_retries && !stop_.load(); ++attempt) {
        attempts = attempt;
        p.attempt = attempt;
        p.step = step_at_test_start;
        AttemptRecord rec;
        rec.attempt = attempt;
        const int touches_at_attempt_start = touch_count();

        // peak: 状態の回復を待つ (docs/DESIGN.md §5.5 手順 4〜7。docs/PHASE1_PLAN.md P3.8)
        int waited = -1;
        bool recovered = true;
        bool budget_exhausted = false;
        double recovery_ghz = 0.0;
        if (plan.gate && load_pool) {
          waited = 0;
          recovered = false;
          p.wait_ms = 0;
          p.wait_limit_ms = policy.min_rest_ms + policy.max_rechecks * policy.check_interval_ms;
          report();
          sleep_ms(policy.min_rest_ms, stop_);  // 4. 最低の休み
          waited = policy.min_rest_ms;
          int rechecks = 0;
          while (!stop_.load()) {
            const detail::WorkerClock check = loaded_probe(*load_pool, policy.probe_load_ms);  // 5. 確認
            recovery_ghz = check.max_ghz;
            rec.check_ghz.push_back(check.max_ghz);
            rec.check_mean_ghz.push_back(check.mean_ghz);
            if (suite.baseline_ghz <= 0 || recovery_ghz >= suite.baseline_ghz * policy.recovered_ratio) {
              recovered = true;
              break;
            }
            if (rechecks >= policy.max_rechecks) break;  // 6. テストごとの上限
            // 7. ピーク段階の合計の上限 (確かめ直しの前の休みだけを数える。測り直しの回も同じ上限から使う)
            if (suite.recheck.used_ms + policy.check_interval_ms > policy.recheck_budget_ms) {
              budget_exhausted = true;
              suite.recheck.exhausted = true;
              break;
            }
            p.wait_ms = waited;
            report();
            sleep_ms(policy.check_interval_ms, stop_);
            waited += policy.check_interval_ms;
            suite.recheck.used_ms += policy.check_interval_ms;
            ++rechecks;
          }
          p.wait_ms = -1;
          p.wait_limit_ms = -1;
          ++p.step;
        }
        rec.wait_ms = waited;
        rec.recovered = recovered;
        rec.recheck_budget_exhausted = budget_exhausted;

        TestResult r;
        r.id = info.id;
        r.name = info.name;
        r.category = info.category;
        r.window_ms = info.window_ms;
        r.reference_ns_per_unit = info.reference_ns_per_unit;
        r.phase = plan.name;
        r.wait_ms = waited;
        r.recovered = recovered;
        r.recovery_ghz = recovery_ghz;
        r.check_ghz = rec.check_ghz;
        r.check_mean_ghz = rec.check_mean_ghz;
        r.recheck_budget_exhausted = budget_exhausted;

        WindowedRun run;
        RunTelemetry telemetry;
        bool completed = false;
        try {
          test.setup(ctx);
          r.threads = test.threads_used();
          r.expected_checksum = test.expected_checksum();  // setup 後に確定する
          r.conditions_before = probe_conditions();
          if (!stop_.load()) report();  // この回で 1 回だけ (6 つの窓の間は通知しない)
          if (!stop_.load()) {
            test.before_run();  // クロック推定 (計測区間外)
            r.cpu_cap_khz = platform::read_cpu_cap_khz(suite.logical_cores);
            r.cpu_khz_before = platform::read_cpu_cur_khz(suite.logical_cores);
            const std::int64_t start = now_ns();
            run = test.run_windows(window_ns, warmup_windows, measured_windows);  // 約 1.2 秒。途中で何も挟まない
            r.cpu_khz_after = platform::read_cpu_cur_khz(suite.logical_cores);
            test.after_run();  // クロック推定 (計測区間外)
            telemetry = test.take_telemetry();
            r.checksum = test.observed_checksum();
            r.t_start_ms = (start - suite_t0) / 1'000'000;
            touches_at_last_run_end = touch_count();
            completed = true;
            ++p.step;
          }
          r.conditions_after = probe_conditions();
          test.teardown();
        } catch (const std::exception& e) {
          r.error = e.what();
        } catch (...) {
          r.error = "unknown error";
        }

        if (!completed && r.error.empty()) break;  // 中断

        // 窓ごとの値 (P3.2 の 5・6 は run_windows の中で計算済み)
        std::vector<std::int64_t> measured_ns;
        bool zero_window = false;
        for (size_t k = 0; k < run.windows.size(); ++k) {
          const WindowOutput& o = run.windows[k];
          WindowRecord w;
          w.warmup = static_cast<int>(k) < warmup_windows;
          w.units = o.units;
          w.ns_per_unit = o.ns_per_unit;
          w.units_per_sec = o.units_per_sec;
          if (k < telemetry.windows.size()) w.workers = telemetry.windows[k];
          r.windows.push_back(std::move(w));
          if (!r.windows.back().warmup) {
            measured_ns.push_back(o.ns_per_unit);
            rec.ns_per_unit.push_back(o.ns_per_unit);
            rec.units.push_back(o.units);
            if (o.ns_per_unit <= 0) zero_window = true;
          }
        }
        if (completed && r.error.empty() && static_cast<int>(run.windows.size()) != windows_per_run) {
          r.error = "window count mismatch (expected " + std::to_string(windows_per_run) + ", got " +
                    std::to_string(run.windows.size()) + ")";
        }
        r.workers = telemetry.workers;
        r.checksum_ok = run.checksum_ok;
        r.median_ns_per_unit = median(measured_ns);
        // 有効: 照合が通った、最後まで完了した、本計測の窓に 0 がない (窓の数が合わなければ error が入る)
        r.valid = r.error.empty() && completed && run.checksum_ok && !zero_window && !measured_ns.empty();
        r.score = r.valid ? compute_score(r.reference_ns_per_unit, r.median_ns_per_unit) : 0.0;
        r.spread = spread_of(measured_ns);
        r.stable = r.valid && r.spread <= policy.stable_spread;
        r.ghz = test_ghz(r.workers);

        rec.valid = r.valid;
        rec.stable = r.stable;
        rec.spread = r.spread;
        rec.median_ns_per_unit = r.median_ns_per_unit;
        rec.touches = touches_at_last_run_end - touches_at_attempt_start;
        rec.t_start_ms = r.t_start_ms;
        log.push_back(std::move(rec));

        // 最も安定していた回 (spread が最小) を採用する
        if (!have_best || (r.valid && !best.valid) || (r.valid == best.valid && r.spread < best.spread)) {
          best = std::move(r);
          have_best = true;
          best_index = log.size() - 1;
        }
        if (best.stable || !best.error.empty() || !full_procedure) break;
      }

      if (!have_best) {  // 中断された
        aborted = true;
        break;
      }
      log[best_index].adopted = true;
      best.attempts = attempts;
      best.touches = touches_at_last_run_end - touches_at_test_start;
      best.attempt_log = std::move(log);
      phase_valid = phase_valid && best.valid;
      phase_stable = phase_stable && best.stable;
      scores.push_back(best.score);
      suite.tests.push_back(std::move(best));
    }

    PhaseResult pr;
    pr.name = plan.name;
    pr.valid = phase_valid && scores.size() == tests.size() && !stop_.load();
    pr.stable = phase_stable;
    pr.score = pr.valid ? geometric_mean(scores) : 0.0;
    suite.phases.push_back(pr);
  }
  load_pool.reset();

  // 診断モード: スコア対象外の計測
  if (diagnostics && !stop_.load()) {
    p.phase = "diagnostics";
    p.test_index = 0;
    p.test_count = 0;
    p.test_id = "diagnostics";
    p.wait_ms = -1;
    p.wait_limit_ms = -1;
    p.attempt = 1;
    suite.diagnostics.conditions_before = probe_conditions();
    try {
      detail::run_diagnostics(ctx.threads, suite.topology, clusters, diag_options, stop_,
                              [&](const std::string& label) {
                                p.test_name = label;
                                report();
                                ++p.step;
                              },
                              suite.diagnostics);
    } catch (...) {
      // 診断の失敗はスコアに影響させない
    }
    suite.diagnostics.conditions_after = probe_conditions();
  }
  suite.diagnostics.freq = sampler.stop();

  // 中止・中断とタッチの記録は、ここで 1 回だけ読む (これより後の interrupt() とタッチは、この結果に入れない)
  {
    std::lock_guard<std::mutex> lock(input_mutex_);
    running_ = false;
    suite.cancelled = cancelled_.load();
    suite.interrupted = interrupted_;
    suite.interruption = interruption_;
    suite.input.touches = touches_;
    suite.input.touch_ms = touch_ms_;
  }
  const bool stopped = suite.cancelled || suite.interrupted;
  bool all_valid = !suite.phases.empty() && suite.phases.size() == plans.size();
  for (const auto& ph : suite.phases) all_valid = all_valid && ph.valid;
  suite.valid = all_valid && !stopped;
  suite.overall_score = !suite.phases.empty() && suite.phases.front().valid ? suite.phases.front().score : 0.0;
  if (suite.phases.size() >= 2 && suite.phases[0].score > 0 && suite.phases[1].valid) {
    suite.retention = suite.phases[1].score / suite.phases[0].score;
  }
  suite.summary_parts = make_summary_parts(suite);
  suite.summary_text.clear();
  for (const auto& part : suite.summary_parts) suite.summary_text += part;

  p.step = p.total_steps;
  p.wait_ms = -1;
  p.wait_limit_ms = -1;
  if (!stopped) report();
  return suite;
}

}  // namespace mb
