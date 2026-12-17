// 篩 (区間篩) のカーネル (docs/PHASE2_PLAN.md P3.3。0.4.0)。
//
// 1 単位 = [0, limit) の素数を数える 1 回。0.3.x の count_primes_segmented と同じ手順 (平方根以下の素数を素朴な篩で
// 求めてから、32 KiB の区間ごとに合成数を消して数える) で、次の点を変えた。
//   - 標準ライブラリを使わない (平方根は整数の計算、作業領域は呼び出し側が用意した配列)
//   - 区間の初期化は memset ではなく、8 バイトずつ書くスカラーのループ (MB_NO_BUILTIN で memset への置き換えも止める)
//   - すべてのループで、自動ベクトル化、インターリーブ、展開を止める (0.3.x の NDK のビルドは数え上げをベクトル化していた)
// 診断モードの変種 (sieve_segmented_shift0〜48) は、同じ本体 (sieve_body) を使い、先頭に nop を置くだけにする。
#include "kernels.h"

#include "kernel_attrs.h"

namespace mb::kernels {

namespace {

// 区間の初期値 (各バイトが 1 = 素数の候補)
constexpr uint64_t kOnes = 0x0101010101010101ull;

MB_ALWAYS_INLINE uint32_t isqrt32(uint32_t v) {
  uint32_t r = 0;
  MB_LOOP_SCALAR
  for (uint32_t bit = 1u << 15; bit != 0; bit >>= 1) {
    const uint32_t t = r | bit;  // t <= 0xffff なので t * t は 32 ビットに収まる
    if (t * t <= v) r = t;
  }
  return r;
}

MB_ALWAYS_INLINE MB_NO_BUILTIN uint64_t sieve_body(uint32_t limit, uint32_t segment_bytes, uint64_t* seg_words,
                                                   uint8_t* small, uint32_t* primes, uint32_t* next) {
  if (limit <= 2) return 0;

  // 1) sqrt(limit - 1) 以下の素数を素朴な篩で求める
  const uint32_t root = isqrt32(limit - 1);
  MB_LOOP_SCALAR
  for (uint32_t i = 0; i <= root; ++i) small[i] = 1;
  uint32_t prime_count = 0;
  MB_LOOP_SCALAR
  for (uint32_t i = 2; i <= root; ++i) {
    if (!small[i]) continue;
    primes[prime_count] = i;
    next[prime_count] = i * i;
    ++prime_count;
    MB_LOOP_SCALAR
    for (uint32_t j = i * i; j <= root; j += i) small[j] = 0;
  }

  // 2) 区間ごとに合成数を消して数える。区間は 8 バイトずつ初期化し、1 バイトずつ消して数える
  //    (uint8_t による読み書きは、uint64_t で書いた領域にも使える)
  uint8_t* seg = reinterpret_cast<uint8_t*>(seg_words);
  uint64_t count = 0;
  MB_LOOP_SCALAR
  for (uint64_t low = 0; low < limit; low += segment_bytes) {
    const uint64_t high = (low + segment_bytes < limit) ? low + segment_bytes : limit;
    const uint32_t len = static_cast<uint32_t>(high - low);
    const uint32_t words = len / 8;
    MB_LOOP_SCALAR
    for (uint32_t w = 0; w < words; ++w) seg_words[w] = kOnes;
    MB_LOOP_SCALAR
    for (uint32_t j = words * 8; j < len; ++j) seg[j] = 1;  // 端数 (最後の区間だけ)
    MB_LOOP_SCALAR
    for (uint32_t i = 0; i < prime_count; ++i) {
      const uint32_t p = primes[i];
      uint64_t m = next[i];
      MB_LOOP_SCALAR
      for (; m < high; m += p) seg[m - low] = 0;
      next[i] = static_cast<uint32_t>(m);
    }
    // 0 と 1 は素数ではない (区間が小さい場合 1 は 2 番目の区間に入る)。ループにすると、回数の求め方がコンパイラの版で
    // 変わった (0.4.0 の C2。Apple clang 21 は回数を先に求め、NDK の clang 18 は毎回比べた) ので、分岐で書く
    if (low == 0) {
      seg[0] = 0;
      if (high > 1) seg[1] = 0;
    } else if (low == 1) {
      seg[0] = 0;
    }
    uint32_t c = 0;
    MB_LOOP_SCALAR
    for (uint32_t j = 0; j < len; ++j) c += seg[j];
    count += c;
  }
  return count;
}

// 関数の先頭 (4096 バイト境界) の直後に置く nop。AArch64 の nop は 4 バイトなので、PadBytes / 4 個
template <int PadBytes>
MB_ALWAYS_INLINE void pad_nops() {
  static_assert(PadBytes == 0 || PadBytes == 16 || PadBytes == 32 || PadBytes == 48, "PadBytes is 0, 16, 32 or 48");
#if defined(__GNUC__) || defined(__clang__)
  if constexpr (PadBytes == 16) {
    asm volatile("nop\n\tnop\n\tnop\n\tnop");
  } else if constexpr (PadBytes == 32) {
    asm volatile("nop\n\tnop\n\tnop\n\tnop\n\tnop\n\tnop\n\tnop\n\tnop");
  } else if constexpr (PadBytes == 48) {
    asm volatile("nop\n\tnop\n\tnop\n\tnop\n\tnop\n\tnop\n\tnop\n\tnop\n\tnop\n\tnop\n\tnop\n\tnop");
  }
#endif
}

}  // namespace

uint32_t sieve_root(uint32_t limit) { return limit <= 2 ? 0 : isqrt32(limit - 1); }

MB_KERNEL_FN MB_NO_BUILTIN uint64_t sieve_segmented(uint32_t limit, uint32_t segment_bytes, uint64_t* seg_words,
                                                    uint8_t* small, uint32_t* primes, uint32_t* next) {
  return sieve_body(limit, segment_bytes, seg_words, small, primes, next);
}

// 変種 (診断モード)。テンプレートにすると、明示的な実体化に aligned の属性が付かなかった (手元の clang 18.1.3 で
// 確かめた) ので、4 つの関数をマクロで作る
#define MB_SIEVE_SHIFTED(PAD)                                                                                     \
  MB_KERNEL_FN MB_NO_BUILTIN uint64_t sieve_segmented_shift##PAD(uint32_t limit, uint32_t segment_bytes,          \
                                                                 uint64_t* seg_words, uint8_t* small,             \
                                                                 uint32_t* primes, uint32_t* next) {              \
    pad_nops<PAD>();                                                                                              \
    return sieve_body(limit, segment_bytes, seg_words, small, primes, next);                                      \
  }
MB_SIEVE_SHIFTED(0)
MB_SIEVE_SHIFTED(16)
MB_SIEVE_SHIFTED(32)
MB_SIEVE_SHIFTED(48)
#undef MB_SIEVE_SHIFTED

}  // namespace mb::kernels
