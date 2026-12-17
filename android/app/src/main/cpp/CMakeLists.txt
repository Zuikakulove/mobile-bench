cmake_minimum_required(VERSION 3.22.1)
project(mobilebench_android LANGUAGES CXX)

# モノレポの core/ を Linux / iOS と同じソースのまま組み込む
set(MB_CORE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../../../../../core)
set(MB_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(MB_BUILD_CLI OFF CACHE BOOL "" FORCE)
add_subdirectory(${MB_CORE_DIR} ${CMAKE_CURRENT_BINARY_DIR}/core)

add_library(mobilebench_jni SHARED jni_bridge.cpp)
target_link_libraries(mobilebench_jni PRIVATE mobilebench_core log)
mobilebench_apply_flags(mobilebench_jni)

# 読み込み区画 (PT_LOAD) の境界を 16 KiB にする (16 KB ページの端末。docs/DESIGN.md §6 V17、docs/PHASE2_PLAN.md の L14)。
# NDK r27 以前は既定が 4 KiB で (0.3.0 の .so は Align 0x1000 だった。§6 の「CI の結果」の C8)、Android の資料
# (developer.android.com の「Support 16 KB page sizes」) が r27 以前に示すリンクの指定がこの 2 つである。
# コンパイルフラグではないので、MobileBenchFlags.cmake と ios/project.yml の 2 か所の規則には当たらない。
# 境界は 4096 の倍数なので、カーネルの関数とループの位置 (4096 で割った余り。P3.5) は実行時もそのまま保たれる
target_link_options(mobilebench_jni PRIVATE "-Wl,-z,max-page-size=16384" "-Wl,-z,common-page-size=16384")
