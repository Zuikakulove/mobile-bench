#include "diagnostics.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <map>
#include <thread>

#include "clock_probe.h"
#include "mobilebench/runner.h"
#include "platform.h"
#include "tests/cpu_kernels.h"
#include "tests/timed_kernels.h"
#include "tests/timed_unit_test.h"
#include "worker_pool.h"

namespace mb::detail {

namespace {

constexpr int kSizes[] = {64, 128, 192, 256, 384, 576, 768};
constexpr size_t kSizeCount = sizeof(kSizes) / sizeof(kSizes[0]);
// 行列サイズの掃引の窓 (診断だけの値。docs/PHASE1_PLAN.md P3.13 (3))
constexpr int kSweepWarmupWindows = 1;
constexpr int kSweepMeasuredWindows = 3;

constexpr int kBoostIdleMs[] = {1000, 4000};  // 休止時間
constexpr int kBoostLoadMs = 2000;            // 連続負荷の長さ
constexpr size_t kBoostCount = sizeof(kBoostIdleMs) / sizeof(kBoostIdleMs[0]);

// クラスタ別の計測。各カーネルを 1 スレッドと N スレッド (コアごとに 1 本) で測る。
// units は 1 スレッドあたりの単位数 (この前にウォームアップを行う。matmul576p は 81 片、ほかは 1 単位)
struct ClusterSpec {
  const char* kernel;
  int units;
};
constexpr ClusterSpec kClusterSpecs[] = {
    {"sieve", 6},         // 0.2.x のスコア対象の単位 (上限 4000 万)。ビルドの間の比較 (§6 V24)
    {"matmul128", 300},   // 0.2.x と同じ処理 (n=128 の 1 回)。同上
    {"sieve1m", 60},      // スコア対象の単位 (上限 100 万)。規則 4・5 の確認 (§6 V21)
    {"matmul576p", 243},  // スコア対象の単位 (n=576 の 1 片)。行列積 3 回ぶん。max が片の最大時間 (§1.8 (1))
    // 篩の変種 (上限 100 万)。最内ループの位置だけを 0、16、32、48 バイトずらしたもの。同じビルドの中で、
    // 位置によって遅いコアの速さが変わるかを見る (§6 V24。docs/PHASE2_PLAN.md P3.5。0.4.0)
    {"sieve1m@0", 60},
    {"sieve1m@16", 60},
    {"sieve1m@32", 60},
    {"sieve1m@48", 60},
};
constexpr size_t kClusterSpecCount = sizeof(kClusterSpecs) / sizeof(kClusterSpecs[0]);
constexpr int kMeasuresPerCluster = static_cast<int>(kClusterSpecCount) * 2;  // 1T と NT

// kernel 名から、カーネル、1 単位の浮動小数点演算数 (行列積以外は 0)、既定のウォームアップの単位数を作る
std::unique_ptr<TimedKernel> make_cluster_kernel(const std::string& name, double& flops_per_unit, int& warmup) {
  flops_per_unit = 0.0;
  warmup = 1;
  if (name == "sieve") return std::make_unique<SieveTimedKernel>(kSieveLimit, kSievePrimeCount);
  if (name == "sieve1m") return std::make_unique<SieveTimedKernel>(kSieveUnitLimit, kSieveUnitPrimeCount);
  // 変種 (§6 V24)。スコア対象 (sieve1m) は正式なカーネル (kernels::sieve_segmented) で、@0 とは別の関数
  const struct {
    const char* name;
    kernels::SieveFn fn;
  } variants[] = {{"sieve1m@0", &kernels::sieve_segmented_shift0},
                  {"sieve1m@16", &kernels::sieve_segmented_shift16},
                  {"sieve1m@32", &kernels::sieve_segmented_shift32},
                  {"sieve1m@48", &kernels::sieve_segmented_shift48}};
  for (const auto& v : variants) {
    if (name == v.name) return std::make_unique<SieveTimedKernel>(kSieveUnitLimit, kSieveUnitPrimeCount, v.fn);
  }
  if (name == "matmul128") {
    const int n = 128;
    flops_per_unit = 2.0 * n * n * static_cast<double>(n);
    return std::make_unique<MatmulWholeKernel>(n);
  }
  if (name == "matmul576p") {
    flops_per_unit = 2.0 * kMatmulBlock * kMatmulBlock * static_cast<double>(kMatmulSize);
    warmup = kMatmulPieceCount;  // 行列積 1 回ぶん
    return std::make_unique<MatmulPieceKernel>(kMatmulSize);
  }
  return nullptr;
}

void sleep_ms(int ms, const std::atomic<bool>& cancelled) {
  for (int slept = 0; slept < ms && !cancelled.load(); slept += 50) {
    std::this_thread::sleep_for(std::chrono::milliseconds(std::min(50, ms - slept)));
  }
}

std::int64_t now_ns() {
  return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

double average_load_ghz(const std::vector<WorkerTelemetry>& workers) {
  double sum = 0.0;
  int n = 0;
  for (const auto& w : workers) {
    if (w.ghz_load_avg > 0) {
      sum += w.ghz_load_avg;
      ++n;
    }
  }
  return n > 0 ? sum / n : 0.0;
}

double median_of(std::vector<double> v) {
  if (v.empty()) return 0.0;
  std::sort(v.begin(), v.end());
  const size_t n = v.size();
  return n % 2 == 1 ? v[n / 2] : (v[n / 2 - 1] + v[n / 2]) / 2.0;
}

// 行列サイズの掃引の 1 回 (シングルまたはマルチ)。GFLOPS は本計測の窓の (単位/秒) の中央値から求める
struct SweepMeasured {
  double gflops = 0.0;
  bool valid = false;
  std::vector<WorkerTelemetry> workers;
  std::vector<int> cpus;  // ワーカー 0 が本計測の窓で動いた CPU
};

SweepMeasured sweep_measure(int n, int threads, bool multithread, int window_ms) {
  SweepMeasured m;
  TimedUnitTest test(std::make_unique<MatmulPieceKernel>(n), multithread);
  test.enable_inload_probe(true);
  TestContext ctx;
  ctx.threads = threads;
  test.setup(ctx);
  const WindowedRun run =
      test.run_windows(static_cast<std::int64_t>(window_ms) * 1'000'000, kSweepWarmupWindows, kSweepMeasuredWindows);
  std::vector<double> rates;
  bool zero = false;
  for (size_t k = kSweepWarmupWindows; k < run.windows.size(); ++k) {
    rates.push_back(run.windows[k].units_per_sec);
    if (run.windows[k].ns_per_unit <= 0) zero = true;
  }
  const double flops_per_unit = 2.0 * kMatmulBlock * kMatmulBlock * static_cast<double>(n);
  m.gflops = flops_per_unit * median_of(rates) / 1e9;
  m.valid = run.checksum_ok && !zero && rates.size() == static_cast<size_t>(kSweepMeasuredWindows);
  const RunTelemetry tel = test.take_telemetry();
  m.workers = tel.workers;
  for (size_t k = kSweepWarmupWindows; k < tel.windows.size(); ++k) {
    if (tel.windows[k].empty()) continue;
    for (int c : tel.windows[k].front().cpus) {
      if (std::find(m.cpus.begin(), m.cpus.end(), c) == m.cpus.end()) m.cpus.push_back(c);
    }
  }
  std::sort(m.cpus.begin(), m.cpus.end());
  test.teardown();
  return m;
}

}  // namespace

std::vector<std::vector<int>> cpu_clusters(const CpuTopology& t, int cpu_count) {
  if (static_cast<int>(t.capacity.size()) != cpu_count && static_cast<int>(t.max_khz.size()) != cpu_count) return {};
  // (capacity, max_khz) が同じコアを 1 クラスタとする。情報のないコアがあれば諦める
  std::map<std::pair<std::int64_t, std::int64_t>, std::vector<int>> groups;
  for (int cpu = 0; cpu < cpu_count; ++cpu) {
    const std::int64_t cap = cpu < static_cast<int>(t.capacity.size()) ? t.capacity[static_cast<size_t>(cpu)] : -1;
    const std::int64_t khz = cpu < static_cast<int>(t.max_khz.size()) ? t.max_khz[static_cast<size_t>(cpu)] : -1;
    if (cap < 0 && khz < 0) return {};
    groups[{cap, khz}].push_back(cpu);
  }
  std::vector<std::vector<int>> out;
  for (auto it = groups.rbegin(); it != groups.rend(); ++it) out.push_back(it->second);  // 速いクラスタから
  return out;
}

int diagnostics_steps(size_t cluster_count, const DiagnosticsOptions& options) {
  const size_t groups = std::max<size_t>(cluster_count, 1);
  return static_cast<int>(kBoostCount + static_cast<size_t>(std::max(options.probe_samples, 0)) +
                          groups * kMeasuresPerCluster + kSizeCount * 2);
}

int clock_probe_inload_at_ms(int load_ms) { return std::max(load_ms - 15, load_ms / 2); }

namespace {

// ワーカーごとの値 (0 = 推定できなかった) から、平均・最小・最大を求める
void summarize_ghz(const std::vector<double>& values, double& mean, double& lo, double& hi) {
  double sum = 0.0;
  int n = 0;
  mean = lo = hi = 0.0;
  for (double g : values) {
    if (g <= 0) continue;
    lo = n == 0 ? g : std::min(lo, g);
    hi = std::max(hi, g);
    sum += g;
    ++n;
  }
  mean = n > 0 ? sum / n : 0.0;
}

}  // namespace

ClockProbeComparison run_clock_probe_comparison(int threads, int samples, int rest_ms, int load_ms,
                                                const std::atomic<bool>& cancelled, const StepCallback& on_step) {
  using clock = std::chrono::steady_clock;
  ClockProbeComparison out;
  out.workers = std::max(threads, 1);
  out.rest_ms = rest_ms;
  out.load_ms = load_ms;
  out.inload_at_ms = clock_probe_inload_at_ms(load_ms);  // 既定 (100 ms) では 85 ms
  WorkerPool pool(out.workers);
  std::vector<double> current(static_cast<size_t>(out.workers));
  std::vector<double> inload(static_cast<size_t>(out.workers));
  const std::int64_t t0 = now_ns();
  for (int i = 0; i < samples && !cancelled.load(); ++i) {
    on_step("Diagnostics: clock probe " + std::to_string(i + 1) + "/" + std::to_string(samples));
    sleep_ms(rest_ms, cancelled);
    if (cancelled.load()) break;
    ClockProbeSample s;
    s.t_ms = (now_ns() - t0) / 1'000'000;
    // T0: ワーカーを起こす直前に読む共通の時刻。候補 (b) は、全ワーカーがこの時刻から数えて同じ時点で推定する
    const clock::time_point common = clock::now();
    const clock::time_point inload_at = common + std::chrono::milliseconds(out.inload_at_ms);
    pool.run([&](int w) {
      const clock::time_point own_start = clock::now();
      busy_spin_until(inload_at);
      inload[static_cast<size_t>(w)] = estimate_clock_ghz();  // 候補 (b): 全ワーカーが負荷を続けている間の推定
      // 判定の loaded_probe (runner.cpp) と同じく、自分の開始から load_ms が過ぎるまで負荷をかけてから推定する
      busy_spin_until(own_start + std::chrono::milliseconds(out.load_ms));
      current[static_cast<size_t>(w)] = estimate_clock_ghz();
    });
    summarize_ghz(current, s.current_ghz, s.current_min, s.current_max);
    summarize_ghz(inload, s.inload_ghz, s.inload_min, s.inload_max);
    out.samples.push_back(s);
  }
  return out;
}

BoostTrace run_boost_trace(int idle_ms, int load_ms, const std::atomic<bool>& cancelled) {
  BoostTrace trace;
  trace.idle_ms = idle_ms;
  for (int slept = 0; slept < idle_ms && !cancelled.load(); slept += 50) {
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
  }
  SieveTimedKernel kernel(kSieveLimit, kSievePrimeCount);  // 0.2.x と同じ単位 (上限 4000 万)
  kernel.prepare(1);
  kernel.begin(0);
  const std::int64_t start = now_ns();
  while (!cancelled.load()) {
    const std::int64_t t0 = now_ns();
    if (t0 - start >= static_cast<std::int64_t>(load_ms) * 1'000'000) break;
    BoostSample s;
    s.cpu = platform::current_cpu();
    kernel.run_unit(0);
    const std::int64_t t1 = now_ns();
    s.t_ms = (t0 - start) / 1'000'000;
    s.unit_ms = static_cast<double>(t1 - t0) / 1e6;
    s.ghz = quick_clock_ghz();
    trace.samples.push_back(s);
  }
  kernel.release();
  return trace;
}

ClusterMeasure run_cluster_measure(const std::string& kernel_name, const std::vector<std::vector<int>>& masks,
                                   int units_per_thread, int warmup_units) {
  ClusterMeasure m;
  m.kernel = kernel_name;
  m.threads = static_cast<int>(masks.size());
  m.units_per_thread = units_per_thread;
  double flops_per_unit = 0.0;
  int default_warmup = 1;
  std::unique_ptr<TimedKernel> kernel = make_cluster_kernel(kernel_name, flops_per_unit, default_warmup);
  if (!kernel) {
    m.error = "unknown kernel";
    return m;
  }
  const int warmup = warmup_units >= 0 ? warmup_units : default_warmup;
  const bool is_matmul = flops_per_unit > 0;
  kernel->prepare(m.threads);

  struct alignas(64) PerThread {
    double ms_sum = 0.0;
    std::int64_t max_ns = 0;
    double ghz_sum = 0.0;
    int ghz_count = 0;
    std::uint64_t cpu_mask = 0;
    bool pinned = false;
  };
  std::vector<PerThread> per(static_cast<size_t>(m.threads));
  std::atomic<int> ready{0};
  std::atomic<bool> go{false};
  std::vector<std::thread> threads;
  for (int i = 0; i < m.threads; ++i) {
    threads.emplace_back([&, i] {
      PerThread& r = per[static_cast<size_t>(i)];
      r.pinned = !masks[static_cast<size_t>(i)].empty() && platform::pin_current_thread(masks[static_cast<size_t>(i)]);
      platform::configure_benchmark_thread();
      ready.fetch_add(1);
      while (!go.load()) std::this_thread::yield();
      kernel->begin(i);
      for (int u = 0; u < warmup; ++u) kernel->run_unit(i);  // ウォームアップ
      std::int64_t last_probe = 0;
      for (int u = 0; u < units_per_thread; ++u) {
        const int cpu = platform::current_cpu();
        if (cpu >= 0 && cpu < 64) r.cpu_mask |= std::uint64_t{1} << cpu;
        const std::int64_t t0 = now_ns();
        kernel->run_unit(i);
        const std::int64_t t1 = now_ns();
        r.ms_sum += static_cast<double>(t1 - t0) / 1e6;
        r.max_ns = std::max(r.max_ns, t1 - t0);
        if (t1 - last_probe >= 5'000'000) {
          r.ghz_sum += quick_clock_ghz();
          ++r.ghz_count;
          last_probe = now_ns();
        }
      }
      kernel->finish(i);  // 途中の行列積を完了させて照合する (計測の外)
    });
  }
  while (ready.load() < m.threads) std::this_thread::yield();
  go.store(true);
  for (auto& t : threads) t.join();

  double ms_total = 0.0, ghz_total = 0.0;
  int ghz_threads = 0;
  bool all_pinned = true;
  bool checksum_ok = true;
  std::uint64_t mask = 0;
  for (size_t i = 0; i < per.size(); ++i) {
    const auto& r = per[i];
    // 固定に成功しても、OS がそのコアを止めている (例: 電力制御でプライムコアを休止) と
    // 別のコアで動くことがある。実際に動いた CPU が指定の範囲内かも確認する
    std::uint64_t requested = 0;
    for (int c : masks[i]) {
      if (c >= 0 && c < 64) requested |= std::uint64_t{1} << c;
    }
    const bool honored = r.pinned && r.cpu_mask != 0 && (r.cpu_mask & ~requested) == 0;
    if (r.pinned && !honored) m.error = "pin ignored by OS (ran on other cores)";
    const double ms = units_per_thread > 0 ? r.ms_sum / units_per_thread : 0.0;
    ms_total += ms;
    m.max_ms_per_unit = std::max(m.max_ms_per_unit, static_cast<double>(r.max_ns) / 1e6);
    if (r.ghz_count > 0) {
      ghz_total += r.ghz_sum / r.ghz_count;
      ++ghz_threads;
    }
    if (is_matmul && ms > 0) m.gflops += flops_per_unit / (ms * 1e6);
    all_pinned = all_pinned && honored;
    mask |= r.cpu_mask;
    checksum_ok = checksum_ok && kernel->checksum_ok(static_cast<int>(i));
  }
  kernel->release();
  if (!checksum_ok) m.error = "checksum mismatch";
  m.pinned = all_pinned;
  m.ms_per_unit = m.threads > 0 ? ms_total / m.threads : 0.0;
  m.ghz_load = ghz_threads > 0 ? ghz_total / ghz_threads : 0.0;
  m.mcycles_per_unit = m.ms_per_unit * m.ghz_load;
  if (is_matmul && m.ghz_load > 0) m.flops_per_cycle = (m.gflops / m.threads) / m.ghz_load;
  for (int c = 0; c < 64; ++c) {
    if (mask & (std::uint64_t{1} << c)) m.cpus.push_back(c);
  }
  return m;
}

std::vector<MatmulSweepPoint> run_matmul_sweep(int threads, const std::atomic<bool>& cancelled,
                                               const StepCallback& on_step, int window_ms) {
  std::vector<MatmulSweepPoint> points;
  for (int n : kSizes) {
    if (cancelled.load()) break;
    MatmulSweepPoint p;
    p.n = n;
    p.threads = threads;
    const std::int64_t matrix_bytes = static_cast<std::int64_t>(n) * n * static_cast<std::int64_t>(sizeof(double));
    p.st_working_set_bytes = matrix_bytes * 3;
    p.mt_working_set_bytes = matrix_bytes * (2 + threads);

    on_step("Diagnostics: matmul n=" + std::to_string(n) + " (single)");
    const SweepMeasured st = sweep_measure(n, threads, false, window_ms);
    if (cancelled.load()) break;
    on_step("Diagnostics: matmul n=" + std::to_string(n) + " (multi)");
    const SweepMeasured mt = sweep_measure(n, threads, true, window_ms);
    if (cancelled.load()) break;

    p.st_gflops = st.gflops;
    p.mt_gflops = mt.gflops;
    p.valid = st.valid && mt.valid;
    p.mt_workers = mt.workers;
    p.st_ghz_load = average_load_ghz(st.workers);
    p.mt_ghz_load = average_load_ghz(mt.workers);
    p.st_cpus = st.cpus;
    points.push_back(std::move(p));
  }
  return points;
}

void run_diagnostics(int threads, const CpuTopology& topology, const std::vector<std::vector<int>>& clusters,
                     const DiagnosticsOptions& options, const std::atomic<bool>& cancelled,
                     const StepCallback& on_step, Diagnostics& out) {
  // 1. ブーストの持続 (休止の影響を見るため最初に行う)
  for (int idle : kBoostIdleMs) {
    if (cancelled.load()) return;
    on_step("Diagnostics: boost trace (idle " + std::to_string(idle) + "ms)");
    out.boost.push_back(run_boost_trace(idle, kBoostLoadMs, cancelled));
  }

  // 2. 状態を確かめるクロックの比較 (平均、(a) 最大、(b) 負荷中。§6 V22)
  if (cancelled.load()) return;
  out.clock_probe = run_clock_probe_comparison(threads, options.probe_samples, options.probe_rest_ms,
                                               options.probe_load_ms, cancelled, on_step);

  // 3. コアの種類ごとの性能
  std::vector<std::vector<int>> groups = clusters;
  const bool pin = !groups.empty();
  if (!pin) {  // 固定できない環境: 全コアをまとめて 1 グループ (固定しない)
    std::vector<int> all;
    for (int c = 0; c < threads; ++c) all.push_back(c);
    groups.push_back(all);
  }
  for (const auto& cpus : groups) {
    if (cancelled.load()) return;
    ClusterResult cr;
    cr.cpus = cpus;
    if (!cpus.empty()) {
      const auto idx = static_cast<size_t>(cpus.front());
      if (idx < topology.max_khz.size()) cr.max_khz = topology.max_khz[idx];
      if (idx < topology.capacity.size()) cr.capacity = topology.capacity[idx];
    }
    // 1 スレッド: クラスタ内のどこかで動かす / N スレッド: 1 スレッドずつ別のコアに固定
    const std::vector<std::vector<int>> one{pin ? cpus : std::vector<int>{}};
    std::vector<std::vector<int>> each;
    for (int c : cpus) each.push_back(pin ? std::vector<int>{c} : std::vector<int>{});
    std::string label = "Diagnostics: cluster cpu" + std::to_string(cpus.front()) + "-" + std::to_string(cpus.back());
    for (const ClusterSpec& spec : kClusterSpecs) {
      if (cancelled.load()) break;
      on_step(label + " " + spec.kernel + " 1T");
      cr.measures.push_back(run_cluster_measure(spec.kernel, one, spec.units));
      if (cancelled.load()) break;
      on_step(label + " " + spec.kernel + " " + std::to_string(each.size()) + "T");
      cr.measures.push_back(run_cluster_measure(spec.kernel, each, spec.units));
    }
    out.clusters.push_back(std::move(cr));
  }

  // 4. 行列サイズの掃引
  out.matmul_sweep = run_matmul_sweep(threads, cancelled, on_step, /*window_ms=*/200);
}

}  // namespace mb::detail
