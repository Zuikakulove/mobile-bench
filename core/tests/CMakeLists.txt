add_executable(mobilebench_tests
  test_main.cpp
  test_kernels.cpp
  test_runner.cpp
  test_stats_json.cpp
  test_summary.cpp
  test_windows.cpp
)
target_include_directories(mobilebench_tests PRIVATE ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(mobilebench_tests PRIVATE mobilebench_core)
mobilebench_apply_flags(mobilebench_tests)

add_test(NAME core_unit_tests COMMAND mobilebench_tests)

if(MB_BUILD_CLI)
  # 実際のテストを 1 つ実行し、チェックサムが一致して JSON (schema 9) が出ることを確認。
  # 開始待ちだけを短くする (docs/PHASE1_PLAN.md P3.18。既定の手順は core-test.yml の「Run full benchmark」が通す)
  add_test(NAME cli_smoke COMMAND mobilebench_cli --only cpu.single.sieve --start-wait-ms 100 --quiet --compact)
  set_tests_properties(cli_smoke PROPERTIES PASS_REGULAR_EXPRESSION
    "\"schema_version\":9.*\"check_clock\":\"worker_max\".*\"valid\":true.*\"window_ms\":200,\"reference_ns_per_unit\":[0-9]+,\"median_ns_per_unit\":[1-9]")
endif()

if(MB_BUILD_CLI)
  # 診断モード (クロック推定の比較、クラスタ別の単位の案、行列サイズ掃引) が動き、
  # 結果と分割した要約が JSON に出ることを確認 (JSON の出力順に並べた 1 つの正規表現)
  add_test(NAME cli_diagnostics COMMAND mobilebench_cli --only cpu.single.sieve --diagnostics --start-wait-ms 100 --quiet --compact)
  set_tests_properties(cli_diagnostics PROPERTIES
    PASS_REGULAR_EXPRESSION "\"clock_probe\":\\{\"workers\":[0-9]+.*\"kernel\":\"sieve1m\".*\"kernel\":\"matmul576p\".*\"max_ms_per_unit\":[0-9.]+.*\"matmul_sweep\":\\[\\{\"n\":64.*\"n\":768.*\"summary_parts\":\\[\"MobileBench v"
    TIMEOUT 300)
endif()
