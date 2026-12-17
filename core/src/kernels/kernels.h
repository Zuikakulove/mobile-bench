// スコア対象と診断のカーネルの関数 (docs/PHASE2_PLAN.md P3.2。0.4.0)。
//
// - 標準ライブラリに依存しない (std::vector、std::min、std::sqrt、例外、memset、memcpy を使わない)。
//   受け取るのは生のポインタと整数だけ。作業領域の確保、入力の生成、引数の検査は、呼び出し側 (timed_kernels.cpp) が
//   計測の外で行う。
// - 最内ループを含む関数は、4096 バイト境界に置き、展開させない (kernel_attrs.h の MB_KERNEL_FN)。
// - スカラーのループ (篩、行列積の照合) は、自動ベクトル化などを止める。行列積の最内ループとゼロ埋めは NEON の組み込み関数で
//   書く (§4-Q2)。x86_64 は同じ結果のスカラー版 (比較の対象外)。
// - 関数の名前は、CI の検査 (.github/scripts/kernel_layout.py、compare_kernels.py) の一覧と合わせる。
#pragma once

#include <stdint.h>

namespace mb::kernels {

// ---- 篩 (区間篩) ----------------------------------------------------------------

// isqrt(limit - 1) (limit > 2)。作業領域の大きさを決めるため、呼び出し側も使う
uint32_t sieve_root(uint32_t limit);

// [0, limit) の素数の個数を区間篩で数える。1 回が、そのまま 1 単位 (平方根以下の素数を求める部分も含む)。
// 条件 (呼び出し側が確かめる): limit <= 2^31、0 < segment_bytes < 2^32。引数は 64 ビットで受け取る (関数の中で
// 32 ビットから広げる命令を置かないため。docs/PHASE2_PLAN.md P7 の PR-F)。
// 作業領域: seg_words は (segment_bytes + 7) / 8 個、small は sieve_root(limit) + 1 バイト、
//           primes と next は sieve_root(limit) + 1 個 (limit <= 2 のときは使わない)
uint64_t sieve_segmented(uint64_t limit, uint64_t segment_bytes, uint64_t* seg_words, uint8_t* small, uint32_t* primes,
                         uint32_t* next);

// 診断モードの変種 (docs/DESIGN.md §6 V24。P3.5)。sieve_segmented と同じ本体で、関数の先頭 (4096 バイト境界) の直後に
// nop を 0、16、32、48 バイトぶん置き、最内ループの位置だけをずらす。スコア対象には使わない
uint64_t sieve_segmented_shift0(uint64_t limit, uint64_t segment_bytes, uint64_t* seg_words, uint8_t* small,
                                uint32_t* primes, uint32_t* next);
uint64_t sieve_segmented_shift16(uint64_t limit, uint64_t segment_bytes, uint64_t* seg_words, uint8_t* small,
                                 uint32_t* primes, uint32_t* next);
uint64_t sieve_segmented_shift32(uint64_t limit, uint64_t segment_bytes, uint64_t* seg_words, uint8_t* small,
                                 uint32_t* primes, uint32_t* next);
uint64_t sieve_segmented_shift48(uint64_t limit, uint64_t segment_bytes, uint64_t* seg_words, uint8_t* small,
                                 uint32_t* primes, uint32_t* next);

using SieveFn = uint64_t (*)(uint64_t, uint64_t, uint64_t*, uint8_t*, uint32_t*, uint32_t*);

// ---- 行列積 (double) --------------------------------------------------------------

// 照合の重み付き総和 sum_ij w_i * C_ij * v_j の重み (w_i = row_weight(i)、v_j = col_weight(j))。
// 定義はここの 1 か所だけにする (cpu_kernels.h が使う)
inline int row_weight(int i) { return (i % 7) + 1; }
inline int col_weight(int j) { return (j % 5) + 1; }

// c[0, count) を 0.0 にする。count は 4 の倍数であること (行列積のゼロ埋め。memset の代わり)
void matmul_zero(double* c, int64_t count);

// C の行 [ii, ii + block) に、A の列 [kk, kk + block) と B の行 [kk, kk + block) の積を足し込む (行列積の 1 片)。
// ループの順は ii、kk の内側で jj、i、k、j (0.3.x の matmul_blocked と同じ)。
// 条件: n は block の倍数、block は 4 の倍数、ii + block <= n、kk + block <= n
void matmul_piece(const double* a, const double* b, double* c, int n, int block, int ii, int kk);

// 重み付き総和 sum_ij w_i * C_ij * v_j を、行 [i0, i1) だけについて整数で求める。
// row_w[i] = row_weight(i)、col_w[j] = col_weight(j) の表 (n 個ずつ) を、呼び出し側が計測の外で準備する
// (fill_matmul_weights)。行の範囲を重ならないように分けて足すと (符号なし 64 ビットの加算)、行列全体の値
// (matmul_checksum) と一致する
uint64_t matmul_checksum_rows(const double* c, int n, int i0, int i1, const double* row_w, const double* col_w);

// matmul_checksum_rows の重みの表を作る (計測の外。row_w と col_w は n 個ずつ)
inline void fill_matmul_weights(double* row_w, double* col_w, int n) {
  for (int i = 0; i < n; ++i) {
    row_w[i] = row_weight(i);
    col_w[i] = col_weight(i);
  }
}

}  // namespace mb::kernels
