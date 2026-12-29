// 計測の内訳 (切り分け用の観測データ)。スコア計算には使わない。
//
// - どの CPU で動いたか / スレッドごとの処理量と時間
// - 実効クロックの推定値 (依存加算チェーン。両 OS 共通の方法)
// - OS が報告する各コアの周波数 (Android / Linux の sysfs。読めない端末では空)
// - CPU 構成 (最大周波数・capacity・キャッシュ)
#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace mb {

// ワーカー 1 本の、計測区間 (6 つの窓) の前後のクロックと、負荷中のクロック
struct WorkerTelemetry {
  int worker = 0;
  std::int64_t units = 0;      // 本計測の窓で完了した単位数の合計 (診断の行列サイズ掃引の表示用)
  double ghz_before = 0.0;     // 計測直前の実効クロック推定値 [GHz] (0 = 未計測)
  double ghz_after = 0.0;      // 計測直後の実効クロック推定値 [GHz]
  double ghz_load_avg = 0.0;   // 負荷中 (作業単位の合間) の実効クロック平均 [GHz]。診断時のみ、0 = 未計測
  double ghz_load_max = 0.0;
};

// ワーカー 1 本の、窓 1 つぶんの記録 (window_recorder.h の WorkerWindow と同じ内容)
struct WindowWorkerTelemetry {
  std::int64_t units = 0;        // この窓で完了した単位数
  std::int64_t ns = 0;           // この窓の実時間 (前の区切りから、この区切りまで)
  std::vector<int> cpus;         // 単位の開始時に見た CPU 番号 (昇順・重複なし)。取得不可なら空
  std::int64_t unit_ns_min = 0;  // この窓でいちばん短かった 1 単位 (単位がなければ 0)
  std::int64_t unit_ns_max = 0;  // この窓でいちばん長かった 1 単位 (単位がなければ 0)
};

struct RunTelemetry {
  std::vector<WorkerTelemetry> workers;
  std::vector<std::vector<WindowWorkerTelemetry>> windows;  // [窓][ワーカー] (ウォームアップの窓から)
};

struct CacheInfo {
  int level = 0;
  std::string type;          // "Data" / "Instruction" / "Unified"
  std::int64_t size_bytes = 0;
  std::string shared_cpus;   // 例: "0-5"
};

struct PerfLevel {  // Apple (hw.perflevelN.*)
  std::string name;
  int logical_cpus = 0;
  std::int64_t l1d_bytes = 0;
  std::int64_t l2_bytes = 0;
  int cpus_per_l2 = 0;
};

struct CpuTopology {
  std::string source;                 // "sysfs" / "sysctl" / "none"
  std::vector<std::int64_t> max_khz;  // CPU 番号順。-1 = 不明
  std::vector<int> capacity;          // cpu_capacity。-1 = 不明
  std::vector<CacheInfo> caches;      // 重複除去済み
  std::vector<PerfLevel> perf_levels;
};

// 行列サイズの掃引 (診断)。行列積の片 (MatmulPieceKernel(n)) を、固定時間方式の窓 (200 ms。ウォームアップ 1 +
// 本計測 3) で測る。GFLOPS = 2 × 64 × 64 × n × (本計測の窓の単位/秒の中央値) ÷ 10^9
struct MatmulSweepPoint {
  int n = 0;
  int threads = 0;
  std::int64_t st_working_set_bytes = 0;  // A + B + C
  std::int64_t mt_working_set_bytes = 0;  // A + B (共有) + C x threads
  double st_gflops = 0.0;
  double mt_gflops = 0.0;
  bool valid = false;
  std::vector<WorkerTelemetry> mt_workers;  // MT のワーカー内訳 (units は本計測の窓の合計)
  double st_ghz_load = 0.0;   // 負荷中の実効クロック (ST)
  double mt_ghz_load = 0.0;   // 負荷中の実効クロック (MT、ワーカー平均)
  std::vector<int> st_cpus;   // ST が動いた CPU
};

