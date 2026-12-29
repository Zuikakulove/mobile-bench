// Runner の手順のテスト (固定時間方式。docs/PHASE1_PLAN.md P3.7〜P3.9、P4.4 の作業 4)。
//
// 数え方と判定の論理は、実時間を使わずに確かめる (P2.4): 窓ごとの値を自分で返す偽のテスト (FakeWindowTest) を使い、
// 回復待ちは recovered_ratio を 0 (必ず回復) か 1e9 (決して回復しない) にして結果を固定する。
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <functional>
#include <set>
#include <thread>

#include "mini_test.h"
#include "mobilebench/runner.h"
#include "tests/timed_kernels.h"
#include "tests/timed_unit_test.h"
#include "worker_pool.h"

using namespace mb;

namespace {

// 窓ごとの ns_per_unit を自分で返す偽のテスト。
// script[i] は i 回目の run_windows が返す窓 (ウォームアップの窓を含む)。回数が script を超えたら最後のものを使う。
// units は ns_per_unit から求める (窓 200 ms ぶん)。checksum_ok を偽にすると、照合が失敗した回になる
class FakeWindowTest : public BenchmarkTest {
 public:
  FakeWindowTest(std::string id, std::int64_t ref, std::vector<std::vector<std::int64_t>> script)
      : id_(std::move(id)), ref_(ref), script_(std::move(script)) {}
  TestInfo info() const override { return {id_, id_ + " name", "fake", ref_, 200}; }
  int threads_used() const override { return threads_; }
  void setup(const TestContext&) override { ++setups; }
  WindowedRun run_windows(std::int64_t window_ns, int warmup_windows, int measured_windows) override {
    if (spy) {
      spy->window_ns = window_ns;
      spy->warmup = warmup_windows;
      spy->measured = measured_windows;
      ++spy->calls;
    }
    const auto& ns = script_[std::min(static_cast<size_t>(calls), script_.size() - 1)];
    ++calls;
    if (on_run) on_run();
    WindowedRun run;
    for (auto v : ns) {
      WindowOutput o;
      o.ns_per_unit = v;
      o.units_per_sec = v > 0 ? 1e9 / static_cast<double>(v) : 0.0;
      o.units = v > 0 ? 200'000'000 / v : 0;
      run.windows.push_back(o);
    }
    run.checksum_ok = checksum_ok;
    return run;
  }
  std::uint64_t expected_checksum() const override { return 42; }
  std::uint64_t observed_checksum() const override { return checksum_ok ? 42 : 41; }
  RunTelemetry take_telemetry() override {
    RunTelemetry t;
    for (int w = 0; w < threads_; ++w) {
      WorkerTelemetry wt;
      wt.worker = w;
      wt.ghz_before = 2.0 + w;
      wt.ghz_after = 3.0 + w;
      t.workers.push_back(wt);
    }
    return t;
  }

  // テストは Runner の中で破棄されるので、run の後に読む値はテストの外 (Spy) に置く
  struct Spy {
    int calls = 0;
    std::int64_t window_ns = 0;
    int warmup = -1;
    int measured = -1;
  };

  bool checksum_ok = true;
  int calls = 0;  // run_windows を呼ばれた回数 (計測中にだけ読む)
  int setups = 0;
  Spy* spy = nullptr;
  std::function<void()> on_run;  // run_windows の中で呼ぶ (計測中のタッチを模す)
  int threads_ = 1;

