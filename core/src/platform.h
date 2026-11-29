// OS ごとに異なる処理はここに集約する。
// Phase 2 ではストレージテスト用に「OS キャッシュを回避してファイルを開く」関数
// (Android: O_DIRECT / iOS: fcntl(F_NOCACHE)) をここに追加する予定。
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "mobilebench/telemetry.h"

namespace mb::platform {

std::string os_name();      // "android" / "ios" / "ios-simulator" / "linux" / "macos"
std::string arch_name();    // "arm64" / "x86_64" / ...
std::string compiler_name();
int logical_cpu_count();    // 構成上の論理コア数 (オフラインのコアも含む)

// 計測用のスレッドの開始時に呼ぶ (WorkerPool のワーカー、診断のスレッド、Runner::run の呼び出しスレッド)。
// OS ごとの「前面アプリの通常処理」相当の優先度に揃える。iOS は QoS で P/E コアの割り当てが変わるため
// USER_INITIATED を明示する (0.3.0 から、アプリ側のスレッドでは設定せず、core のここだけで設定する)。
// Android / Linux は既定の優先度のまま (Kotlin の Dispatchers.Default と同等)。
void configure_benchmark_thread();

// 呼び出しスレッドが現在動いている CPU 番号。取得できない OS (iOS) では -1
int current_cpu();

// 呼び出しスレッドを指定 CPU 群に固定する (診断専用。スコア対象のテストでは使わない)。
// Android / Linux のみ。iOS ではできないので false
bool pin_current_thread(const std::vector<int>& cpus);

// 各コアの現在周波数 [kHz] (OS 報告値)。Android / Linux の sysfs のみ。
// 読めないコアは -1。どのコアも読めない (iOS や SELinux で拒否) 場合は空。
std::vector<std::int64_t> read_cpu_cur_khz(int cpu_count);

// 各コアの現在の周波数上限 [kHz] (scaling_max_freq。発熱・省電力で下げられる)。形式は同上
std::vector<std::int64_t> read_cpu_cap_khz(int cpu_count);

// 現在時刻 (UTC) を "2026-11-15T01:23:45Z" の形で返す。取れなければ空 (記録用。計測には使わない)
std::string utc_timestamp();

// CPU 構成 (最大周波数・capacity・キャッシュ)。取れるものだけ埋める。
CpuTopology read_cpu_topology(int cpu_count);

}  // namespace mb::platform
