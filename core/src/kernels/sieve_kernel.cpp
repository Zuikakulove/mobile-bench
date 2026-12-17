// 篩 (区間篩) のカーネル (docs/PHASE2_PLAN.md P3.3。0.4.0)。
//
// 1 単位 = [0, limit) の素数を数える 1 回。0.3.x の count_primes_segmented と同じ手順 (平方根以下の素数を素朴な篩で
// 求めてから、32 KiB の区間ごとに合成数を消して数える) で、次の点を変えた。
//   - 標準ライブラリを使わない (平方根は整数の計算、作業領域は呼び出し側が用意した配列)
//   - 区間の初期化は memset ではなく、8 バイトずつ書くスカラーのループ (MB_NO_BUILTIN で memset への置き換えも止める)。
//     最後の区間の端数も 8 バイト単位に切り上げて書く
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

MB_ALWAYS_INLINE MB_NO_BUILTIN uint64_t sieve_body(uint64_t n, uint64_t seg_len, uint64_t* seg_words, uint8_t* small,
                                                   uint32_t* primes, uint32_t* next) {
  if (n <= 2 || seg_len == 0) return 0;  // seg_len == 0 は呼び出し側が除いている (区間の長さが 1 以上であることを明示する)
  // 添字と数は、すべて 64 ビットで持つ (引数も 64 ビットで受け取る)。32 ビットと 64 ビットが混じると、切り詰めや拡張の
  // 命令 (ubfx と lsr、uxtw の付け方、mov w, w の位置) の選び方がコンパイラの版で変わった。素数の表 (primes、next) は
  // 添字ではなくポインタを進めて読み書きする (添字にすると、アドレスの作り方 (lsl と ldr か、ldr の lsl か) が変わった)。
  // どれも 0.4.0 の C2 を関数全体に広げたときの差 (docs/PHASE2_PLAN.md P7)

  // 1) sqrt(limit - 1) 以下の素数を素朴な篩で求める (limit <= 2^31 なので、32 ビットで計算する)
  const uint64_t root = isqrt32(static_cast<uint32_t>(n - 1));
  MB_LOOP_SCALAR
  for (uint64_t i = 0; i <= root; ++i) small[i] = 1;
  uint32_t* pw = primes;
  uint32_t* nw = next;
  MB_LOOP_SCALAR
  for (uint64_t i = 2; i <= root; ++i) {
    if (!small[i]) continue;
    *pw++ = static_cast<uint32_t>(i);
    *nw++ = static_cast<uint32_t>(i * i);
    MB_LOOP_SCALAR
    for (uint64_t j = i * i; j <= root; j += i) small[j] = 0;
  }
  const uint32_t* const primes_end = pw;

  // 2) 区間ごとに合成数を消して数える。区間は 8 バイトずつ初期化し、1 バイトずつ消して数える
  //    (uint8_t による読み書きは、uint64_t で書いた領域にも使える)。
  //    next[] には「今の区間の先頭からのずれ」を入れておき、区間を進めるたびに区間の長さを引く (最初の区間の先頭は 0
  //    なので、i * i がそのままずれになる)。区間の先頭と終わりの位置を持たずに済み、使うレジスタが減る。関数の入口で
  //    退避するレジスタをなくすため (退避の命令の形が OS の ABI で違う。Apple の ABI は対で退避する。
  //    docs/PHASE2_PLAN.md P7 の PR-F)
  uint8_t* seg = reinterpret_cast<uint8_t*>(seg_words);
  uint64_t count = 0;
  // n >= 3 なので、少なくとも 1 区間はある。後ろで判定するループにする (前で判定すると、入口の判定を NDK の clang 18
  // だけが残した。docs/PHASE2_PLAN.md P7 の PR-F)
  uint64_t rest = n;
  MB_LOOP_SCALAR
  do {
    const uint64_t len = rest < seg_len ? rest : seg_len;
    // 8 バイト単位に切り上げて書く (作業領域は (segment_bytes + 7) / 8 語あるので、はみ出さない)。len より後ろの
    // バイトは、消し込みも数え上げもしない
    const uint64_t words = (len + 7) / 8;
    MB_LOOP_SCALAR
    for (uint64_t w = 0; w < words; ++w) seg_words[w] = kOnes;
    uint32_t* np = next;
    MB_LOOP_SCALAR
    for (const uint32_t* pp = primes; pp != primes_end; ++pp, ++np) {
      const uint64_t p = *pp;
      uint64_t off = *np;
      MB_LOOP_SCALAR
      for (; off < len; off += p) seg[off] = 0;
      *np = static_cast<uint32_t>(off - len);
    }
    // 数え上げ。len >= 1 (rest != 0、seg_len != 0) なので、後ろで判定するループにする。前で判定する for にすると、
    // 回数を max(len, 1) にする命令を NDK の clang 18 だけが足した (len >= 1 を見抜くかどうかがコンパイラの版で違う。
    // 0.4.0 の C2 を関数全体に広げたときの差。docs/PHASE2_PLAN.md P7 の PR-F)
    const uint8_t* q = seg;
    uint64_t left = len;
    MB_LOOP_SCALAR
    do {
      count += *q++;
    } while (--left != 0);
    rest -= len;
  } while (rest != 0);
  // 0 と 1 は素数ではない。消し込みは p * p (4 以上) から始まるので、0 と 1 は消されずに 1 のまま数えられている。
  // limit > 2 なので、どちらも [0, limit) に入る。区間の中で消すと、分岐の並べ方がコンパイラの版で変わった
  // (0.4.0 の C2。docs/PHASE2_PLAN.md P7) ので、最後に 2 を引く
  return count - 2;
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

MB_KERNEL_FN MB_NO_BUILTIN uint64_t sieve_segmented(uint64_t limit, uint64_t segment_bytes, uint64_t* seg_words,
                                                    uint8_t* small, uint32_t* primes, uint32_t* next) {
  return sieve_body(limit, segment_bytes, seg_words, small, primes, next);
}

// 変種 (診断モード)。テンプレートにすると、明示的な実体化に aligned の属性が付かなかった (手元の clang 18.1.3 で
// 確かめた) ので、4 つの関数をマクロで作る
#define MB_SIEVE_SHIFTED(PAD)                                                                                     \
  MB_KERNEL_FN MB_NO_BUILTIN uint64_t sieve_segmented_shift##PAD(uint64_t limit, uint64_t segment_bytes,          \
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
