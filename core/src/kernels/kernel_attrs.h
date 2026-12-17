// カーネルの関数とループに付ける属性とプラグマ (docs/DESIGN.md §4-Q2、docs/PHASE2_PLAN.md P3.2・P3.3・P3.5)。
//
// 生成コードを両 OS で同じにするための指定は、コンパイルフラグではなくソースの中に書く (§4-Q2 の規則)。
// このヘッダは標準ライブラリに依存しない。
//
//   MB_KERNEL_FN    カーネルの関数 (最内ループを含む関数) を 4096 バイト境界に置き、呼び出し元に展開させない (L11)。
//                   関数の先頭が揃うので、関数の中のループの位置 (4096 で割った余り) も、ビルドに関係なく同じになる
//   MB_NO_BUILTIN   ループを memset / memcpy などのライブラリの呼び出しに置き換えさせない (clang の no_builtin)
//   MB_LOOP_SCALAR  スカラーで測るループ: 自動ベクトル化、インターリーブ、展開をさせない
//   MB_LOOP_FIXED   NEON の組み込み関数で書いたループ: 書いたとおりの 1 反復のまま (インターリーブ、展開をさせない)
//   MB_ALWAYS_INLINE  変種 (篩の位置をずらしたもの) と正式な関数で、同じ本体を使うための指定
//
// clang (NDK の clang、Apple clang、開発環境の clang) と GCC (開発環境) で書き分ける。GCC は比較の対象外 (x86_64) なので、
// 位置の固定と展開の禁止だけを入れ、ループの指定は入れない (警告を出さないため。P3.3)。
#pragma once

#if defined(__clang__)
#define MB_KERNEL_FN __attribute__((aligned(4096), noinline))
#define MB_NO_BUILTIN __attribute__((no_builtin))
#define MB_ALWAYS_INLINE inline __attribute__((always_inline))
#define MB_LOOP_SCALAR _Pragma("clang loop vectorize(disable) interleave(disable) unroll(disable)")
#define MB_LOOP_FIXED _Pragma("clang loop vectorize(disable) interleave(disable) unroll(disable)")
#elif defined(__GNUC__)
#define MB_KERNEL_FN __attribute__((aligned(4096), noinline))
#define MB_NO_BUILTIN
#define MB_ALWAYS_INLINE inline __attribute__((always_inline))
#define MB_LOOP_SCALAR
#define MB_LOOP_FIXED
#else
#define MB_KERNEL_FN
#define MB_NO_BUILTIN
#define MB_ALWAYS_INLINE inline
#define MB_LOOP_SCALAR
#define MB_LOOP_FIXED
#endif

// NEON の組み込み関数で書く (AArch64 だけ)。それ以外 (x86_64 の開発環境) は、同じ結果のスカラー版にする
#if defined(__aarch64__) && (defined(__clang__) || defined(__GNUC__))
#define MB_KERNEL_NEON 1
#else
#define MB_KERNEL_NEON 0
#endif
