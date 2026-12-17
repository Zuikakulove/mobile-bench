// CPU テストの定数と、準備・検証用の関数。固定時間方式の単位 (TimedKernel) は timed_kernels.h にある。
//
// 0.4.0 から、スコア対象と診断で計測するカーネルは core/src/kernels/ (標準ライブラリに依存しない関数) にある
// (docs/PHASE2_PLAN.md P3.2)。ここに残すのは、入力の生成、正解の計算、ユニットテストで比べる素朴な実装である。
#pragma once

#include <cstdint>
#include <vector>

#include "../kernels/kernels.h"

namespace mb::detail {

// ---- 整数: エラトステネスの篩 (区間篩) ---------------------------------------
//
// 区間 (segment) を L1 キャッシュに収まる 32KiB に固定し、メモリ帯域ではなく
// 整数演算・分岐・L1 アクセス性能を測る (メモリ帯域は Phase 2 で別テスト)。

inline constexpr std::uint32_t kSieveLimit = 40'000'000;       // [0, limit) の素数を数える
inline constexpr std::uint64_t kSievePrimeCount = 2'433'654;   // pi(40,000,000)
inline constexpr std::uint32_t kSieveSegmentBytes = 32 * 1024;

// kernels::sieve_segmented の作業領域 (計測の外で確保する)
struct SieveScratch {
  std::vector<std::uint64_t> segment;  // (segment_bytes + 7) / 8 個
  std::vector<std::uint8_t> small;     // sieve_root(limit) + 1 バイト
  std::vector<std::uint32_t> primes;   // sieve_root(limit) + 1 個
  std::vector<std::uint32_t> next;     // sieve_root(limit) + 1 個
};

// 作業領域を limit と segment_bytes に合わせて確保する。条件 (limit <= 2^31、segment_bytes > 0) を満たさなければ
// std::invalid_argument を投げる
void prepare_sieve_scratch(std::uint32_t limit, std::uint32_t segment_bytes, SieveScratch& s);
// [0, limit) の素数の個数を、カーネル (kernels::sieve_segmented) で数える。作業領域の確保を含むので、計測には使わない
// (ユニットテスト用)
std::uint64_t count_primes_segmented(std::uint32_t limit, std::uint32_t segment_bytes, SieveScratch& s);
// 検証用の素朴な篩
std::uint64_t count_primes_simple(std::uint32_t limit);

// ---- 浮動小数点: 行列積 (double, ブロック化) -----------------------------------
//
// 行列要素は小さな整数値を double で表したもの。積和が全て 2^53 未満の整数に
// 収まるため、FMA の有無やベクトル化の違いに関係なく結果がビット単位で一致し、
// Android / iOS で同一のチェックサムになる。演算自体は通常の倍精度 FP 演算。

inline constexpr int kMatmulSize = 576;  // N x N (ブロックサイズの倍数)
inline constexpr int kMatmulBlock = 64;

// 照合の重み付き総和 sum_ij w_i * C_ij * v_j の重み。定義は kernels.h の 1 か所だけにする
// (matmul_checksum、matmul_expected_checksum と kernels::matmul_checksum_rows が同じものを使う)
using kernels::col_weight;
using kernels::row_weight;

// C = A * B (C は事前にゼロであること)。0.3.x のスコア対象のカーネル。0.4.0 からは、ユニットテストで
// kernels::matmul_piece と比べるためだけに使う
void matmul_blocked(const double* a, const double* b, double* c, int n, int block);
// 重み付き総和 sum_ij w_i * C_ij * v_j を整数として返す
std::uint64_t matmul_checksum(const double* c, int n);
// A, B の内容から重み付き総和の正解を O(n^2) で求める
std::uint64_t matmul_expected_checksum(const double* a, const double* b, int n);
void matmul_fill_inputs(double* a, double* b, int n);

}  // namespace mb::detail
