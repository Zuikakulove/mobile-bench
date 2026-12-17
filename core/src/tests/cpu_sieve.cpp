#include <stdexcept>

#include "cpu_kernels.h"

namespace mb::detail {

void prepare_sieve_scratch(std::uint32_t limit, std::uint32_t segment_bytes, SieveScratch& s) {
  if (limit > (1u << 31)) throw std::invalid_argument("sieve limit too large");
  if (segment_bytes == 0) throw std::invalid_argument("segment size must be > 0");
  const std::uint32_t root = kernels::sieve_root(limit);
  s.segment.assign((static_cast<size_t>(segment_bytes) + 7) / 8, 0);
  s.small.assign(static_cast<size_t>(root) + 1, 0);
  s.primes.assign(static_cast<size_t>(root) + 1, 0);
  s.next.assign(static_cast<size_t>(root) + 1, 0);
}

std::uint64_t count_primes_segmented(std::uint32_t limit, std::uint32_t segment_bytes, SieveScratch& s) {
  prepare_sieve_scratch(limit, segment_bytes, s);
  return kernels::sieve_segmented(limit, segment_bytes, s.segment.data(), s.small.data(), s.primes.data(),
                                  s.next.data());
}

std::uint64_t count_primes_simple(std::uint32_t limit) {
  if (limit <= 2) return 0;
  std::vector<std::uint8_t> is_prime(limit, 1);
  is_prime[0] = is_prime[1] = 0;
  for (std::uint64_t i = 2; i * i < limit; ++i) {
    if (!is_prime[i]) continue;
    for (std::uint64_t j = i * i; j < limit; j += i) is_prime[j] = 0;
  }
  std::uint64_t count = 0;
  for (auto v : is_prime) count += v;
  return count;
}

}  // namespace mb::detail
