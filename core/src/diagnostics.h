// 診断モード: スコアに含めない切り分け用の計測。
//
// 1. ブーストの持続: 休止後に 1 コアへ連続負荷をかけ、実効クロックの推移を記録
// 2. 状態を確かめるクロックの比較: 同じ全コア負荷から、平均 (v0.3.x までの判定の求め方)、(a) 最大 (v0.4.0 からの
//    判定の求め方)、(b) 負荷中の推定の値を並べて記録する (docs/DESIGN.md §5.5、§6 V22)。ここの値は判定に使わない
// 3. コアの種類ごとの性能: クラスタごとにスレッドを固定 (Android/Linux) し、
//    1 クロックあたりの性能 (Mcycles/unit, flops/cycle) を 1 スレッド / 全スレッドで測る。
//    スコア対象の単位 (篩 上限 100 万、行列積 n=576 の 1 片) の時間と、いちばん長かった 1 単位も測る (§6 V21)。
//    篩 上限 4000 万と行列積 n=128 は、ビルドの間の比較 (§6 V24) のために 0.2.x と同じ処理で測る
// 4. 行列サイズの掃引: キャッシュに収まる / 収まらないサイズでの GFLOPS (行列積の片を固定時間方式の窓で測る)
#pragma once

#include <atomic>
#include <functional>
#include <string>
#include <vector>

#include "mobilebench/telemetry.h"

namespace mb::detail {

using StepCallback = std::function<void(const std::string& label)>;

struct DiagnosticsOptions {
  // 状態を確かめるクロックの比較 (§6 V22 は 10 個以上を求める)。休みと負荷の長さは
  // ピーク段階の確認 (RunPolicy の min_rest_ms / probe_load_ms) と同じ値を Runner が渡す
  int probe_samples = 12;
  int probe_rest_ms = 2000;
  int probe_load_ms = 100;
};

// CPU 構成からクラスタ (同じ capacity / 最大周波数のコア群) を求める。情報がなければ空
std::vector<std::vector<int>> cpu_clusters(const CpuTopology& topology, int cpu_count);

int diagnostics_steps(size_t cluster_count, const DiagnosticsOptions& options = {});

// clusters が空なら、コアを固定しない「全コア」1 グループで測る (iOS など)
void run_diagnostics(int threads, const CpuTopology& topology, const std::vector<std::vector<int>>& clusters,
                     const DiagnosticsOptions& options, const std::atomic<bool>& cancelled,
                     const StepCallback& on_step, Diagnostics& out);

// 個別の診断 (テスト用に公開)
BoostTrace run_boost_trace(int idle_ms, int load_ms, const std::atomic<bool>& cancelled);
// samples 回、rest_ms 休んでから全コアに load_ms の負荷をかけ、負荷の直後の推定 (current。平均・最小・最大) と
// 候補 (b) の値を記録する (v0.4.0 からの判定の値 (a) は current の最大)
ClockProbeComparison run_clock_probe_comparison(int threads, int samples, int rest_ms, int load_ms,
                                                const std::atomic<bool>& cancelled, const StepCallback& on_step);
// 候補 (b) を推定する時点 (負荷の開始から)。max(load_ms - 15, load_ms / 2)
int clock_probe_inload_at_ms(int load_ms);
// kernel: "sieve" (上限 4000 万) / "sieve1m" (上限 100 万) / "matmul128" (n=128 の 1 回) / "matmul576p" (n=576 の 1 片)。
// 計測の前に、1 スレッドあたり warmup_units 単位を実行する (負なら、カーネルの既定。matmul576p は 81、ほかは 1)
ClusterMeasure run_cluster_measure(const std::string& kernel, const std::vector<std::vector<int>>& masks,
                                   int units_per_thread, int warmup_units = -1);
// 行列積の片 (n) を、窓 window_ms × (ウォームアップ 1 + 本計測 3) で測る。窓の長さはテストでだけ短くする
std::vector<MatmulSweepPoint> run_matmul_sweep(int threads, const std::atomic<bool>& cancelled,
                                               const StepCallback& on_step, int window_ms);

}  // namespace mb::detail
