// コンパイラの間の速度比を測る、CI 用の小さな計測 (docs/DESIGN.md §4-Q2 の検証 3、§6 C3。docs/PHASE2_PLAN.md P3.6 の 3)。
//
// アプリには入らない。カーネルのソース (core/src/kernels/ と、それを呼ぶ core/src/tests/ の cpu_sieve.cpp、cpu_matmul.cpp、
// timed_kernels.cpp) を
// 比べたいコンパイラでコンパイルし、この計測の部分と一緒にリンクした実行ファイルを、コンパイラごとに 1 つ作る。
// CI (.github/workflows/kernel-compare.yml) が、2 つの実行ファイルを交互に起動し、
// .github/scripts/run_kernel_ratio.py が 1 単位あたりの時間の中央値の比を出す。
//
// 1 回の起動で、篩 (上限 100 万。スコア対象の単位) と行列積の片 (n=576 の 81 等分。スコア対象の単位) を、
// 1 スレッドで順に測る。どちらも、アプリと同じ形 (ウォームアップ 200 ms のあと、200 ms の窓を 5 つ止めずに続ける。
// 締切を過ぎたら実行中の単位を完了し、窓ごとに 実時間 ÷ 単位数 を求める) にし、5 つの窓の中央値と最小値を出す
// (最小値は 0.4.0 で足した。共有のランナーでは、ほかの処理との重なりは時間を延ばす向きにしか働かないため。
// docs/PHASE2_PLAN.md P7 の PR-F)。スレッドはコアに固定しない。照合が合わなければ、終了コード 1 で終わる。
//
// 出力 (1 行): sieve_ns=<篩の 1 単位あたりの ns (窓の中央値)> matmul_ns=<行列積の片 (同)>
//              sieve_min_ns=<篩 (窓の最小値)> matmul_min_ns=<行列積の片 (同)> ok=1
// 引数: [--window-ms N] [--windows N] [--warmup-ms N] (既定 200、5、200)
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>

#include "tests/timed_kernels.h"

namespace {

using Clock = std::chrono::steady_clock;

struct Options {
  int window_ms = 200;
  int windows = 5;
  int warmup_ms = 200;
};

struct Measured {
  double median_ns = -1.0;  // 窓の中央値。照合が合わなければ負の値
  double min_ns = -1.0;     // 窓の最小値
};

// 窓ごとの 1 単位あたりの時間 (ns) の中央値と最小値
Measured measure(mb::detail::TimedKernel& k, const Options& opt) {
  constexpr int kMaxWindows = 64;
  double per_unit[kMaxWindows];
  const int windows = std::min(opt.windows, kMaxWindows);
  k.prepare(1);
  k.begin(0);
  auto start = Clock::now();
  // ウォームアップと本計測の窓を止めずに続ける (窓の境目で時計を読むだけ)
  auto deadline = start + std::chrono::milliseconds(opt.warmup_ms);
  while (Clock::now() < deadline) k.run_unit(0);
  start = Clock::now();
  for (int w = 0; w < windows; ++w) {
    deadline = start + std::chrono::milliseconds(opt.window_ms);
    long units = 0;
    Clock::time_point now;
    do {
      k.run_unit(0);
      ++units;
      now = Clock::now();
    } while (now < deadline);
    per_unit[w] = std::chrono::duration<double, std::nano>(now - start).count() / static_cast<double>(units);
    start = now;
  }
  k.finish(0);
  const bool ok = k.checksum_ok(0);
  k.release();
  std::sort(per_unit, per_unit + windows);
  const double median = (windows % 2) ? per_unit[windows / 2] : 0.5 * (per_unit[windows / 2 - 1] + per_unit[windows / 2]);
  Measured m;
  if (ok) {
    m.median_ns = median;
    m.min_ns = per_unit[0];
  }
  return m;
}

int parse_int(const char* s) { return static_cast<int>(std::strtol(s, nullptr, 10)); }

}  // namespace

int main(int argc, char** argv) {
  Options opt;
  for (int i = 1; i < argc; ++i) {
    if (std::strcmp(argv[i], "--window-ms") == 0 && i + 1 < argc) {
      opt.window_ms = parse_int(argv[++i]);
    } else if (std::strcmp(argv[i], "--windows") == 0 && i + 1 < argc) {
      opt.windows = parse_int(argv[++i]);
    } else if (std::strcmp(argv[i], "--warmup-ms") == 0 && i + 1 < argc) {
      opt.warmup_ms = parse_int(argv[++i]);
    } else {
      std::fprintf(stderr, "usage: %s [--window-ms N] [--windows N] [--warmup-ms N]\n", argv[0]);
      return 2;
    }
  }
  if (opt.window_ms <= 0 || opt.windows <= 0 || opt.warmup_ms < 0) {
    std::fprintf(stderr, "invalid options\n");
    return 2;
  }
  auto sieve = std::make_unique<mb::detail::SieveTimedKernel>();
  auto matmul = std::make_unique<mb::detail::MatmulPieceKernel>();
  const Measured s = measure(*sieve, opt);
  const Measured m = measure(*matmul, opt);
  const bool ok = s.median_ns > 0 && m.median_ns > 0;
  std::printf("sieve_ns=%.1f matmul_ns=%.1f sieve_min_ns=%.1f matmul_min_ns=%.1f ok=%d\n", s.median_ns, m.median_ns,
              s.min_ns, m.min_ns, ok ? 1 : 0);
  return ok ? 0 : 1;
}
