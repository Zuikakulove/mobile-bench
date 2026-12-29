// 実効クロックの推定。
//
// 1 サイクルで完了する整数加算を、前の結果に依存させて (並列実行できないように)
// 連続実行し、その時間から「今このスレッドが動いているコアの実効クロック」を求める。
// sysfs などの OS 依存の情報や権限が不要なため、Android / iOS で同じ方法で使える。
// 対応していないアーキテクチャでは 0 を返す。
#pragma once

#include <chrono>
#include <cstdint>
#include <vector>

namespace mb::detail {

double estimate_clock_ghz();

// 指定時間だけ CPU を 100% 使う (DVFS でクロックを上げる / 事前負荷用)
void busy_spin_ms(int ms);

// busy_spin_ms と同じ負荷を、steady_clock の時刻 deadline まで (その時刻を過ぎていれば負荷なしで) かける。
// 複数のワーカーが同じ時刻まで負荷をかけるのに使う (診断のクロックの比較。docs/PHASE1_PLAN.md P3.13 (1))
void busy_spin_until(std::chrono::steady_clock::time_point deadline);

// 負荷中に挟む短い版 (2 万加算 x 3 回の最大値、4GHz で計約 15µs)
double quick_clock_ghz();

// ワーカーごとの推定値 (0 = 推定できなかった) を 1 つの値にまとめる。正の値だけを使い、正の値がなければ 0
struct WorkerClock {
  double max_ghz = 0.0;   // 最大。状態の判定に使う (docs/DESIGN.md §5.5 の候補 (a)。v0.4.0〜)
  double mean_ghz = 0.0;  // 平均。記録だけ (v0.3.x までの判定の値)
};
WorkerClock summarize_worker_clock(const std::vector<double>& ghz);

}  // namespace mb::detail
