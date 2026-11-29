// 各テストの基準値 (基準機のピーク段階の「1 単位あたりの時間」、ナノ秒) を一元管理するヘッダ。
//
// スコア = 基準値 / 計測した 1 単位あたりの時間 (本計測の 5 窓の中央値) * 1000 (docs/DESIGN.md D1)。
// つまり「基準機」で計測するとスコアが約 1000 になる。
//
// 【暫定値。基準機の実測値ではない】(docs/PHASE1_PLAN.md J11、P3.19)
// 開発用の Linux コンテナで 0.3.0 の CLI (./build/mobilebench_cli --quiet) を 3 回実行し、テストごとに
// ピーク段階の median_ns_per_unit の中央値を取って、有効数字 2 桁に丸めたもの。
// 環境: x86_64、論理 4 コア、GCC 13.3.0、-O2 -ffp-contract=on、2026-11-29。共有の環境なので、値は実行のたびに揺れる。
// 3 回の値 (ns): 篩 1T 835,701 / 830,332 / 843,667、行列積 1T 973,391 / 968,535 / 983,216、
// 篩 MT 209,377 / 208,664 / 204,668、行列積 MT 241,741 / 243,783 / 245,280
// 基準機 (Nothing Phone (1)) の実測値に差し替えるのはフェーズ 3 である (D2)。差し替えたら version.h を上げること。
//
// peak / sustained の両段階で同じ基準値を使う (持続率 = sustained / peak を意味のある値にするため)。
#pragma once

#include <cstdint>

namespace mb::reference {

// CPU シングルスレッド (1 単位: 篩は上限 100 万の 1 回、行列積は n=576 の 1/81 の 1 片)
inline constexpr std::int64_t kCpuSingleSieveNsPerUnit = 840'000;   // 整数: エラトステネスの篩
inline constexpr std::int64_t kCpuSingleMatmulNsPerUnit = 970'000;  // 浮動小数点: 行列積

// CPU マルチスレッド (論理コア数ぶんのワーカーの合計のスループットから求めた、1 単位あたりの時間)
inline constexpr std::int64_t kCpuMultiSieveNsPerUnit = 210'000;
inline constexpr std::int64_t kCpuMultiMatmulNsPerUnit = 240'000;

// フェーズ 4 以降で追加予定:
//   kMemSingleCopyNsPerUnit, kGpuFillNsPerUnit, ...

}  // namespace mb::reference
