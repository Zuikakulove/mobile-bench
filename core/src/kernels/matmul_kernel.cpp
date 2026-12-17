// 行列積のカーネル (docs/PHASE2_PLAN.md P3.4。0.4.0)。
//
// 単位の定義 (n=576 の 81 片、行ブロックごとのゼロ埋めと照合。docs/PHASE1_PLAN.md J4) は変えない。
//   - 最内ループ (j) は NEON の組み込み関数で書く。1 反復で B の行から 2 本、C の行から 2 本の float64x2_t を読み、
//     積和 (vfmaq_f64) を 2 回、C に 2 本を書く (double 4 個)。0.3.x の NDK のビルドの形 (ldp q、ldp q、fmla v.2d × 2、
//     stp q) と同じで、展開は手で固定する (§4-Q2 の C 案)。積和は、入力がすべて整数なので、融合の有無で結果は変わらない
//   - A の要素を複製したベクトルは、空の asm を通してコンパイラから中身を隠す。こうしないと、積和が「要素の指定」の形
//     (fmla v.2d, v.2d, v.d[0]) になるかどうかがコンパイラの判断で変わる (0.3.0 の C2 で iOS がその形だった)
//   - 行ブロックのゼロ埋めは memset ではなく、NEON のゼロの書き込み (matmul_zero)
//   - 照合の和 (matmul_checksum_rows) は、スカラーのループにして自動ベクトル化などを止める。重みは呼び出し側が準備した
//     表 (double) から読む (重みをループの中で i % 7 + 1、j % 5 + 1 と求めると、剰余の求め方と整数から double への変換の
//     命令が、コンパイラの版で変わった。0.4.0 の C2)
// x86_64 (開発環境) は、同じ結果のスカラー版 (比較の対象外)。
#include "kernels.h"

#include "kernel_attrs.h"

#if MB_KERNEL_NEON
#include <arm_neon.h>
#endif

namespace mb::kernels {

MB_KERNEL_FN MB_NO_BUILTIN void matmul_zero(double* c, int64_t count) {
#if MB_KERNEL_NEON
  const float64x2_t zero = vdupq_n_f64(0.0);
  MB_LOOP_FIXED
  for (int64_t i = 0; i < count; i += 4) {
    vst1q_f64(c + i, zero);
    vst1q_f64(c + i + 2, zero);
  }
#else
  MB_LOOP_SCALAR
  for (int64_t i = 0; i < count; ++i) c[i] = 0.0;
#endif
}

MB_KERNEL_FN MB_NO_BUILTIN void matmul_piece(const double* a, const double* b, double* c, int n, int block, int ii,
                                             int kk) {
  const int i_end = ii + block;
  const int k_end = kk + block;
  MB_LOOP_SCALAR
  for (int jj = 0; jj < n; jj += block) {
    const int j_end = jj + block;
    MB_LOOP_SCALAR
    for (int i = ii; i < i_end; ++i) {
      double* c_row = c + static_cast<int64_t>(i) * n;
      const double* a_row = a + static_cast<int64_t>(i) * n;
      MB_LOOP_SCALAR
      for (int k = kk; k < k_end; ++k) {
        const double* b_row = b + static_cast<int64_t>(k) * n;
#if MB_KERNEL_NEON
        float64x2_t aik = vdupq_n_f64(a_row[k]);
        asm("" : "+w"(aik));  // 複製したベクトルの中身を隠す (上の説明)
        MB_LOOP_FIXED
        for (int j = jj; j < j_end; j += 4) {
          float64x2_t c0 = vld1q_f64(c_row + j);
          float64x2_t c1 = vld1q_f64(c_row + j + 2);
          const float64x2_t b0 = vld1q_f64(b_row + j);
          const float64x2_t b1 = vld1q_f64(b_row + j + 2);
          c0 = vfmaq_f64(c0, b0, aik);
          c1 = vfmaq_f64(c1, b1, aik);
          vst1q_f64(c_row + j, c0);
          vst1q_f64(c_row + j + 2, c1);
        }
#else
        const double aik = a_row[k];
        MB_LOOP_SCALAR
        for (int j = jj; j < j_end; ++j) c_row[j] += aik * b_row[j];
#endif
      }
    }
  }
}

MB_KERNEL_FN uint64_t matmul_checksum_rows(const double* c, int n, int i0, int i1, const double* row_w,
                                           const double* col_w) {
  double sum = 0.0;
  MB_LOOP_SCALAR
  for (int i = i0; i < i1; ++i) {
    double row = 0.0;
    const double* c_row = c + static_cast<int64_t>(i) * n;
    MB_LOOP_SCALAR
    for (int j = 0; j < n; ++j) row += c_row[j] * col_w[j];
    sum += row * row_w[i];
  }
  // 行ごとの和も、行の範囲の和も 2^53 未満の整数なので double でも厳密
  return static_cast<uint64_t>(static_cast<int64_t>(sum));
}

}  // namespace mb::kernels