// コアの種類ごとの性能 (診断)。Android / Linux ではスレッドをそのクラスタのコアに固定して測る。
// 1 クロックあたりの性能 (Mcycles/unit, flops/cycle) で比べると、クロック状態の違いに左右されない。
struct ClusterMeasure {
  // "sieve" (上限 4000 万) / "sieve1m" (上限 100 万。スコア対象の単位) / "matmul128" (n=128 の 1 回) /
  // "matmul576p" (n=576 の 1 片。スコア対象の単位)
  std::string kernel;
  int threads = 0;
  bool pinned = false;         // コアに固定できたか
  int units_per_thread = 0;
  double ms_per_unit = 0.0;    // スレッド平均
  double max_ms_per_unit = 0.0;  // いちばん長かった 1 単位 (全スレッド。matmul576p では片の最大時間。§1.8 (1))
  double ghz_load = 0.0;       // 負荷中の実効クロック (スレッド平均)
  double mcycles_per_unit = 0.0;  // ms_per_unit x ghz_load (= 1 単位あたりの百万サイクル)
  double gflops = 0.0;         // matmul のみ: 全スレッド合計
  double flops_per_cycle = 0.0;   // matmul のみ: 1 スレッドあたり
  std::vector<int> cpus;       // 実際に動いた CPU
  std::string error;
};

struct ClusterResult {
  std::vector<int> cpus;
  std::int64_t max_khz = -1;
  int capacity = -1;
  std::vector<ClusterMeasure> measures;
};

// ブーストの持続 (診断): 休止の後、1 コアに連続で負荷をかけたときの実効クロックの推移
struct BoostSample {
  std::int64_t t_ms = 0;     // 負荷開始からの経過
  double unit_ms = 0.0;      // 篩 1 単位の時間
  int cpu = -1;
  double ghz = 0.0;          // 単位の直後の実効クロック
};

struct BoostTrace {
  int idle_ms = 0;
  std::vector<BoostSample> samples;
};

// 状態を確かめるクロックの求め方の比較 (診断。docs/DESIGN.md §5.5、§6 V22、docs/PHASE1_PLAN.md P3.13 (1))。
// 同じ全コア負荷 1 回から、3 つの求め方の値を求める。この比較の値そのものは、判定に使わない。
// 負荷は、ワーカーを起こす直前に読んだ共通の時刻 T0 から数える。
//   current: 各ワーカーが自分の開始から load_ms の負荷をかけた直後に推定した値 (estimate_clock_ghz) の平均。
//            v0.3.x までの判定の求め方 (名前は当時のまま)
//   inload : 候補 (b)。全ワーカーが T0 + inload_at_ms まで負荷をかけ、その時点で推定した値。
//            推定の間も、ほかのワーカーは負荷を続けている (推定の後、各ワーカーは load_ms まで負荷を続ける)
// 候補 (a) (ワーカーごとの推定値の最大) は current_max で、v0.4.0 からの判定の求め方 (kCheckClock) である。
// *_ghz はワーカーの平均、*_min / *_max はワーカーごとの値の最小 / 最大 (0 = 推定できなかった)
struct ClockProbeSample {
  std::int64_t t_ms = 0;       // 比較の開始からの経過 (負荷の開始時点)
  double current_ghz = 0.0;
  double current_min = 0.0;
  double current_max = 0.0;
  double inload_ghz = 0.0;
  double inload_min = 0.0;
  double inload_max = 0.0;
};

struct ClockProbeComparison {
  int workers = 0;
  int rest_ms = 0;             // 各回の負荷の前に休む時間 (ピーク段階の最低の休みと同じ)
  int load_ms = 0;             // 全コアにかける負荷の長さ (ピーク段階の確認と同じ)
  int inload_at_ms = 0;        // 候補 (b) を推定する時点 (T0 から)。max(load_ms - 15, load_ms / 2)
  std::vector<ClockProbeSample> samples;
};

struct FreqSamples {
  int interval_ms = 0;
  std::vector<std::int64_t> t_ms;                // スイート開始からの経過時間
  std::vector<std::vector<std::int64_t>> khz;    // [sample][cpu]
};

// 端末の状態 (発熱状態・省電力・充電など)。プラットフォーム層が OS の公式 API で取得して渡す
using Conditions = std::map<std::string, std::string>;

struct Diagnostics {
  std::vector<BoostTrace> boost;
  ClockProbeComparison clock_probe;
  std::vector<ClusterResult> clusters;
  std::vector<MatmulSweepPoint> matmul_sweep;
  FreqSamples freq;
  Conditions conditions_before;
  Conditions conditions_after;
};

}  // namespace mb
