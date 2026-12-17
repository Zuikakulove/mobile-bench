#include "timed_kernels.h"

#include <stdexcept>

#include "../do_not_optimize.h"

namespace mb::detail {

// ---- 篩 ----------------------------------------------------------------------

void SieveTimedKernel::prepare(int workers) {
  // 作業領域は計測の外で確保する。引数の検査 (上限が 2^31 以下) もここで行う (カーネルは例外を投げない)
  state_ = std::vector<State>(static_cast<size_t>(workers));
  for (auto& s : state_) prepare_sieve_scratch(limit_, kSieveSegmentBytes, s.scratch);
}

void SieveTimedKernel::begin(int worker) {
  State& s = state_[static_cast<size_t>(worker)];
  s.verified = 0;
  s.ok = true;
  s.last = 0;
  s.first_bad = 0;
}

void SieveTimedKernel::run_unit(int worker) {
  State& s = state_[static_cast<size_t>(worker)];
  SieveScratch& w = s.scratch;
  const std::uint64_t count =
      fn_(limit_, kSieveSegmentBytes, w.segment.data(), w.small.data(), w.primes.data(), w.next.data());
  do_not_optimize(count);
  if (count != expected_ && s.ok) {
    s.ok = false;
    s.first_bad = count;
  }
  s.last = count;
  ++s.verified;
}

bool SieveTimedKernel::checksum_ok(int worker) const {
  const State& s = state_[static_cast<size_t>(worker)];
  return s.verified > 0 && s.ok;
}

std::uint64_t SieveTimedKernel::observed_checksum(int worker) const {
  const State& s = state_[static_cast<size_t>(worker)];
  return s.ok ? s.last : s.first_bad;
}

// ---- 行列積の片 ----------------------------------------------------------------

void MatmulPieceKernel::prepare(int workers) {
  if (n_ <= 0 || n_ % kMatmulBlock != 0) throw std::invalid_argument("matmul piece size must be a multiple of the block");
  blocks_ = n_ / kMatmulBlock;
  pieces_ = blocks_ * blocks_;
  const size_t elems = static_cast<size_t>(n_) * n_;
  a_.assign(elems, 0.0);
  b_.assign(elems, 0.0);
  matmul_fill_inputs(a_.data(), b_.data(), n_);
  expected_ = matmul_expected_checksum(a_.data(), b_.data(), n_);
  row_w_.assign(static_cast<size_t>(n_), 0.0);
  col_w_.assign(static_cast<size_t>(n_), 0.0);
  kernels::fill_matmul_weights(row_w_.data(), col_w_.data(), n_);
  state_ = std::vector<State>(static_cast<size_t>(workers));
  for (auto& s : state_) s.c.assign(elems, 0.0);
}

void MatmulPieceKernel::begin(int worker) {
  // 出力はここでゼロにしない。行ブロックの最初の片が、その行をゼロにする
  State& s = state_[static_cast<size_t>(worker)];
  s.piece = 0;
  s.acc = 0;
  s.verified = 0;
  s.ok = true;
  s.last = 0;
  s.first_bad = 0;
}

void MatmulPieceKernel::run_unit(int worker) {
  State& s = state_[static_cast<size_t>(worker)];
  const int bi = s.piece / blocks_;
  const int bk = s.piece % blocks_;
  const int ii = bi * kMatmulBlock;
  const int kk = bk * kMatmulBlock;
  double* c = s.c.data();
  if (bk == 0) {  // この行ブロックの最初の片
    kernels::matmul_zero(c + static_cast<size_t>(ii) * n_, static_cast<std::int64_t>(kMatmulBlock) * n_);
  }
  kernels::matmul_piece(a_.data(), b_.data(), c, n_, kMatmulBlock, ii, kk);
  if (bk == blocks_ - 1) {  // この行ブロックの最後の片
    s.acc += kernels::matmul_checksum_rows(c, n_, ii, ii + kMatmulBlock, row_w_.data(), col_w_.data());
  }
  if (++s.piece == pieces_) {  // 行列積 1 回が完成した
    const std::uint64_t checksum = s.acc;
    do_not_optimize(checksum);
    if (checksum != expected_ && s.ok) {
      s.ok = false;
      s.first_bad = checksum;
    }
    s.last = checksum;
    ++s.verified;
    s.acc = 0;
    s.piece = 0;
  }
}

void MatmulPieceKernel::finish(int worker) {
  while (state_[static_cast<size_t>(worker)].piece != 0) run_unit(worker);
}

bool MatmulPieceKernel::checksum_ok(int worker) const {
  const State& s = state_[static_cast<size_t>(worker)];
  return s.verified > 0 && s.ok;
}

std::uint64_t MatmulPieceKernel::observed_checksum(int worker) const {
  const State& s = state_[static_cast<size_t>(worker)];
  return s.ok ? s.last : s.first_bad;
}

void MatmulPieceKernel::release() {
  a_.clear();
  b_.clear();
  row_w_.clear();
  col_w_.clear();
  state_.clear();
}

// ---- 行列積 1 回 (診断) ----------------------------------------------------------

void MatmulWholeKernel::prepare(int workers) {
  if (n_ <= 0 || n_ % kMatmulBlock != 0) throw std::invalid_argument("matmul size must be a multiple of the block");
  const size_t elems = static_cast<size_t>(n_) * n_;
  a_.assign(elems, 0.0);
  b_.assign(elems, 0.0);
  matmul_fill_inputs(a_.data(), b_.data(), n_);
  expected_ = matmul_expected_checksum(a_.data(), b_.data(), n_);
  row_w_.assign(static_cast<size_t>(n_), 0.0);
  col_w_.assign(static_cast<size_t>(n_), 0.0);
  kernels::fill_matmul_weights(row_w_.data(), col_w_.data(), n_);
  state_ = std::vector<State>(static_cast<size_t>(workers));
  for (auto& s : state_) s.c.assign(elems, 0.0);
}

void MatmulWholeKernel::begin(int worker) {
  State& s = state_[static_cast<size_t>(worker)];
  s.verified = 0;
  s.ok = true;
  s.last = 0;
  s.first_bad = 0;
}

// 0.2.x の MatmulKernel::run_unit と同じ処理 (全体のゼロ埋め → 行列積 → 照合)。ループの順 (ii、kk、jj、i、k、j) も
// 0.2.x の matmul_blocked と同じ。0.4.0 から kernels の関数で行う
void MatmulWholeKernel::run_unit(int worker) {
  State& s = state_[static_cast<size_t>(worker)];
  double* c = s.c.data();
  kernels::matmul_zero(c, static_cast<std::int64_t>(s.c.size()));
  for (int ii = 0; ii < n_; ii += kMatmulBlock) {
    for (int kk = 0; kk < n_; kk += kMatmulBlock) kernels::matmul_piece(a_.data(), b_.data(), c, n_, kMatmulBlock, ii, kk);
  }
  const std::uint64_t checksum = kernels::matmul_checksum_rows(c, n_, 0, n_, row_w_.data(), col_w_.data());
  do_not_optimize(checksum);
  if (checksum != expected_ && s.ok) {
    s.ok = false;
    s.first_bad = checksum;
  }
  s.last = checksum;
  ++s.verified;
}

bool MatmulWholeKernel::checksum_ok(int worker) const {
  const State& s = state_[static_cast<size_t>(worker)];
  return s.verified > 0 && s.ok;
}

std::uint64_t MatmulWholeKernel::observed_checksum(int worker) const {
  const State& s = state_[static_cast<size_t>(worker)];
  return s.ok ? s.last : s.first_bad;
}

void MatmulWholeKernel::release() {
  a_.clear();
  b_.clear();
  row_w_.clear();
  col_w_.clear();
  state_.clear();
}

}  // namespace mb::detail