 private:
  std::string id_;
  std::int64_t ref_;
  std::vector<std::vector<std::int64_t>> script_;
};

// 1 回ぶんの窓 (ウォームアップ 1 + 本計測 5)
std::vector<std::int64_t> windows6(std::int64_t warmup, std::vector<std::int64_t> measured) {
  std::vector<std::int64_t> v{warmup};
  v.insert(v.end(), measured.begin(), measured.end());
  return v;
}

const std::vector<std::int64_t> kSteady = windows6(1'100'000, {1'000'000, 1'010'000, 990'000, 1'005'000, 995'000});
// ばらつき (max - min) / median = 200,000 / 1,000,000 = 20% (基準の 6% を超える)
const std::vector<std::int64_t> kJumpy = windows6(1'000'000, {900'000, 1'000'000, 1'100'000, 1'000'000, 1'000'000});

std::unique_ptr<FakeWindowTest> fake(std::string id, std::int64_t ref, std::vector<std::vector<std::int64_t>> script,
                                     FakeWindowTest** out = nullptr) {
  auto t = std::make_unique<FakeWindowTest>(std::move(id), ref, std::move(script));
  if (out) *out = t.get();
  return t;
}

RunPolicy fast_policy() {
  RunPolicy p;
  p.start_wait_ms = 50;
  p.min_rest_ms = 20;
  p.check_interval_ms = 20;
  p.recheck_budget_ms = 10'000;
  p.probe_load_ms = 5;
  p.precondition_min_ms = 60;
  p.precondition_max_ms = 120;
  p.precondition_chunk_ms = 20;
  return p;
}

bool contains(const std::string& s, const std::string& sub) { return s.find(sub) != std::string::npos; }

}  // namespace

TEST(worker_pool_runs_every_worker_once_per_call) {
  detail::WorkerPool pool(5);
  for (int iter = 0; iter < 50; ++iter) {
    std::vector<std::atomic<int>> hits(5);
    pool.run([&](int w) { hits[static_cast<size_t>(w)].fetch_add(1); });
    for (auto& h : hits) EXPECT_EQ(h.load(), 1);
  }
}

// ---- 中央値、スコア、有効の条件 (P3.7) ----------------------------------------------

TEST(runner_scores_median_of_measured_windows_and_ignores_warmup) {
  FakeWindowTest* t = nullptr;
  FakeWindowTest::Spy spy;
  std::vector<TestPtr> tests;
  // ウォームアップの窓だけ極端に遅い。本計測の中央値は 1,000,000 ns
  tests.push_back(fake("a", 2'000'000, {windows6(9'000'000, {1'000'000, 1'010'000, 990'000, 1'005'000, 995'000})}, &t));
  t->spy = &spy;
  std::vector<int> steps;
  int total = 0;
  Runner runner;
  SuiteResult r = runner.run_tests(std::move(tests), [&](const Progress& p) {
    steps.push_back(p.step);
    total = p.total_steps;
  });
  EXPECT_EQ(spy.calls, 1);
  EXPECT_EQ(spy.window_ns, 200'000'000);  // TestInfo.window_ms (200) の窓
  EXPECT_EQ(spy.warmup, kWarmupWindows);
  EXPECT_EQ(spy.measured, kMeasuredWindows);
  EXPECT_EQ(r.tests.size(), 1u);
  const TestResult& tr = r.tests[0];
  EXPECT_EQ(tr.window_ms, 200);
  EXPECT_EQ(tr.reference_ns_per_unit, 2'000'000);
  EXPECT_EQ(tr.median_ns_per_unit, 1'000'000);
  EXPECT_NEAR(tr.score, 2000.0, 1e-9);  // 2,000,000 / 1,000,000 * 1000
  EXPECT_NEAR(tr.spread, 20'000.0 / 1'000'000.0, 1e-12);
  EXPECT_TRUE(tr.valid);
  EXPECT_TRUE(tr.checksum_ok);
  EXPECT_TRUE(tr.stable);
  EXPECT_EQ(tr.windows.size(), 6u);
  EXPECT_TRUE(tr.windows[0].warmup);
  EXPECT_TRUE(!tr.windows[1].warmup);
  EXPECT_EQ(tr.windows[0].ns_per_unit, 9'000'000);
  EXPECT_NEAR(tr.ghz, 2.5, 1e-12);  // 前後の推定 (2.0, 3.0) の平均
  EXPECT_EQ(tr.attempt_log.size(), 1u);
  EXPECT_TRUE(tr.attempt_log[0].adopted);
  EXPECT_TRUE(tr.attempt_log[0].ns_per_unit == (std::vector<std::int64_t>{1'000'000, 1'010'000, 990'000, 1'005'000, 995'000}));
  EXPECT_EQ(tr.attempt_log[0].wait_ms, -1);  // run_tests は回復待ちをしない
  EXPECT_TRUE(r.valid);
  EXPECT_NEAR(r.overall_score, tr.score, 1e-9);
  EXPECT_EQ(r.warmup_windows, kWarmupWindows);
  EXPECT_EQ(r.measured_windows, kMeasuredWindows);
  // 進捗は単調に増え、最後は total_steps
  for (size_t i = 1; i < steps.size(); ++i) EXPECT_TRUE(steps[i] >= steps[i - 1]);
  EXPECT_EQ(steps.back(), total);
  EXPECT_EQ(total, 1);
}

TEST(runner_overall_is_geometric_mean) {
  std::vector<TestPtr> tests;
  tests.push_back(fake("a", 2'000'000, {kSteady}));
  tests.push_back(fake("b", 8'000'000, {kSteady}));
  Runner runner;
  SuiteResult r = runner.run_tests(std::move(tests), {});
  EXPECT_EQ(r.tests.size(), 2u);
  EXPECT_NEAR(r.overall_score, std::sqrt(r.tests[0].score * r.tests[1].score), 1e-6);
}

TEST(runner_marks_checksum_mismatch_invalid) {
  FakeWindowTest* bad = nullptr;
  std::vector<TestPtr> tests;
  tests.push_back(fake("good", 1'000'000, {kSteady}));
  tests.push_back(fake("bad", 1'000'000, {kSteady}, &bad));
  bad->checksum_ok = false;
  Runner runner;
  SuiteResult r = runner.run_tests(std::move(tests), {});
  EXPECT_TRUE(r.tests[0].valid);
  EXPECT_TRUE(!r.tests[1].valid);
  EXPECT_TRUE(!r.tests[1].checksum_ok);
  EXPECT_EQ(r.tests[1].checksum, 41u);
  EXPECT_EQ(r.tests[1].expected_checksum, 42u);
  EXPECT_EQ(r.tests[1].score, 0.0);
  EXPECT_TRUE(!r.valid);
  EXPECT_EQ(r.overall_score, 0.0);
  EXPECT_TRUE(contains(to_json(r, false), "\"valid\":false,\"checksum_ok\":false"));
}

TEST(runner_invalid_when_a_measured_window_has_no_unit) {
  std::vector<TestPtr> tests;
  // 本計測の 3 つ目の窓で、単位が 1 つも終わらなかった (ns_per_unit = 0)
  tests.push_back(fake("zero", 1'000'000, {windows6(1'000'000, {1'000'000, 1'000'000, 0, 1'000'000, 1'000'000})}));
  // ウォームアップの窓の 0 は、記録するだけ (無効にしない)
  tests.push_back(fake("warm0", 1'000'000, {windows6(0, {1'000'000, 1'000'000, 1'000'000, 1'000'000, 1'000'000})}));
  Runner runner;
  SuiteResult r = runner.run_tests(std::move(tests), {});
  EXPECT_TRUE(!r.tests[0].valid);
  EXPECT_EQ(r.tests[0].score, 0.0);
  EXPECT_TRUE(r.tests[0].error.empty());
  EXPECT_TRUE(r.tests[1].valid);
  EXPECT_EQ(r.tests[1].median_ns_per_unit, 1'000'000);
}

TEST(runner_invalid_when_window_count_differs) {
  std::vector<TestPtr> tests;
  tests.push_back(fake("short", 1'000'000, {{1'000'000, 1'000'000, 1'000'000}}));  // 3 窓しか返さない
  Runner runner;
  SuiteResult r = runner.run_tests(std::move(tests), {});
  EXPECT_TRUE(!r.tests[0].valid);
  EXPECT_TRUE(contains(r.tests[0].error, "window count mismatch (expected 6, got 3)"));
  EXPECT_TRUE(!r.valid);
}

TEST(runner_spread_and_stability_from_measured_windows) {
  std::vector<TestPtr> tests;
  tests.push_back(fake("jumpy", 1'000'000, {kJumpy}));
  Runner runner;
  SuiteResult r = runner.run_tests(std::move(tests), {});
  EXPECT_NEAR(r.tests[0].spread, 0.2, 1e-12);
  EXPECT_TRUE(!r.tests[0].stable);
  EXPECT_TRUE(r.tests[0].valid);  // 不安定でも値は有効
  EXPECT_EQ(r.tests[0].attempts, 1);  // run_tests は測り直さない
}

// ---- 測り直しと、採用する回の記録 (P3.9) ---------------------------------------------

namespace {
// 回復待ちと判定を、実行するマシンに左右されない値にした正式な手順 (ピーク段階だけ)
RunConfig peak_only_config() {
  RunConfig cfg;
  cfg.policy = fast_policy();
  cfg.policy.sustained_phase = false;
  cfg.policy.recovered_ratio = 0.0;  // 推定値は 0 以上なので、1 回目の確認で必ず「回復した」になる
  cfg.threads = 1;
  return cfg;
}
}  // namespace

TEST(runner_retries_unstable_and_adopts_the_stable_attempt) {
  Runner runner(peak_only_config());
  FakeWindowTest::Spy spy;
  SuiteResult r = runner.run_with_factory([&] {
    std::vector<TestPtr> v;
    FakeWindowTest* t = nullptr;
    v.push_back(fake("retry", 1'000'000, {kJumpy, kSteady}, &t));
    t->spy = &spy;
    return v;
  });
  EXPECT_EQ(r.tests.size(), 1u);
  const TestResult& tr = r.tests[0];
  EXPECT_EQ(spy.calls, 2);
  EXPECT_EQ(tr.attempts, 2);
  EXPECT_TRUE(tr.stable);
  EXPECT_EQ(tr.median_ns_per_unit, 1'000'000);
  EXPECT_EQ(tr.attempt_log.size(), 2u);
  if (tr.attempt_log.size() == 2) {
    EXPECT_TRUE(!tr.attempt_log[0].adopted);
    EXPECT_TRUE(tr.attempt_log[1].adopted);
    EXPECT_EQ(tr.attempt_log[0].attempt, 1);
    EXPECT_EQ(tr.attempt_log[1].attempt, 2);
    EXPECT_TRUE(!tr.attempt_log[0].stable);
    EXPECT_NEAR(tr.attempt_log[0].spread, 0.2, 1e-12);
    EXPECT_EQ(tr.attempt_log[0].median_ns_per_unit, 1'000'000);
    EXPECT_EQ(tr.attempt_log[0].ns_per_unit.size(), 5u);
    EXPECT_EQ(tr.attempt_log[0].units.size(), 5u);
    // どちらの回も回復待ちをした (確認 1 回で通過)
    EXPECT_EQ(tr.attempt_log[0].wait_ms, 20);
    EXPECT_EQ(tr.attempt_log[1].wait_ms, 20);
    EXPECT_EQ(tr.attempt_log[0].check_ghz.size(), 1u);
    EXPECT_TRUE(tr.attempt_log[1].t_start_ms >= tr.attempt_log[0].t_start_ms);
  }
  // 要約: 採用しなかった回の行
  EXPECT_TRUE(contains(r.summary_text, "\n  rej 1 wait 20ms chk "));
  EXPECT_TRUE(contains(r.summary_text, " spread 20.0% npu 900000 1000000 1100000 1000000 1000000\n"));
  const std::string json = to_json(r, false);
  EXPECT_TRUE(contains(json, "\"attempt_log\":[{\"attempt\":1,\"adopted\":false,\"wait_ms\":20,\"check_ghz\":["));
  EXPECT_TRUE(contains(json, "{\"attempt\":2,\"adopted\":true,"));
}

TEST(runner_three_unstable_attempts_adopt_the_smallest_spread) {
  // 20%、10%、15% -> 2 回目を採用し、「不安定」
  const auto ten = windows6(1'000'000, {950'000, 1'000'000, 1'050'000, 1'000'000, 1'000'000});
  const auto fifteen = windows6(1'000'000, {925'000, 1'000'000, 1'075'000, 1'000'000, 1'000'000});
  Runner runner(peak_only_config());
  SuiteResult r = runner.run_with_factory([&] {
    std::vector<TestPtr> v;
    v.push_back(fake("jumpy", 1'000'000, {kJumpy, ten, fifteen}));
    return v;
  });
  const TestResult& tr = r.tests[0];
  EXPECT_EQ(tr.attempts, 3);  // 1 回 + 測り直し 2 回
  EXPECT_TRUE(!tr.stable);
  EXPECT_TRUE(tr.valid);
  EXPECT_NEAR(tr.spread, 0.1, 1e-12);
  EXPECT_EQ(tr.attempt_log.size(), 3u);
  if (tr.attempt_log.size() == 3) {
    EXPECT_TRUE(!tr.attempt_log[0].adopted && tr.attempt_log[1].adopted && !tr.attempt_log[2].adopted);
  }
  EXPECT_TRUE(!r.phases[0].stable);
  EXPECT_TRUE(contains(r.summary_text, " UNSTABLE attempts 3 wait 20ms chk "));
  EXPECT_TRUE(contains(r.summary_text, "\n  rej 1 wait 20ms"));
  EXPECT_TRUE(contains(r.summary_text, "\n  rej 3 wait 20ms"));
  EXPECT_TRUE(!contains(r.summary_text, "\n  rej 2 "));
}

TEST(runner_records_touches_per_attempt) {
  Runner runner(peak_only_config());
  FakeWindowTest* t = nullptr;
  SuiteResult r = runner.run_with_factory([&] {
    std::vector<TestPtr> v;
    v.push_back(fake("touchy", 1'000'000, {kJumpy, kSteady}, &t));
    // 1 回目の計測中に 2 回、2 回目は 0 回
    t->on_run = [&] {
      if (t->calls == 1) {
        runner.note_touch();
        runner.note_touch();
      }
    };
    return v;
  });
  const TestResult& tr = r.tests[0];
  EXPECT_EQ(tr.touches, 2);
  EXPECT_EQ(tr.attempt_log.size(), 2u);
  if (tr.attempt_log.size() == 2) {
    EXPECT_EQ(tr.attempt_log[0].touches, 2);
    EXPECT_EQ(tr.attempt_log[1].touches, 0);
  }
  EXPECT_EQ(r.input.touches, 2);
  EXPECT_TRUE(contains(r.summary_text, "npu 900000 1000000 1100000 1000000 1000000 touches 2\n"));
}

// ---- 中止と中断 --------------------------------------------------------------------

TEST(runner_can_be_cancelled) {
  std::vector<TestPtr> tests;
  for (int i = 0; i < 3; ++i) tests.push_back(fake("t" + std::to_string(i), 1'000'000, {kSteady}));
  Runner runner;
  SuiteResult r = runner.run_tests(std::move(tests), [&](const Progress& p) {
    if (p.test_index == 1) runner.cancel();
  });
  EXPECT_TRUE(r.cancelled);
  EXPECT_TRUE(!r.valid);
  EXPECT_EQ(r.tests.size(), 1u);
}

TEST(runner_interrupt_stops_and_invalidates_without_cancel) {
  std::vector<TestPtr> tests;
  for (int i = 0; i < 3; ++i) tests.push_back(fake("t" + std::to_string(i), 1'000'000, {kSteady}));
  Runner runner;
  SuiteResult r = runner.run_tests(std::move(tests), [&](const Progress& p) {
    if (p.test_index == 1) runner.interrupt(kInterruptLeftForeground);
  });
  EXPECT_TRUE(r.interrupted);
  EXPECT_EQ(r.interruption, std::string("left_foreground"));
  EXPECT_TRUE(!r.cancelled);  // 利用者の中止とは区別する
  EXPECT_TRUE(!r.valid);
  EXPECT_EQ(r.overall_score, 0.0);
  EXPECT_EQ(r.tests.size(), 1u);  // それまでに終わったテストは残す (中止と同じ)
  EXPECT_TRUE(r.tests[0].valid);
  EXPECT_TRUE(contains(r.summary_text, " valid=no INTERRUPTED(left_foreground) cores="));
  EXPECT_TRUE(!contains(r.summary_text, "CANCELLED"));
  EXPECT_TRUE(contains(to_json(r, false), "\"cancelled\":false,\"interrupted\":true,\"interruption\":\"left_foreground\""));
}

TEST(runner_records_cancel_and_interrupt_separately) {
  std::vector<TestPtr> tests;
  for (int i = 0; i < 2; ++i) tests.push_back(fake("t" + std::to_string(i), 1'000'000, {kSteady}));
  Runner runner;
  SuiteResult r = runner.run_tests(std::move(tests), [&](const Progress& p) {
    if (p.test_index == 1) runner.cancel();
  });
  EXPECT_TRUE(r.cancelled);
  EXPECT_TRUE(!r.interrupted);
  EXPECT_EQ(r.interruption, std::string(""));
  EXPECT_TRUE(contains(r.summary_text, " CANCELLED cores="));
  EXPECT_TRUE(!contains(r.summary_text, "INTERRUPTED"));
  EXPECT_TRUE(contains(to_json(r, false), "\"interrupted\":false,\"interruption\":\"\""));
}

TEST(runner_interrupt_during_start_wait_stops_before_tests) {
  RunConfig cfg = peak_only_config();
  cfg.policy.start_wait_ms = 5000;
  Runner runner(cfg);
  const auto t0 = std::chrono::steady_clock::now();
  SuiteResult r = runner.run_with_factory(
      [] {
        std::vector<TestPtr> v;
        v.push_back(fake("a", 1'000'000, {kSteady}));
        return v;
      },
      [&](const Progress& p) {
        if (p.phase == "start_wait") runner.interrupt(kInterruptLeftForeground);
      });
  EXPECT_TRUE(r.interrupted);
  EXPECT_TRUE(r.tests.empty());
  EXPECT_TRUE(!r.valid);
  // 開始待ちは 50 ms 刻みで中断を見る (上限は共有環境なので緩く)
  EXPECT_TRUE(std::chrono::steady_clock::now() - t0 < std::chrono::milliseconds(3000));
}

// ---- 画面へのタッチの記録 (P3.11) ---------------------------------------------------

TEST(runner_records_touches_only_while_running) {
  FakeWindowTest* a = nullptr;
  std::vector<TestPtr> tests;
  tests.push_back(fake("a", 1'000'000, {kSteady}, &a));
  tests.push_back(fake("b", 1'000'000, {kSteady}));
  Runner runner;
  a->on_run = [&] {  // a の計測中に 2 回
    runner.note_touch();
    runner.note_touch();
  };
  runner.note_touch();  // run() の前: 数えない
  bool final_report_seen = false;
  SuiteResult r = runner.run_tests(std::move(tests), [&](const Progress& p) {
    if (p.step == p.total_steps) {  // 最後の通知は、記録を締めた後に来る: 数えない
      final_report_seen = true;
      runner.note_touch();
    }
  });
  runner.note_touch();  // run() の後: 数えない
  EXPECT_TRUE(final_report_seen);
  EXPECT_EQ(r.input.touches, 2);
  EXPECT_EQ(r.input.touch_ms.size(), 2u);
  if (r.input.touch_ms.size() == 2) {
    EXPECT_TRUE(r.input.touch_ms[0] >= 0);
    EXPECT_TRUE(r.input.touch_ms[1] >= r.input.touch_ms[0]);
  }
  EXPECT_EQ(r.tests.size(), 2u);
  EXPECT_EQ(r.tests[0].touches, 2);
  EXPECT_EQ(r.tests[1].touches, 0);
  EXPECT_TRUE(r.valid);  // 判定には使わない
  EXPECT_TRUE(contains(r.summary_text, "\ninput touches 2 at_ms "));
  EXPECT_TRUE(contains(r.summary_text, " attempts 1 touches 2\n"));  // [peak a] の見出し
  EXPECT_TRUE(contains(r.summary_text, "[peak b] npu "));
  EXPECT_TRUE(!contains(r.summary_text, " touches 0"));  // 0 回のテストには出さない
  const std::string json = to_json(r, false);
  EXPECT_TRUE(contains(json, "\"input\":{\"touches\":2,\"touch_ms\":["));
  EXPECT_TRUE(contains(json, "\"touches\":2,\"checksum\""));
  EXPECT_TRUE(contains(json, "\"touches\":0,\"checksum\""));
}

TEST(runner_keeps_first_touch_times_only) {
  std::vector<TestPtr> tests;
  tests.push_back(fake("a", 1'000'000, {kSteady}));
  Runner runner;
  bool done = false;
  SuiteResult r = runner.run_tests(std::move(tests), [&](const Progress&) {
    if (done) return;
    done = true;
    for (int i = 0; i < 150; ++i) runner.note_touch();
  });
  EXPECT_EQ(r.input.touches, 150);
  EXPECT_EQ(r.input.touch_ms.size(), kMaxTouchTimes);
  // 要約の時刻は先頭の 10 個まで
  const auto pos = r.summary_text.find("\ninput touches 150 at_ms ");
  EXPECT_TRUE(pos != std::string::npos);
  if (pos != std::string::npos) {
    const auto end = r.summary_text.find('\n', pos + 1);
    const std::string line = r.summary_text.substr(pos + 1, end - pos - 1);
    EXPECT_EQ(static_cast<int>(std::count(line.begin(), line.end(), ' ')), 3 + 10);
  }
}

TEST(summary_shows_zero_touches) {
  std::vector<TestPtr> tests;
  tests.push_back(fake("a", 1'000'000, {kSteady}));
  Runner runner;
  SuiteResult r = runner.run_tests(std::move(tests), {});
  EXPECT_EQ(r.input.touches, 0);
  EXPECT_TRUE(contains(r.summary_text, "\ninput touches 0\n"));
  EXPECT_TRUE(contains(to_json(r, false), "\"input\":{\"touches\":0,\"touch_ms\":[]}"));
}

// ---- 既定スイート -------------------------------------------------------------------

TEST(default_suite_definition) {
  auto suite = create_default_suite({});
  EXPECT_EQ(suite.size(), 4u);
  const std::vector<std::pair<std::string, std::string>> expected{{"cpu.single.sieve", "cpu_single"},
                                                                  {"cpu.single.matmul", "cpu_single"},
                                                                  {"cpu.multi.sieve", "cpu_multi"},
                                                                  {"cpu.multi.matmul", "cpu_multi"}};
  for (size_t i = 0; i < suite.size() && i < expected.size(); ++i) {
    const TestInfo info = suite[i]->info();
    EXPECT_EQ(info.id, expected[i].first);  // ID と並び順は変えない
    EXPECT_EQ(info.category, expected[i].second);
    EXPECT_EQ(info.window_ms, 200);
    EXPECT_TRUE(info.reference_ns_per_unit > 0);
  }
  RunConfig only;
  only.only = {"cpu.multi"};
  EXPECT_EQ(create_default_suite(only).size(), 2u);
}

TEST(default_suite_threads) {
  // シングルは 1 本、マルチは論理コア数 (ctx.threads) のワーカー
  auto suite = create_default_suite({});
  TestContext ctx;
  ctx.threads = 3;
  for (auto& t : suite) {
    t->setup(ctx);
    EXPECT_EQ(t->threads_used(), t->info().category == "cpu_multi" ? 3 : 1);
    t->teardown();
  }
}

TEST(build_info_reports_optimized_profile) {
  BuildInfo b = current_build_info();
  EXPECT_EQ(b.flags_profile, 2);
  EXPECT_TRUE(b.optimized);
  EXPECT_TRUE(!b.os.empty());
  EXPECT_TRUE(logical_core_count() >= 1);
}

namespace {
// expected_checksum が setup() で初めて決まるテスト (行列積と同じ形)
class LateExpectedTest : public FakeWindowTest {
 public:
  LateExpectedTest() : FakeWindowTest("late", 1'000'000, {kSteady}) {}
  void setup(const TestContext&) override { expected_ = 777; }
  std::uint64_t expected_checksum() const override { return expected_; }

 private:
  std::uint64_t expected_ = 0;
};
}  // namespace

TEST(runner_reads_expected_checksum_after_setup) {
  std::vector<TestPtr> tests;
  tests.push_back(std::make_unique<LateExpectedTest>());
  Runner runner;
  SuiteResult r = runner.run_tests(std::move(tests), {});
  EXPECT_TRUE(r.tests[0].valid);
  EXPECT_EQ(r.tests[0].expected_checksum, 777u);
}

// ---- JSON (schema 9) と要約の書式 ------------------------------------------------------

TEST(json_schema9_keys) {
  RunConfig cfg = peak_only_config();
  cfg.policy.sustained_phase = true;
  Runner runner(cfg);
  SuiteResult r = runner.run_with_factory([] {
    std::vector<TestPtr> v;
    v.push_back(fake("cpu.fake", 1'000'000, {kSteady}));
    return v;
  });
  const std::string json = to_json(r, false);
  for (const char* key : {"\"schema_version\":9", "\"score_formula\":\"reference_ns_per_unit / median_ns_per_unit * 1000\"",
                          "\"config\":{\"warmup_windows\":1,\"measured_windows\":5,",
                          "\"check_clock\":\"worker_max\",\"start_touch_ghz\":",
                          "\"start_touch_mean_ghz\":", "\"baseline_mean_ghz\":", "\"mean_ghz\":", "\"check_mean_ghz\":[",
                          "\"start_wait_ms\":50,", "\"baseline_ghz\":",
                          "\"recheck\":{\"max_per_attempt\":2,\"interval_ms\":20,\"budget_ms\":10000,\"used_ms\":0,"
                          "\"exhausted\":false}",
                          "\"window_ms\":200,\"reference_ns_per_unit\":1000000,\"median_ns_per_unit\":1000000,",
                          "\"checksum_ok\":true", "\"check_ghz\":[", "\"recheck_budget_exhausted\":false",
                          "\"t_start_ms\":", "\"cpu_khz_before\":", "\"cpu_khz_after\":", "\"cpu_cap_khz\":",
                          "\"workers\":[{\"worker\":0,\"ghz_before\":2.000,\"ghz_after\":3.000}]",
                          "\"windows\":[{\"warmup\":true,\"units\":181,\"ns_per_unit\":1100000,",
                          "\"attempt_log\":[{\"attempt\":1,\"adopted\":true,", "\"phase\":\"sustained\"",
                          "\"summary_parts\":[\"MobileBench v"}) {
    EXPECT_TRUE(contains(json, key));
    if (!contains(json, key)) std::printf("    missing: %s\n", key);
  }
  // schema 7 までのキーは消した
  for (const char* key : {"\"warmup_runs\"", "\"measured_runs\"", "\"reference_ns\"", "\"warmup_ns\"", "\"runs_ns\"",
                          "\"median_ns\"", "\"run_details\"", "\"busy_ns\"", "\"diagnostics\":{"}) {
    EXPECT_TRUE(!contains(json, key));
    if (contains(json, key)) std::printf("    unexpected: %s\n", key);
  }
}

TEST(runner_records_conditions_and_summary) {
  std::vector<TestPtr> tests;
  tests.push_back(fake("cpu.fake", 1'000'000, {kSteady}));
  Runner runner;
  int calls = 0;
  runner.set_condition_probe([&] {
    ++calls;
    return Conditions{{"thermal_status", std::to_string(calls)}, {"power_save", "false"}};
  });
  SuiteResult r = runner.run_tests(std::move(tests), {});
  EXPECT_EQ(calls, 2);  // テスト開始時と終了時
  EXPECT_EQ(r.tests[0].conditions_before.at("thermal_status"), std::string("1"));
  EXPECT_EQ(r.tests[0].conditions_after.at("thermal_status"), std::string("2"));
  // 要約: テスト ID、状態、窓の行が入る。状態は先頭に全項目、テストでは base と違う項目だけ
  EXPECT_TRUE(contains(r.summary_text, "\n[peak cpu.fake] npu 1000000 ref 1000000 score 1000.0 threads 1 win 200ms "
                                       "@2.50G spread 2.0% attempts 1\n"));
  EXPECT_TRUE(contains(r.summary_text, "\ncond(base) power_save=false thermal_status=1\n"));
  EXPECT_TRUE(contains(r.summary_text, "\n  cond = -> thermal_status=2\n"));
  // cur 以降 (cur と cap) は、実行環境の cpufreq の値で変わる (GitHub のランナーでも、読める VM がある) ので見ない
  EXPECT_TRUE(contains(r.summary_text, "\n  ghz 2.00>3.00 cur "));
  EXPECT_TRUE(contains(r.summary_text, "\n  W  181u 1100000ns cpu? umax 0.00\n"));
  EXPECT_TRUE(contains(r.summary_text, "\n  #1 200u 1000000ns cpu? umax 0.00\n"));
  EXPECT_TRUE(contains(r.summary_text, "\n  #5 201u 995000ns cpu? umax 0.00\n"));
  const std::string json = to_json(r, true);
  EXPECT_TRUE(contains(json, "\"summary_text\": \"MobileBench v"));
  EXPECT_TRUE(contains(json, "\"thermal_status\": \"1\""));
}

TEST(pretty_json_keeps_number_arrays_on_one_line) {
  SuiteResult r;
  TestResult t;
  t.id = "x";
  AttemptRecord a;
  a.ns_per_unit = {1, 2, 3};
  t.attempt_log.push_back(a);
  r.tests.push_back(t);
  const std::string json = to_json(r, true);
  EXPECT_TRUE(contains(json, "\"ns_per_unit\": [1, 2, 3]"));
}

// ---- TimedUnitTest を BenchmarkTest として使う (実スレッド。不変条件だけを確かめる。P2.4) -------------------

TEST(timed_unit_test_telemetry_single_thread) {
  detail::TimedUnitTest t(std::make_unique<detail::SieveTimedKernel>(100'000, 9'592), false);
  TestContext ctx;
  t.setup(ctx);
  t.before_run();
  const WindowedRun run = t.run_windows(10'000'000, 1, 2);  // テストの中だけの短い窓
  t.after_run();
  EXPECT_TRUE(run.checksum_ok);
  EXPECT_EQ(run.windows.size(), 3u);
  RunTelemetry tel = t.take_telemetry();
  EXPECT_EQ(tel.workers.size(), 1u);
  EXPECT_EQ(tel.windows.size(), 3u);
  std::int64_t measured_units = 0;
  for (size_t k = 0; k < tel.windows.size(); ++k) {
    EXPECT_EQ(tel.windows[k].size(), 1u);
    EXPECT_EQ(tel.windows[k][0].units, run.windows[k].units);
    if (k >= 1) measured_units += tel.windows[k][0].units;
#if defined(__linux__)
    if (tel.windows[k][0].units > 0) EXPECT_TRUE(!tel.windows[k][0].cpus.empty());
#endif
  }
  EXPECT_EQ(tel.workers[0].units, measured_units);  // 本計測の窓の合計
  EXPECT_EQ(t.expected_checksum(), 9'592u);
  EXPECT_EQ(t.observed_checksum(), 9'592u);
#if defined(__x86_64__) || defined(__aarch64__) || defined(__arm64__)
  EXPECT_TRUE(tel.workers[0].ghz_before > 0.0);
  EXPECT_TRUE(tel.workers[0].ghz_after > 0.0);
#endif
  t.teardown();
}

TEST(timed_unit_test_telemetry_multi_thread) {
  detail::TimedUnitTest t(std::make_unique<detail::MatmulPieceKernel>(128), true);
  TestContext ctx;
  ctx.threads = 3;
  t.setup(ctx);
  t.before_run();
  const WindowedRun run = t.run_windows(10'000'000, 1, 2);
  t.after_run();
  EXPECT_TRUE(run.checksum_ok);
  RunTelemetry tel = t.take_telemetry();
  EXPECT_EQ(tel.workers.size(), 3u);
  EXPECT_EQ(tel.windows.size(), 3u);
  for (size_t k = 0; k < tel.windows.size() && k < run.windows.size(); ++k) {
    EXPECT_EQ(tel.windows[k].size(), 3u);
    std::int64_t units = 0;
    for (const auto& x : tel.windows[k]) units += x.units;
    EXPECT_EQ(units, run.windows[k].units);
  }
  for (int w = 0; w < 3; ++w) EXPECT_EQ(tel.workers[static_cast<size_t>(w)].worker, w);
  t.teardown();
}

TEST(clock_probe_is_plausible) {
  const double ghz = detail::estimate_clock_ghz();
#if defined(__x86_64__) || defined(__aarch64__) || defined(__arm64__)
  // 即値加算の消去などで値が跳ね上がっていないこと (現実の CPU は 0.3〜7GHz 程度)
  EXPECT_TRUE(ghz > 0.3 && ghz < 7.0);
#else
  EXPECT_EQ(ghz, 0.0);
#endif
}

TEST(inload_probe_records_load_clock) {
  detail::TimedUnitTest t(std::make_unique<detail::SieveTimedKernel>(2'000'000, 148'933), true);
  t.enable_inload_probe(true);
  TestContext ctx;
  ctx.threads = 2;
  t.setup(ctx);
  const WindowedRun run = t.run_windows(20'000'000, 1, 1);
  EXPECT_TRUE(run.checksum_ok);
  RunTelemetry tel = t.take_telemetry();
#if defined(__x86_64__) || defined(__aarch64__)
  for (const auto& w : tel.workers) {
    if (w.units > 0) EXPECT_TRUE(w.ghz_load_avg > 0 && w.ghz_load_max >= w.ghz_load_avg);
  }
#endif
  t.teardown();
}

// ---- 診断 (クラスタ / ブースト) -----------------------------------------------------

#include "diagnostics.h"

TEST(cpu_clusters_group_by_capacity_and_max_freq) {
  CpuTopology t;
  t.max_khz = {3532800, 3532800, 3532800, 3532800, 3532800, 3532800, 4320000, 4320000};
  t.capacity = {792, 792, 792, 792, 792, 792, 1024, 1024};
  auto c = detail::cpu_clusters(t, 8);
  EXPECT_EQ(c.size(), 2u);
  EXPECT_TRUE(c[0] == (std::vector<int>{6, 7}));  // 速いクラスタが先
  EXPECT_TRUE(c[1] == (std::vector<int>{0, 1, 2, 3, 4, 5}));
  CpuTopology none;
  EXPECT_TRUE(detail::cpu_clusters(none, 8).empty());  // 情報がなければ固定しない
}

TEST(cluster_measure_reports_per_clock_metrics) {
#if defined(__linux__)
  const std::vector<std::vector<int>> masks{{0}};  // cpu0 に固定
#else
  const std::vector<std::vector<int>> masks{{}};
#endif
  ClusterMeasure m = detail::run_cluster_measure("matmul128", masks, 20);
  EXPECT_TRUE(m.error.empty());
  EXPECT_EQ(m.threads, 1);
  EXPECT_TRUE(m.ms_per_unit > 0);
  EXPECT_TRUE(m.max_ms_per_unit >= m.ms_per_unit);
  EXPECT_TRUE(m.gflops > 0);
#if defined(__linux__)
  EXPECT_TRUE(m.pinned);
  EXPECT_TRUE(m.cpus == (std::vector<int>{0}));
#endif
#if defined(__x86_64__) || defined(__aarch64__)
  EXPECT_TRUE(m.ghz_load > 0.3 && m.ghz_load < 7.0);
  EXPECT_NEAR(m.mcycles_per_unit, m.ms_per_unit * m.ghz_load, 1e-9);
  EXPECT_TRUE(m.flops_per_cycle > 0);
#endif
  ClusterMeasure s = detail::run_cluster_measure("sieve", {{}, {}}, 2);
  EXPECT_TRUE(s.error.empty());
  EXPECT_EQ(s.threads, 2);
  EXPECT_EQ(s.gflops, 0.0);
}

TEST(boost_trace_records_samples) {
  std::atomic<bool> cancelled{false};
  BoostTrace b = detail::run_boost_trace(0, 150, cancelled);
  EXPECT_TRUE(!b.samples.empty());
  for (size_t i = 1; i < b.samples.size(); ++i) EXPECT_TRUE(b.samples[i].t_ms >= b.samples[i - 1].t_ms);
  EXPECT_TRUE(b.samples[0].unit_ms > 0);
}

TEST(cluster_measure_flags_pin_as_honored_only_when_on_requested_cpu) {
#if defined(__linux__)
  ClusterMeasure m = detail::run_cluster_measure("sieve", {{0}}, 1);
  EXPECT_TRUE(m.pinned);
  EXPECT_TRUE(m.error.empty());
#endif
  ClusterMeasure u = detail::run_cluster_measure("sieve", {{}}, 1);  // 固定しない
  EXPECT_TRUE(!u.pinned);
}

// ---- 正式な手順: peak / sustained の 2 段階と、ピーク段階の手順 (P3.8) ------------------------------------

TEST(full_procedure_runs_start_wait_then_peak_then_sustained) {
  RunConfig cfg = peak_only_config();
  cfg.policy.sustained_phase = true;
  cfg.threads = 2;
  Runner runner(cfg);
  std::vector<std::string> phases_seen;
  std::vector<int> start_wait_ms;
  int start_wait_limit = 0;
  std::vector<int> steps;
  int total = 0;
  SuiteResult r = runner.run_with_factory(
      [] {
        std::vector<TestPtr> v;
        v.push_back(fake("a", 2'000'000, {kSteady}));
        v.push_back(fake("b", 4'000'000, {kSteady}));
        return v;
      },
      [&](const Progress& p) {
        if (phases_seen.empty() || phases_seen.back() != p.phase) phases_seen.push_back(p.phase);
        if (p.phase == "start_wait") {
          start_wait_ms.push_back(p.wait_ms);
          start_wait_limit = p.wait_limit_ms;
        }
        steps.push_back(p.step);
        total = p.total_steps;
      });
  EXPECT_EQ(r.phases.size(), 2u);
  EXPECT_EQ(r.phases[0].name, std::string("peak"));
  EXPECT_EQ(r.phases[1].name, std::string("sustained"));
  EXPECT_EQ(r.tests.size(), 4u);
  EXPECT_TRUE(r.valid);
  // 進捗の phase の順: prepare (開始のタッチ直後のクロック) -> start_wait -> prepare (基準クロック) -> peak -> sustained
  EXPECT_TRUE(phases_seen == (std::vector<std::string>{"prepare", "start_wait", "prepare", "peak", "sustained"}));
  EXPECT_TRUE(start_wait_ms == (std::vector<int>{0}));  // 1 秒ごとの通知 (50 ms の待ちでは 1 回)
  EXPECT_EQ(start_wait_limit, 50);
  EXPECT_EQ(r.start_wait_ms, 50);
  for (size_t i = 1; i < steps.size(); ++i) EXPECT_TRUE(steps[i] >= steps[i - 1]);
  EXPECT_EQ(steps.back(), total);
  // ステップ: 開始 3 + peak (待ち 1 + 計測 1) x 2 + 事前負荷 1 + sustained (計測 1) x 2
  EXPECT_EQ(total, 3 + 4 + 1 + 2);
  // 持続率 = 持続のスコア ÷ ピークのスコア
  EXPECT_NEAR(r.retention, r.phases[1].score / r.phases[0].score, 1e-9);
  EXPECT_NEAR(r.overall_score, r.phases[0].score, 1e-9);
  // peak は回復待ちをする / sustained は事前負荷をする
  EXPECT_EQ(r.tests[0].wait_ms, 20);
  EXPECT_EQ(r.tests[2].wait_ms, -1);
  EXPECT_TRUE(r.tests[2].check_ghz.empty());
  EXPECT_TRUE(r.precondition.ms >= 60 && r.precondition.ms <= 120);
#if defined(__x86_64__) || defined(__aarch64__)
  EXPECT_TRUE(r.start_touch_mean_ghz > 0.3);
  EXPECT_TRUE(r.baseline_mean_ghz > 0.3);
  EXPECT_TRUE(r.precondition.mean_ghz > 0.3);
#endif
  // 判定の値 (ワーカーごとの推定値の最大) は、記録だけの平均以上
  EXPECT_TRUE(r.start_touch_ghz >= r.start_touch_mean_ghz - 1e-9);
  EXPECT_TRUE(r.baseline_ghz >= r.baseline_mean_ghz - 1e-9);
  EXPECT_TRUE(r.precondition.ghz >= r.precondition.mean_ghz - 1e-9);
  EXPECT_TRUE(r.tests[0].recovered);
  EXPECT_EQ(r.tests[0].check_ghz.size(), 1u);
  EXPECT_EQ(r.tests[0].attempts, 1);
  EXPECT_TRUE(contains(r.summary_text, "\nclock touch "));
  EXPECT_TRUE(contains(r.summary_text, "GHz -> wait 50ms -> baseline "));
  EXPECT_TRUE(contains(r.summary_text, "GHz(max-worker, mean "));
  EXPECT_TRUE(contains(r.summary_text, ") | recheck used 0/10000ms | precondition "));
  EXPECT_TRUE(contains(r.summary_text, "[sustained a] npu "));
  // 持続段階には待ちがないので、wait と chk を出さない
  const auto pos = r.summary_text.find("[sustained a] npu ");
  if (pos != std::string::npos) {
    const std::string line = r.summary_text.substr(pos, r.summary_text.find('\n', pos) - pos);
    EXPECT_TRUE(!contains(line, " wait ") && !contains(line, " chk "));
  }
}

TEST(peak_wait_is_min_rest_when_recovered_at_first_check) {
  Runner runner(peak_only_config());  // recovered_ratio = 0
  int max_limit = 0;
  SuiteResult r = runner.run_with_factory(
      [] {
        std::vector<TestPtr> v;
        v.push_back(fake("a", 1'000'000, {kSteady}));
        return v;
      },
      [&](const Progress& p) {
        if (p.phase == "peak" && p.wait_ms >= 0) max_limit = std::max(max_limit, p.wait_limit_ms);
      });
  EXPECT_EQ(r.tests[0].wait_ms, 20);
  EXPECT_EQ(r.tests[0].check_ghz.size(), 1u);
  EXPECT_TRUE(r.tests[0].recovered);
  EXPECT_TRUE(!r.tests[0].recheck_budget_exhausted);
  EXPECT_EQ(r.recheck.used_ms, 0);
  EXPECT_EQ(max_limit, 20 + 2 * 20);  // 回復待ちの上限: min_rest + max_rechecks x check_interval
  EXPECT_TRUE(contains(r.summary_text, " attempts 1 wait 20ms chk "));
}

TEST(peak_wait_rechecks_twice_and_records_not_recovered) {
#if defined(__x86_64__) || defined(__aarch64__)
  RunConfig cfg = peak_only_config();
  // 基準クロックの 1e9 倍には決して届かないので、必ず「回復せず」になる (テストの中だけの値)
  cfg.policy.recovered_ratio = 1e9;
  Runner runner(cfg);
  SuiteResult r = runner.run_with_factory([] {
    std::vector<TestPtr> v;
    v.push_back(fake("never", 1'000'000, {kSteady}));
    return v;
  });
  EXPECT_TRUE(r.baseline_ghz > 0.0);
  EXPECT_EQ(r.tests.size(), 1u);
  const TestResult& t = r.tests[0];
  EXPECT_TRUE(!t.recovered);
  EXPECT_EQ(t.check_ghz.size(), 3u);  // 確認 1 回 + 確かめ直し 2 回
  EXPECT_EQ(t.wait_ms, 20 + 2 * 20);  // min_rest + 2 x check_interval
  EXPECT_NEAR(t.recovery_ghz, t.check_ghz.back(), 1e-12);  // 最後の確認の値
  // 確認ごとに、判定の値 (最大) と記録だけの平均を残す。採用した回の値は attempt_log と同じ
  EXPECT_EQ(t.check_mean_ghz.size(), t.check_ghz.size());
  for (size_t i = 0; i < t.check_ghz.size() && i < t.check_mean_ghz.size(); ++i) {
    EXPECT_TRUE(t.check_mean_ghz[i] > 0.0 && t.check_ghz[i] >= t.check_mean_ghz[i] - 1e-9);
  }
  EXPECT_TRUE(t.attempt_log[0].check_ghz == t.check_ghz);
  EXPECT_TRUE(t.attempt_log[0].check_mean_ghz == t.check_mean_ghz);
  EXPECT_TRUE(!t.recheck_budget_exhausted);
  EXPECT_EQ(r.recheck.used_ms, 40);
  EXPECT_TRUE(t.valid);  // 「回復せず」でも測る
  EXPECT_TRUE(contains(r.summary_text, " attempts 1 wait 60ms(NOT recovered) chk "));
#endif
}

TEST(peak_recheck_budget_is_shared_across_tests) {
#if defined(__x86_64__) || defined(__aarch64__)
  RunConfig cfg = peak_only_config();
  cfg.policy.recovered_ratio = 1e9;              // 決して回復しない
  cfg.policy.recheck_budget_ms = 3 * 20;         // 確かめ直し 3 回ぶん
  Runner runner(cfg);
  SuiteResult r = runner.run_with_factory([] {
    std::vector<TestPtr> v;
    for (const char* id : {"t1", "t2", "t3"}) v.push_back(fake(id, 1'000'000, {kSteady}));
    return v;
  });
  EXPECT_EQ(r.tests.size(), 3u);
  if (r.tests.size() == 3) {
    // 1 本目: 確かめ直し 2 回 (テストごとの上限)
    EXPECT_EQ(r.tests[0].check_ghz.size(), 3u);
    EXPECT_EQ(r.tests[0].wait_ms, 60);
    EXPECT_TRUE(!r.tests[0].recheck_budget_exhausted);
    // 2 本目: 確かめ直し 1 回で、合計の上限に達して打ち切る
    EXPECT_EQ(r.tests[1].check_ghz.size(), 2u);
    EXPECT_EQ(r.tests[1].wait_ms, 40);
    EXPECT_TRUE(r.tests[1].recheck_budget_exhausted);
    // 3 本目: 確認 1 回だけ
    EXPECT_EQ(r.tests[2].check_ghz.size(), 1u);
    EXPECT_EQ(r.tests[2].wait_ms, 20);
    EXPECT_TRUE(r.tests[2].recheck_budget_exhausted);
    for (const auto& t : r.tests) EXPECT_TRUE(!t.recovered);
  }
  EXPECT_EQ(r.recheck.used_ms, 60);
  EXPECT_TRUE(r.recheck.exhausted);
  EXPECT_TRUE(contains(r.summary_text, " wait 40ms(NOT recovered)(budget) chk "));
  EXPECT_TRUE(contains(r.summary_text, "| recheck used 60/60ms |"));
  EXPECT_TRUE(contains(to_json(r, false), "\"used_ms\":60,\"exhausted\":true}"));
#endif
}

TEST(sustained_only_skips_start_wait) {
  RunConfig cfg = peak_only_config();
  cfg.policy.peak_phase = false;
  cfg.policy.sustained_phase = true;
  cfg.policy.start_wait_ms = 5000;  // 行われれば 5 秒かかる
  Runner runner(cfg);
  std::set<std::string> phases;
  const auto t0 = std::chrono::steady_clock::now();
  SuiteResult r = runner.run_with_factory(
      [] {
        std::vector<TestPtr> v;
        v.push_back(fake("a", 1'000'000, {kSteady}));
        return v;
      },
      [&](const Progress& p) { phases.insert(p.phase); });
  EXPECT_TRUE(phases.count("start_wait") == 0);
  EXPECT_TRUE(phases.count("prepare") == 0);
  EXPECT_EQ(r.start_wait_ms, 0);
  EXPECT_EQ(r.baseline_ghz, 0.0);
  EXPECT_EQ(r.baseline_mean_ghz, 0.0);
  EXPECT_EQ(r.phases.size(), 1u);
  EXPECT_EQ(r.tests[0].wait_ms, -1);
  EXPECT_TRUE(std::chrono::steady_clock::now() - t0 < std::chrono::milliseconds(4000));
}
