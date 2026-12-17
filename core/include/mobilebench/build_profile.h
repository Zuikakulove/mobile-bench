// コンパイルフラグプロファイル。
//
// Android (CMake) と iOS (Xcode) で core を同じ条件でコンパイルしたことを
// 保証するため、ビルドシステム側で MB_FLAGS_PROFILE を定義させる。
//
// プロファイル 1 (0.1.0〜0.3.x): -O2 -ffp-contract=on  (C++17)
// プロファイル 2 (0.4.0〜): -O2 -ffp-contract=on、AArch64 だけ -mcpu=generic -mfix-cortex-a53-835769  (C++17)
//   - Linux / Android : core/cmake/MobileBenchFlags.cmake
//   - iOS             : ios/project.yml (GCC_OPTIMIZATION_LEVEL=2, OTHER_CFLAGS, OTHER_CFLAGS[arch=arm64])
//
// どちらかを変更したら両方を揃え、version.h を上げること。
#pragma once

#ifndef MB_FLAGS_PROFILE
#error "MB_FLAGS_PROFILE is not defined. Build core with the shared flag profile (see build_profile.h)."
#endif

#if MB_FLAGS_PROFILE != 2
#error "Unknown MB_FLAGS_PROFILE. Update build_profile.h."
#endif

namespace mb {

inline constexpr int kFlagsProfile = MB_FLAGS_PROFILE;
// 実際に付いたフラグ (AArch64 だけ 2 つ多い。MobileBenchFlags.cmake の説明)
#if defined(__aarch64__)
inline constexpr const char* kFlagsProfileDescription = "-O2 -ffp-contract=on -mcpu=generic -mfix-cortex-a53-835769";
#else
inline constexpr const char* kFlagsProfileDescription = "-O2 -ffp-contract=on";
#endif

}  // namespace mb
