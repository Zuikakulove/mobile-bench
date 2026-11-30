// ベンチマークテストのインターフェース (固定時間方式。docs/DESIGN.md D3、§5.1。docs/PHASE1_PLAN.md P3.7)。
//
// 新しいテスト (メモリ帯域など) はこのクラスを実装し、src/registry.cpp に登録するだけで
// Runner・スコア計算・JSON 出力に乗る。
//
// 1 回の計測 (試行) は、ウォームアップの窓と本計測の窓を止めずに続けて実行する (run_windows)。
// 窓ごとに「1 単位あたりの時間」(ns_per_unit) を返し、Runner が本計測の窓の中央値からスコアを出す。
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "mobilebench/telemetry.h"

namespace mb {

struct TestInfo {
  std::string id;        // 例: "cpu.single.sieve"。JSON のキー。変更禁止
  std::string name;      // 表示名
  std::string category;  // "cpu_single" / "cpu_multi" (将来 "memory", "gpu" ...)
  std::int64_t reference_ns_per_unit = 0;  // 基準機 (ピーク段階) の 1 単位あたりの時間 (reference_times.h)
  int window_ms = 0;                       // 窓の長さ (テストの定義の一部。docs/DESIGN.md §4-Q5 の規則 6)
};

// テスト実行時にプラットフォーム層から与えられる情報。
struct TestContext {
  int threads = 1;          // マルチスレッドテストが使うワーカー数 (論理コア数)
  std::string scratch_dir;  // 一時ファイル用ディレクトリ (ストレージテスト用)
};

// 窓 1 つぶんの、全ワーカーの集計 (docs/PHASE1_PLAN.md P3.2 の 5・6)
struct WindowOutput {
  std::int64_t units = 0;        // 完了した単位数 (全ワーカーの合計)
  double units_per_sec = 0.0;    // ワーカーごとの (完了数 ÷ 実時間) の合計
  std::int64_t ns_per_unit = 0;  // round(1e9 ÷ units_per_sec)。0 = 単位が 1 つも終わらなかった
};

// run_windows の結果
struct WindowedRun {
  std::vector<WindowOutput> windows;  // ウォームアップの窓 + 本計測の窓 (この順)
  bool checksum_ok = false;           // 全ワーカーの照合が通ったか (計測の外で完了させた分を含む)
};

class BenchmarkTest {
 public:
  virtual ~BenchmarkTest() = default;

  virtual TestInfo info() const = 0;

  // 実際に使用するスレッド数 (JSON に記録する)
  virtual int threads_used() const { return 1; }

  // 計測対象外の準備 (バッファ確保、入力データ生成、スレッド起動など)
  virtual void setup(const TestContext& /*ctx*/) {}

  // 計測区間。warmup_windows + measured_windows 個の窓 (1 つの長さは window_ns) を、止めずに続けて実行する。
  // 照合はテストの中で行い、全部合ったかを checksum_ok で返す。
  // 照合は、最適化による処理の削除やプラットフォーム間の計算結果の食い違いを検出する
  virtual WindowedRun run_windows(std::int64_t window_ns, int warmup_windows, int measured_windows) = 0;

  // 照合 1 回ぶんの正しい値 (記録用)。setup() の後に呼ばれる (入力データから求めてよい)
  virtual std::uint64_t expected_checksum() const = 0;
  // 直近の run_windows で最後に照合した値。食い違いがあったら、最初に食い違った値 (記録用)
  virtual std::uint64_t observed_checksum() const { return 0; }

  // 計測区間 (6 つの窓) の直前・直後に呼ばれる (計測時間に含まれない)。クロック推定などに使う
  virtual void before_run() {}
  virtual void after_run() {}

  // 直近の run_windows の内訳 (after_run() の後に呼ばれる)
  virtual RunTelemetry take_telemetry() { return {}; }

  // 計測対象外の後始末
  virtual void teardown() {}
};

using TestPtr = std::unique_ptr<BenchmarkTest>;

}  // namespace mb
