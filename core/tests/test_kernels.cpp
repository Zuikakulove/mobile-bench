#include <vector>

#include "mini_test.h"
#include "tests/cpu_kernels.h"
#include "tests/timed_kernels.h"

using namespace mb::detail;
namespace kernels = mb::kernels;

TEST(sieve_segmented_matches_simple) {
  SieveScratch s;
  for (std::uint32_t seg : {1u, 2u, 7u, 64u, 1000u, kSieveSegmentBytes}) {
    for (std::uint32_t n = 0; n <= 3000; n += (n < 50 ? 1 : 37)) {
      EXPECT_EQ(count_primes_segmented(n, seg, s), count_primes_simple(n));
    }
  }
}

TEST(sieve_known_prime_counts) {
  SieveScratch s;
  EXPECT_EQ(count_primes_segmented(10, kSieveSegmentBytes, s), 4u);
  EXPECT_EQ(count_primes_segmented(100, kSieveSegmentBytes, s), 25u);
  EXPECT_EQ(count_primes_segmented(1'000'000, kSieveSegmentBytes, s), 78'498u);
  EXPECT_EQ(count_primes_segmented(kSieveLimit, kSieveSegmentBytes, s), kSievePrimeCount);
  EXPECT_EQ(count_primes_simple(kSieveLimit), kSievePrimeCount);
}

// ---- 0.4.0 のカーネル (core/src/kernels/。docs/PHASE2_PLAN.md P4.2 の 5) ---------------------------------

TEST(sieve_kernel_variants_match_official) {
  // 診断モードの変種 (位置だけをずらしたもの) が、正式なカーネルと同じ値を返す
  const kernels::SieveFn fns[] = {&kernels::sieve_segmented, &kernels::sieve_segmented_shift0,
                                  &kernels::sieve_segmented_shift16, &kernels::sieve_segmented_shift32,
                                  &kernels::sieve_segmented_shift48};
  SieveScratch s;
  for (std::uint32_t seg : {7u, 64u, kSieveSegmentBytes}) {
    for (std::uint32_t n : {0u, 1u, 2u, 3u, 100u, 1001u, 65'537u, 1'000'000u}) {
      prepare_sieve_scratch(n, seg, s);
      const std::uint64_t ref = count_primes_simple(n);
      for (auto fn : fns) {
        EXPECT_EQ(fn(n, seg, s.segment.data(), s.small.data(), s.primes.data(), s.next.data()), ref);
      }
    }
  }
  prepare_sieve_scratch(kSieveLimit, kSieveSegmentBytes, s);
  for (auto fn : fns) {
    EXPECT_EQ(fn(kSieveLimit, kSieveSegmentBytes, s.segment.data(), s.small.data(), s.primes.data(), s.next.data()),
              kSievePrimeCount);
  }
}

TEST(sieve_kernel_reuses_scratch) {
  // 同じ作業領域で続けて呼んでも同じ値 (区間と小さい篩の初期化漏れがない)
  SieveScratch s;
  prepare_sieve_scratch(1'000'000, kSieveSegmentBytes, s);
  for (int r = 0; r < 3; ++r) {
    EXPECT_EQ(kernels::sieve_segmented(1'000'000, kSieveSegmentBytes, s.segment.data(), s.small.data(), s.primes.data(),
                                       s.next.data()),
              std::uint64_t{78'498});
  }
}

TEST(sieve_root_is_integer_sqrt) {
  EXPECT_EQ(kernels::sieve_root(0), 0u);
  EXPECT_EQ(kernels::sieve_root(2), 0u);
  EXPECT_EQ(kernels::sieve_root(3), 1u);
  EXPECT_EQ(kernels::sieve_root(10), 3u);          // isqrt(9)
  EXPECT_EQ(kernels::sieve_root(1'000'000), 999u);  // isqrt(999,999)
  EXPECT_EQ(kernels::sieve_root(1'000'001), 1000u);
  EXPECT_EQ(kernels::sieve_root(1u << 31), 46340u);  // isqrt(2^31 - 1)
}

TEST(matmul_zero_clears_exactly_the_range) {
  std::vector<double> c(4 + 64 + 4, 7.0);
  kernels::matmul_zero(c.data() + 4, 64);
  for (size_t i = 0; i < c.size(); ++i) EXPECT_EQ(c[i], (i >= 4 && i < 68) ? 0.0 : 7.0);
}

TEST(matmul_whole_kernel_matches_blocked) {
  // 診断の matmul128 (行列積 1 回) が、0.3.x のカーネル (matmul_blocked) と同じ C を作る
  for (int n : {64, 128, 192}) {
    std::vector<double> a(static_cast<size_t>(n) * n), b(a.size()), ref(a.size(), 0.0), c(a.size(), 3.0);
    matmul_fill_inputs(a.data(), b.data(), n);
    matmul_blocked(a.data(), b.data(), ref.data(), n, kMatmulBlock);
    kernels::matmul_zero(c.data(), static_cast<std::int64_t>(c.size()));
    for (int ii = 0; ii < n; ii += kMatmulBlock) {
      for (int kk = 0; kk < n; kk += kMatmulBlock) {
        kernels::matmul_piece(a.data(), b.data(), c.data(), n, kMatmulBlock, ii, kk);
      }
    }
    EXPECT_TRUE(c == ref);
    std::vector<double> rw(static_cast<size_t>(n)), cw(static_cast<size_t>(n));
    kernels::fill_matmul_weights(rw.data(), cw.data(), n);
    EXPECT_EQ(kernels::matmul_checksum_rows(c.data(), n, 0, n, rw.data(), cw.data()), matmul_checksum(ref.data(), n));
  }
}

static std::vector<double> naive_matmul(const std::vector<double>& a, const std::vector<double>& b, int n) {
  std::vector<double> c(static_cast<size_t>(n) * n, 0.0);
  for (int i = 0; i < n; ++i)
    for (int j = 0; j < n; ++j) {
      double acc = 0.0;
      for (int k = 0; k < n; ++k) acc += a[i * n + k] * b[k * n + j];
      c[i * n + j] = acc;
    }
  return c;
}

TEST(matmul_blocked_matches_naive) {
  for (int n : {1, 5, 37, 64, 100}) {
    for (int block : {1, 8, 64}) {
      std::vector<double> a(static_cast<size_t>(n) * n), b(a.size()), c(a.size(), 0.0);
      matmul_fill_inputs(a.data(), b.data(), n);
      matmul_blocked(a.data(), b.data(), c.data(), n, block);
      const auto ref = naive_matmul(a, b, n);
      EXPECT_TRUE(c == ref);  // 整数値なので完全一致する
      EXPECT_EQ(matmul_checksum(c.data(), n), matmul_expected_checksum(a.data(), b.data(), n));
    }
  }
}

TEST(matmul_checksum_detects_errors) {
  const int n = 32;
  std::vector<double> a(n * n), b(n * n), c(n * n, 0.0);
  matmul_fill_inputs(a.data(), b.data(), n);
  matmul_blocked(a.data(), b.data(), c.data(), n, 8);
  c[5 * n + 7] += 1.0;
  EXPECT_TRUE(matmul_checksum(c.data(), n) != matmul_expected_checksum(a.data(), b.data(), n));
}

TEST(matmul_whole_kernel_full_size) {
  // 診断モードの matmul128 が使う、0.2.x の MatmulKernel と同じ処理 (n=576 でも照合が通ること)
  MatmulWholeKernel k(kMatmulSize);
  k.prepare(1);
  k.begin(0);
  k.run_unit(0);
  k.run_unit(0);  // 2 回目も同じ (C の初期化漏れがない)
  EXPECT_TRUE(k.checksum_ok(0));
  EXPECT_EQ(k.observed_checksum(0), k.expected_checksum());
  k.release();
}
