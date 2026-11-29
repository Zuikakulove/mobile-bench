// 既定スイートの登録。テストを追加するときはここに 1 行足す。
// 表示順・JSON の並び順はこの順になる。
#include <algorithm>

#include "mobilebench/reference_times.h"
#include "mobilebench/runner.h"
#include "tests/timed_kernels.h"
#include "tests/timed_unit_test.h"

namespace mb {

namespace {

// CPU テストの窓の長さ (テストの定義の一部。docs/DESIGN.md §4-Q5 の規則 6。変更したら version.h を上げる)。
// 1 回の計測は、この窓をウォームアップ 1 + 本計測 5 (runner.h) だけ、止めずに続けて実行する。
// 処理量は窓の長さで決まる (固定時間方式)。マルチも、シングルと同じ窓でワーカーが単位を繰り返す
constexpr int kCpuWindowMs = 200;

bool selected(const RunConfig& config, const std::string& id) {
  if (config.only.empty()) return true;
  return std::any_of(config.only.begin(), config.only.end(),
                     [&](const std::string& prefix) { return id.rfind(prefix, 0) == 0; });
}

}  // namespace

std::vector<TestPtr> create_default_suite(const RunConfig& config) {
  using detail::MatmulPieceKernel;
  using detail::SieveTimedKernel;
  using detail::TimedKernel;
  using detail::TimedUnitTest;

  std::vector<TestPtr> suite;
  auto add = [&](TestInfo info, std::unique_ptr<TimedKernel> kernel, bool mt) {
    if (!selected(config, info.id)) return;
    suite.push_back(std::make_unique<TimedUnitTest>(std::move(kernel), mt, std::move(info)));
  };

  // 単位: 篩は上限 1,000,000、行列積は n=576 の 81 等分の 1 片 (docs/DESIGN.md §4-Q5 の判断 1・2)
  add({"cpu.single.sieve", "CPU Single-thread Integer (Sieve)", "cpu_single", reference::kCpuSingleSieveNsPerUnit,
       kCpuWindowMs},
      std::make_unique<SieveTimedKernel>(), false);
  add({"cpu.single.matmul", "CPU Single-thread Float (Matrix multiply)", "cpu_single",
       reference::kCpuSingleMatmulNsPerUnit, kCpuWindowMs},
      std::make_unique<MatmulPieceKernel>(), false);
  add({"cpu.multi.sieve", "CPU Multi-thread Integer (Sieve)", "cpu_multi", reference::kCpuMultiSieveNsPerUnit,
       kCpuWindowMs},
      std::make_unique<SieveTimedKernel>(), true);
  add({"cpu.multi.matmul", "CPU Multi-thread Float (Matrix multiply)", "cpu_multi",
       reference::kCpuMultiMatmulNsPerUnit, kCpuWindowMs},
      std::make_unique<MatmulPieceKernel>(), true);

  // フェーズ 4 以降: mem.single.copy / mem.multi.copy / gpu.* ...
  return suite;
}

}  // namespace mb
