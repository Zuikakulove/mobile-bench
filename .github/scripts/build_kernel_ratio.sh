#!/usr/bin/env bash
# kernel_ratio (core/tools/kernel_ratio.cpp) の実行ファイルを、macOS (arm64) のランナーで 2 つ作る
# (docs/DESIGN.md §6 C3。docs/PHASE2_PLAN.md P3.6 の 3)。
#
#   kr-apple: カーネルのソースも計測の部分も Apple clang (Xcode) でコンパイルする
#   kr-other: カーネルのソース (core/src/kernels/ の sieve_kernel.cpp、matmul_kernel.cpp と、それを呼ぶ core/src/tests/ の
#             cpu_sieve.cpp、cpu_matmul.cpp、timed_kernels.cpp) だけを、NDK と同じ系統の clang でコンパイルする。
#             計測の部分のコンパイルとリンクは Apple clang で行う
#
# NDK と同じ系統の clang は、次の順に試す (P3.6 の 3)。
#   (a) Homebrew の llvm@18
#   (b) (a) が使えなければ、NDK (27.2.12479018) の clang で、カーネルのソースだけを macOS (arm64) 向けにコンパイルする
#       (macOS の SDK を -isysroot で渡し、標準ライブラリのヘッダは SDK の libc++ を使う。NDK の libc++ は名前空間が違う)
#   (c) どちらも使えなければ、終了コード 1 で終わる (作業を止めて報告する)
#
# フラグはどちらも、アプリと同じフラグプロファイル 2 の AArch64 向け
# (-std=c++17 -O2 -ffp-contract=on -mcpu=generic -mfix-cortex-a53-835769 -DMB_FLAGS_PROFILE=2。core/cmake/MobileBenchFlags.cmake)。
# 0.3.x (PR-E) では対象 CPU を指定せず、どちらも macOS 向けの既定 (apple-m1) だった (docs/PHASE2_PLAN.md P7 の PR-F)。
# 対象 CPU は -### で調べて compilers.txt に書く。
#
# 使い方: build_kernel_ratio.sh <出力ディレクトリ>   (リポジトリの最上位で実行する)
set -euo pipefail

OUT="${1:?usage: build_kernel_ratio.sh <out-dir>}"
mkdir -p "$OUT"
NDK_VERSION="${NDK_VERSION:-27.2.12479018}"
SDK="$(xcrun --sdk macosx --show-sdk-path)"
APPLE_CXX="$(xcrun --find clang++)"
OBJDUMP="$(xcrun --find llvm-objdump 2>/dev/null || xcrun --find objdump)"
# -isysroot: xcrun を通さずにコンパイラを呼ぶので、macOS の SDK を明示する
FLAGS=(-std=c++17 -O2 -ffp-contract=on -mcpu=generic -mfix-cortex-a53-835769 -DMB_FLAGS_PROFILE=2
       -Icore/include -Icore/src -isysroot "$SDK")
KERNEL_SRCS=(core/src/kernels/sieve_kernel.cpp core/src/kernels/matmul_kernel.cpp
             core/src/tests/cpu_sieve.cpp core/src/tests/cpu_matmul.cpp core/src/tests/timed_kernels.cpp)
INFO="$OUT/compilers.txt"
: > "$INFO"

log() { echo "$*" | tee -a "$INFO"; }

# -### で、-cc1 に渡る対象 CPU を調べる
target_cpu() {
  local cxx="$1"; shift
  "$cxx" "${FLAGS[@]}" "$@" -c core/src/kernels/matmul_kernel.cpp -o /dev/null -### 2>&1 \
    | grep -- '"-cc1"' | tr ' ' '\n' | grep -A1 -E '^"-(triple|target-cpu|target-feature)"$' | tr -d '"' | paste -sd' ' - || true
}

