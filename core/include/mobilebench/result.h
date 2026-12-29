#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "mobilebench/telemetry.h"

namespace mb {

// 状態の判定に使うクロックの求め方 (JSON の config.check_clock。docs/DESIGN.md §5.5 の候補 (a)。v0.4.0〜)。
// 全コアに負荷をかけた直後の、ワーカーごとの実効クロックの推定値の最大。開始のタッチ直後、基準、回復の確認、
// 事前負荷の 4 つに使う。平均 (*_mean_ghz) は、v0.3.x の値と比べるための記録で、判定には使わない
inline constexpr const char* kCheckClock = "worker_max";

// 窓 1 つぶんの記録 (採用した回)
struct WindowRecord {
  bool warmup = false;
  std::int64_t units = 0;        // 完了した単位数 (全ワーカーの合計)
  std::int64_t ns_per_unit = 0;  // 1 単位あたりの時間 (0 = 単位が 1 つも終わらなかった)
  double units_per_sec = 0.0;    // ワーカーごとの (完了数 ÷ 実時間) の合計
  std::vector<WindowWorkerTelemetry> workers;
};

// 1 回の試行 (測り直しを含む) の記録 (docs/PHASE1_PLAN.md P3.9)。採用しなかった回も残す
struct AttemptRecord {
  int attempt = 1;                 // 1 始まり
  bool adopted = false;
  int wait_ms = -1;                // 回復待ちの時間 (待っていなければ -1)
  std::vector<double> check_ghz;   // 回復の確認ごとの値 (順に)。ワーカーごとの推定値の最大 (kCheckClock)
  std::vector<double> check_mean_ghz;  // 同じ確認の、ワーカーごとの推定値の平均 (記録だけ。判定には使わない)
  bool recovered = true;
  bool recheck_budget_exhausted = false;  // 確かめ直しの合計の上限で打ち切った
  bool valid = false;
  bool stable = false;
  double spread = 0.0;
  std::int64_t median_ns_per_unit = 0;
  std::vector<std::int64_t> ns_per_unit;  // 本計測の窓
  std::vector<std::int64_t> units;        // 本計測の窓
  int touches = 0;                 // この回の間 (休みの開始から、計測の終わりまで) の画面へのタッチの数
  std::int64_t t_start_ms = 0;     // 負荷の開始 (スイートの開始から)
};

struct TestResult {
  std::string id;
  std::string name;
  std::string category;
  int threads = 1;
  int window_ms = 0;
  std::int64_t reference_ns_per_unit = 0;
  std::int64_t median_ns_per_unit = 0;  // 本計測の窓の ns_per_unit の中央値
  double score = 0.0;                   // reference_ns_per_unit / median_ns_per_unit * 1000
  bool valid = false;                   // 照合が通り、最後まで完了し、本計測の窓に 0 がない
  bool checksum_ok = false;
  std::uint64_t checksum = 0;           // 最後に照合した値 (食い違いがあれば、最初に食い違った値)
  std::uint64_t expected_checksum = 0;  // 照合 1 回ぶんの正しい値
  std::string error;                    // 例外などで失敗した場合のメッセージ
  std::vector<WindowRecord> windows;    // 採用した回の窓 (ウォームアップの窓から)
  std::vector<WorkerTelemetry> workers; // 採用した回の、ワーカーごとのクロック
  std::int64_t t_start_ms = 0;          // 採用した回の負荷の開始 (スイートの開始から)
  std::vector<std::int64_t> cpu_khz_before;  // 計測直前の各コア周波数 (OS 報告値, -1 = 読めない)
  std::vector<std::int64_t> cpu_khz_after;   // 計測直後の各コア周波数
  std::vector<std::int64_t> cpu_cap_khz;     // 計測直前の各コアの周波数上限 (scaling_max_freq)
  Conditions conditions_before;         // テスト開始時の端末の状態
  Conditions conditions_after;          // テスト終了時の端末の状態

  // 段階と状態の判定
  std::string phase;        // "peak" / "sustained"
  int attempts = 1;         // 測った回数 (安定しなければ測り直す)
  double spread = 0.0;      // 本計測の窓の ns_per_unit の (最大 - 最小) / 中央値
  bool stable = false;      // spread が基準以下か
  double ghz = 0.0;         // 計測時の実効クロック (前後の推定値 (全ワーカー) のうち、正の値の平均)
  int wait_ms = -1;         // peak: 計測前の回復待ち時間 (待っていない場合 -1)
  bool recovered = true;    // peak: 確かめ直しの上限までに基準クロックまで回復したか
  double recovery_ghz = 0.0;  // peak: 最後の確認のクロック (check_ghz の最後)
  std::vector<double> check_ghz;          // peak: 採用した回の確認ごとの値 (ワーカーごとの推定値の最大)
  std::vector<double> check_mean_ghz;     // peak: 同じ確認の平均 (記録だけ)
  bool recheck_budget_exhausted = false;  // peak: 採用した回で、確かめ直しの合計の上限に達した

