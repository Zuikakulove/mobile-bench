# core のコンパイルフラグ (フラグプロファイル 2) の唯一の定義場所 (CMake 側)。
# iOS は Xcode でビルドするため ios/project.yml に同じ設定を書いている。
# 片方を変えたらもう片方も揃え、include/mobilebench/build_profile.h と
# version.h を更新すること。
#
# プロファイル 2 (0.4.0。docs/PHASE2_PLAN.md P7 の PR-F):
#   全アーキテクチャ: -O2 -ffp-contract=on
#   AArch64 だけ:     -mcpu=generic -mfix-cortex-a53-835769
#     - -mcpu=generic: 対象 CPU を両 OS でそろえる (指定しないと、NDK の clang は generic、Apple clang の iOS 向けは
#       apple-a7 になり、命令の選び方と順番 (スケジューリングのモデル) が変わりうる。docs/DESIGN.md §6 C1)
#     - -mfix-cortex-a53-835769: NDK の clang が Android 向けに既定で入れている Cortex-A53 の不具合対策を、
#       iOS と開発用の Linux (AArch64) にも明示して入れる (Android からは外さない)
#   x86_64 (開発環境、Android のエミュレータ向け) には AArch64 用の 2 つを付けない (付けるとコンパイルできない)。
#   x86_64 のスコアは比較の対象外 (CLAUDE.md)。

set(MOBILEBENCH_FLAGS_PROFILE 2)
set(MOBILEBENCH_COMPILE_OPTIONS -O2 -ffp-contract=on)
set(MOBILEBENCH_AARCH64_COMPILE_OPTIONS -mcpu=generic -mfix-cortex-a53-835769)

function(mobilebench_apply_flags target)
  target_compile_features(${target} PUBLIC cxx_std_17)
  set_target_properties(${target} PROPERTIES CXX_EXTENSIONS OFF)
  target_compile_definitions(${target} PRIVATE MB_FLAGS_PROFILE=${MOBILEBENCH_FLAGS_PROFILE})
  # CMAKE_BUILD_TYPE (Android の Debug ビルド等) に関わらず必ず -O2 にする。
  # target_compile_options は CMAKE_CXX_FLAGS_<CONFIG> より後ろに付くため、
  # 最後に指定された -O2 が有効になる。
  target_compile_options(${target} PRIVATE ${MOBILEBENCH_COMPILE_OPTIONS})
  # AArch64 (Android の arm64-v8a、macOS の arm64、Linux の aarch64) だけ。Android の NDK のツールチェーンは
  # arm64-v8a で CMAKE_SYSTEM_PROCESSOR を aarch64 にする。macOS で CMAKE_OSX_ARCHITECTURES に複数を指定する
  # ビルドには対応しない (core のビルドでは使っていない)
  if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64|ARM64)$")
    target_compile_options(${target} PRIVATE ${MOBILEBENCH_AARCH64_COMPILE_OPTIONS})
  endif()
endfunction()