# build_variant <名前> <カーネル用の C++ コンパイラ> [カーネル用の追加フラグ...]
build_variant() {
  local name="$1" cxx="$2"; shift 2
  local dir="$OUT/obj-$name"
  rm -rf "$dir"; mkdir -p "$dir"
  local src
  for src in "${KERNEL_SRCS[@]}"; do
    "$cxx" "${FLAGS[@]}" "$@" -c "$src" -o "$dir/$(basename "$src" .cpp).o" || return 1
  done
  "$APPLE_CXX" "${FLAGS[@]}" -c core/tools/kernel_ratio.cpp -o "$dir/kernel_ratio.o" || return 1
  "$APPLE_CXX" -isysroot "$SDK" "$dir"/*.o -o "$OUT/kr-$name" || return 1
  "$OUT/kr-$name" --windows 1 --window-ms 20 --warmup-ms 0 || return 1
  for src in "${KERNEL_SRCS[@]}"; do
    "$OBJDUMP" -d -r --no-show-raw-insn -C --show-all-symbols -mllvm --aarch64-neon-syntax=generic \
      "$dir/$(basename "$src" .cpp).o"
  done > "$OUT/disasm-$name.txt"
  log "[$name] kernel compiler: $cxx $*"
  log "[$name] version: $("$cxx" --version | head -n 1)"
  log "[$name] -###: $(target_cpu "$cxx" "$@")"
}

log "SDK: $SDK"
log "flags: ${FLAGS[*]}"
log "objdump: $OBJDUMP ($("$OBJDUMP" --version | grep -i version | head -n 1))"
build_variant apple "$APPLE_CXX"

other=""
# (a) Homebrew の llvm@18
if brew install llvm@18; then
  prefix="$(brew --prefix llvm@18)"
  if build_variant other "$prefix/bin/clang++"; then
    other="(a) Homebrew llvm@18 ($("$prefix/bin/clang++" --version | head -n 1))"
  else
    log "(a) Homebrew llvm@18 は入ったが、ビルドか実行に失敗した"
  fi
else
  log "(a) Homebrew の llvm@18 を入れられなかった"
fi

# (b) NDK の clang で、カーネルのソースだけを macOS 向けにコンパイルする
if [ -z "$other" ]; then
  ndk=""
  for d in "${ANDROID_HOME:-}/ndk/$NDK_VERSION" "${ANDROID_SDK_ROOT:-}/ndk/$NDK_VERSION" "${ANDROID_NDK_HOME:-}"; do
    if [ -n "$d" ] && [ -x "$d/toolchains/llvm/prebuilt/darwin-x86_64/bin/clang++" ]; then ndk="$d"; break; fi
  done
  if [ -z "$ndk" ] && [ -n "${ANDROID_HOME:-}" ]; then
    sdkm="$(ls -d "$ANDROID_HOME"/cmdline-tools/*/bin/sdkmanager 2>/dev/null | sort -V | tail -n 1 || true)"
    if [ -n "$sdkm" ]; then
      yes | "$sdkm" --licenses > /dev/null || true
      "$sdkm" --install "ndk;$NDK_VERSION" > /dev/null && ndk="$ANDROID_HOME/ndk/$NDK_VERSION"
    fi
  fi
  if [ -n "$ndk" ]; then
    ndk_cxx="$ndk/toolchains/llvm/prebuilt/darwin-x86_64/bin/clang++"
    log "(b) NDK: $ndk ($(grep Pkg.Revision "$ndk/source.properties" 2>/dev/null || echo '?'))"
    if build_variant other "$ndk_cxx" --target=arm64-apple-macos"$(xcrun --sdk macosx --show-sdk-version)" \
        -nostdinc++ -isystem "$SDK/usr/include/c++/v1"; then
      other="(b) NDK $NDK_VERSION の clang ($("$ndk_cxx" --version | head -n 1))。カーネルのソースだけを macOS 向けにコンパイルした"
    else
      log "(b) NDK の clang で、カーネルのソースを macOS 向けにビルドできなかった"
    fi
  else
    log "(b) ランナーに NDK $NDK_VERSION がなく、入れることもできなかった"
  fi
fi

if [ -z "$other" ]; then
  log "(c) NDK と同じ系統の clang を用意できなかった。速度比は出さない (docs/PHASE2_PLAN.md P3.6 の 3: 作業を止めて報告する)"
  exit 1
fi
log "other: $other"
echo "$other" > "$OUT/other-label.txt"