  // このテストの間 (最初の休みの開始から、最後の計測の終わりまで) の画面へのタッチの数
  int touches = 0;
  std::vector<AttemptRecord> attempt_log;  // すべての回 (採用した回を含む)
};

struct PhaseResult {
  std::string name;         // "peak" / "sustained"
  double score = 0.0;       // この段階のテストスコアの幾何平均
  bool valid = false;
  bool stable = false;      // 全テストが安定していたか
};

struct PreconditionResult {
  int ms = 0;               // 事前負荷の時間
  double ghz = 0.0;         // 事前負荷の最後のクロック (ワーカーごとの推定値の最大。落ち着いたかの判定に使う)
  double mean_ghz = 0.0;    // 同じ推定の平均 (記録だけ)
  bool settled = false;     // クロックが落ち着いたか (false = 上限時間で打ち切り)
};

// ピーク段階の確かめ直し (docs/DESIGN.md §5.5 手順 6・7。docs/PHASE1_PLAN.md P3.8)
struct RecheckRecord {
  int max_per_attempt = 0;  // 1 回の試行で確かめ直す回数の上限
  int interval_ms = 0;      // 確かめ直しの前の休み
  int budget_ms = 0;        // ピーク段階の合計の上限 (確かめ直しの前の休みだけを数える)
  int used_ms = 0;          // 使った時間
  bool exhausted = false;   // 合計の上限で打ち切ったことがあるか
};

// 計測中の画面へのタッチの記録 (v0.2.2。docs/PHASE1_PLAN.md P3.11)。判定とスコアには使わない
inline constexpr std::size_t kMaxTouchTimes = 100;  // touch_ms に残す数 (先頭から)

struct InputRecord {
  int touches = 0;                    // run() の実行中のタッチの数 (開始のタッチは含まない)
  std::vector<std::int64_t> touch_ms; // スイートの開始からの時刻 (ms)。先頭の kMaxTouchTimes 個まで
};

struct BuildInfo {
  std::string os;
  std::string arch;
  std::string compiler;
  int flags_profile = 0;
  std::string flags;
  bool optimized = false;
};

struct SuiteResult {
  std::string benchmark_version;
  std::string started_utc;  // 計測を始めた時刻 (UTC、例 "2026-11-15T01:23:45Z")。要約のパートの見出しで実行を見分ける
  BuildInfo build;
  std::map<std::string, std::string> device;  // プラットフォーム層から渡される機種情報
  int warmup_windows = 0;
  int measured_windows = 0;
  int logical_cores = 0;
  std::vector<TestResult> tests;    // 全段階のテスト (phase で区別)
  std::vector<PhaseResult> phases;
  double overall_score = 0.0;  // 最初の段階 (通常は peak) のスコア
  double retention = 0.0;      // 持続率 = sustained / peak (両方あるとき)
  double start_touch_ghz = 0.0;  // 開始のタッチ直後のクロック (kCheckClock。記録するだけ。docs/DESIGN.md §5.5 手順 1)
  double start_touch_mean_ghz = 0.0;  // 同じ推定の平均
  int start_wait_ms = 0;         // 開始待ちの長さ (§5.5 手順 2)
  double baseline_ghz = 0.0;     // 開始待ちの後のクロック (kCheckClock。回復判定の基準。§5.5 手順 3)
  double baseline_mean_ghz = 0.0;  // 同じ推定の平均 (記録だけ)
  RecheckRecord recheck;
  PreconditionResult precondition;
  bool valid = false;          // 全テストが valid か
  bool cancelled = false;      // 利用者が中止した
  bool interrupted = false;    // Runner::interrupt で中止した (計測中にアプリが前面を離れた、など)
  std::string interruption;    // その理由 ("left_foreground")。なければ空
  InputRecord input;
  CpuTopology topology;
  bool diagnostics_enabled = false;
  Diagnostics diagnostics;  // diagnostics_enabled のときのみ JSON に出力
  // 人が読む / チャットに貼るための要約 (summary.cpp)。貼り付けで切れないよう複数のパートに分ける
  std::vector<std::string> summary_parts;
  std::string summary_text;  // summary_parts を順につないだもの
};

// 要約の 1 パートの上限 (UTF-8 のバイト数。終端の行を含む)。docs/DESIGN.md §5.6
inline constexpr std::size_t kSummaryPartMaxChars = 8000;

// 要約をパートに分けて作る (Runner が自動で summary_parts / summary_text に入れる)
std::vector<std::string> make_summary_parts(const SuiteResult& result, std::size_t max_chars = kSummaryPartMaxChars);
// 全パートをつないだ要約
std::string make_summary_text(const SuiteResult& result);

std::string to_json(const SuiteResult& result, bool pretty = true);

}  // namespace mb
