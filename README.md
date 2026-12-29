# mobile-bench

Android と iOS で**同じ基準のスコア**を出すスマホ向けベンチマークアプリ。
計測ロジックはすべて共通の C++17 コア (`core/`) にあり、各 OS のアプリは
「core を呼んで、返ってきた JSON を表示するだけ」の薄い UI です。

ビルドはすべて GitHub Actions で行います（PC 不要）。

- [ディレクトリ構成](#ディレクトリ構成)
- [計測ルール](#計測ルール)
- [Android と iOS で同じ基準にするための仕組み](#android-と-ios-で同じ基準にするための仕組み)
- [計測の内訳と診断モード（切り分け用）](#計測の内訳と診断モード切り分け用)
- [GitHub Actions](#github-actions)
- [APK のダウンロードからインストールまで（Android）](#apk-のダウンロードからインストールまでandroid)
- [iOS について](#ios-について)
- [テストの追加方法（Phase 2 以降）](#テストの追加方法phase-2-以降)
- [基準値の差し替え方](#基準値の差し替え方)

---

## ディレクトリ構成

```
core/                               計測ロジック (C++17)。Android / iOS / Linux で同一ソース
  include/mobilebench/
    runner.h                        公開 API (Runner, RunConfig, Progress)
    benchmark_test.h                テストのインターフェース (setup / run_windows / teardown)
    result.h                        結果の構造体と to_json()
    reference_times.h               ★ 基準値 (1 単位あたりの時間) の一元管理 (暫定値)
    build_profile.h                 ★ コンパイルフラグプロファイル (-O2 等。v0.4.0 からプロファイル 2) の検査
    version.h                       ★ ベンチマークのバージョン
  src/
    runner.cpp                      計測手順 (開始待ち、回復待ち、窓 6 つ、中央値、安定判定、測り直し) → スコア
    window_recorder.h               窓の数え方 (固定時間方式)
    stats.cpp                       中央値・スコア・幾何平均
    result_json.cpp, json_writer.h  JSON 出力 (ロケール非依存)
    registry.cpp                    既定スイートの登録 (テストを足す場所)
    worker_pool.*                   マルチスレッド用スレッドプール
    platform.*                      OS 依存処理の集約場所
    do_not_optimize.h               最適化による処理の削除を防ぐ
    kernels/                        計測するカーネルの関数 (標準ライブラリに依存しない。v0.4.0〜)
    tests/                          CPU テスト (篩・行列積の片の単位、窓を続けて測る TimedUnitTest)
  cmake/MobileBenchFlags.cmake      ★ コンパイルフラグ (CMake 側の唯一の定義)
  tests/                            ユニットテスト (外部依存なし / CTest)
  tools/cli_main.cpp                Linux / macOS 用 CLI (JSON を出力)

android/                            Kotlin + Jetpack Compose
  app/src/main/cpp/                 JNI ブリッジ + core を add_subdirectory する CMake
  app/src/main/java/.../bench/      NativeBench (JNI ラッパー), BenchmarkResult (JSON パース)
  app/src/main/java/.../            MainActivity, BenchmarkViewModel, ui/
  app/debug.keystore                固定デバッグ鍵 (更新時にアンインストール不要にするため)

ios/                                SwiftUI
  project.yml                       ★ XcodeGen 定義 (xcodeproj はコミットしない)
  MobileBench/Bridge/               Objective-C++ ブリッジ (MBBenchmarkBridge.mm)
  MobileBench/Model/, UI/, App/     ViewModel, JSON デコード, 画面

.github/workflows/
  core-test.yml                     Linux (GCC / clang) で core のユニットテスト
  android.yml                       デバッグ APK をビルドして Artifacts にアップロード
  ios.yml                           XcodeGen → 署名なしでシミュレータ向けビルド、フラグの検査
  kernel-compare.yml                カーネルの機械語の両 OS の比較 (v0.4.0 から必須) と、コンパイラの間の速度比 (報告だけ)
  kernel-layout.yml                 一度だけの比較: build 12 / 15 を作り直し、実機で使った APK と比べる (手動のみ)
.github/scripts/                    CI の検査 (バージョンの一致、JNI、フラグ、カーネルの位置と比較、Swift のパーサ)
```

## 計測ルール

すべて `core` に実装されており、OS 側では変更できません。v0.3.0 から**固定時間方式**です（一定時間にこなせた処理単位の数で数える。`docs/DESIGN.md` D3、§5.1）。

| 項目 | 内容 |
|---|---|
| 処理量 | 窓の長さで決まる（各テスト 200 ms の窓）。端末が速いほど、窓の中でこなす単位が増える |
| 手順 | 各テストは、ウォームアップの窓 1 つと本計測の窓 5 つを**止めずに続けて**実行し（約 1.2 秒）、本計測の窓の「1 単位あたりの時間」の**中央値**を採用。これを「ピーク」と「持続」の 2 段階で行う（下記） |
| テストスコア | `基準値 ÷ 1 単位あたりの時間(中央値) × 1000`（基準値は `core/include/mobilebench/reference_times.h`。両段階で共通。いまは開発環境の暫定値） |
| 総合スコア | 段階ごとに、各テストスコアの**幾何平均**（ピークスコア / 持続スコア）。**持続率** = 持続 ÷ ピーク |
| 結果 | JSON（窓ごとの単位数と 1 単位あたりの時間、中央値、スコア、採用しなかった回、ベンチマークのバージョン、ビルド情報、機種情報） |
| 時計 | `std::chrono::steady_clock`（単調増加） |

### Phase 1 のテスト

| ID | 内容 | 1 単位 |
|---|---|---|
| `cpu.single.sieve` | 整数: エラトステネスの篩（32KiB 区間篩） | 100 万未満の素数を数える 1 回（78,498 個） |
| `cpu.single.matmul` | 浮動小数点: 576×576 倍精度行列積（64 ブロック化） | 行列積 1 回の 1/81 の片（行 64 本 × 中間の添字 64 個） |
| `cpu.multi.sieve` | 上と同じ単位を論理コア数のスレッドで繰り返す | 同上 |
| `cpu.multi.matmul` | 同上 | 同上 |

**数え方**：
各ワーカーは自分の単位を繰り返し、窓の境目を過ぎたら実行中の単位を終えて、その時刻で窓を区切ります（止まらずに次の単位へ進みます）。
窓のスループットは、ワーカーごとの「その窓で終えた単位数 ÷ その窓の実時間」の合計で、「1 単位あたりの時間」はその逆数です。
締切で単位を捨てないので、速いコアと遅いコアが混在していても、コアより多いスレッドが動いても、偏りが小さくなります（`docs/DESIGN.md` §1.6(b)、`docs/PHASE1_PLAN.md` P7）。
v0.2.x の「総処理量 16 単位を取り合う」方式は、終わりぎわに待つスレッドが出て、同じ状態でもスコアが 24% 動いたため廃止しました（`docs/DESIGN.md` §1.7 (4)）。
行列積の照合は、行 64 本ぶんの結果がそろうたびに足し込み、行列積 1 回が完成した時点で正解と比べます。最後の窓で途中になった行列積は、計測の外で完成させて照合します。

**カーネルの生成コード**（v0.4.0〜。`docs/DESIGN.md` §4-Q2）：計測するループは `core/src/kernels/` の、標準ライブラリに依存しない関数にあります。両 OS のコンパイラで同じ機械語になるように、指定はソースの中に書いています。
篩のループ（区間の初期化、消し込み、数え上げ）と行列積の照合は、自動ベクトル化・インターリーブ・展開をさせないスカラーのループです。行列積の最内ループは NEON の組み込み関数で書き、1 反復で積和 2 本（double 4 個）に固定しています（x86_64 は同じ結果のスカラー版）。
計測区間の `memset`（篩の区間の初期化、行列積の行ブロックのゼロ埋め）は、カーネルの中の自前のループに置き換え、ループを `memset` の呼び出しに置き換えることも止めています。
カーネルの関数は 4096 バイト境界に置き、ほかの関数に展開させないので、ループの位置（4096 で割った余り）はビルドによって変わりません。
スレッドは計測前に起動しておくので、スレッド生成のコストは計測時間に含まれません。スレッドはコアに固定しません。

### 2 段階の計測（v0.2.0〜。ピーク段階の手順は v0.3.0〜）

スマホは、発熱や電力の状態によって CPU のクロックや使えるコアが数百ミリ秒〜数十秒単位で変わります。
そのため同じテストを 2 つの条件で測り、**ピークスコア**と**持続スコア**を並べて表示します。手順の数値は初期値です（`docs/DESIGN.md` §5.5）。

1. **準備**：開始のタッチの直後に、全コアに 100ms 負荷をかけた直後の実効クロックを測ります（`config.start_touch_ghz`。記録するだけ）。値は、スレッドごとの推定値の**最大**です（v0.4.0〜。`config.check_clock` = `"worker_max"`。v0.3.x までは平均）。
2. **開始待ち**：負荷をかけずに 10 秒待ちます。画面に残り時間と「端末を置いて、画面に触れないでください」を出します（`config.start_wait_ms`）。
3. **基準クロック**：開始待ちの後に同じ方法で測り、「回復した状態」の基準にします（`config.baseline_ghz`）。
4. **ピーク**：各テストの前に 2 秒休み、同じ方法でクロックを確かめます。基準の 95% 以上なら測ります。届かなければ 3 秒休んで確かめ直します（テストごとに 2 回まで。待ちは最大 8 秒）。確かめ直しの休みは、ピーク段階の合計で 30 秒までです（`config.recheck`）。届かないまま上限に達したら「回復せず」と記録して測ります。
   短時間の操作（アプリの起動や画面の切り替え）で出る性能に近い値です。
5. **持続**：全コアに 3 秒以上負荷をかけ、クロック（同じくスレッドごとの最大）の変化が 3% 以内に落ち着いたら（最長 10 秒）、休みを挟まずに 4 テストを続けて測ります。
   ゲームなど、負荷が続く場面での性能に近い値です。
6. **安定性の判定**（両段階）：本計測の 5 窓の「1 単位あたりの時間」の (最大 − 最小) ÷ 中央値 が 6% を超えたら測り直します（最大 2 回）。最もばらつきの小さい回を採用し、それでも 6% を超えていれば「不安定」の印を付けます（`tests[].stable`）。採用しなかった回も、待ち時間・確認の値・ばらつき・窓の値を `tests[].attempt_log` と要約の `rej` の行に残します。

- 状態の判定には、iOS でも使える「実効クロックの推定」（下記）だけを使います。そのため両 OS で同じ手順になります。
- 判定に使うクロックを最大に替えたのは、平均だと、スレッドがどのコアに載ったかで値が動くためです（`docs/DESIGN.md` §5.5、§6 V22）。平均の値も、v0.3.x と比べるための記録として JSON に残します（`config.start_touch_mean_ghz`、`baseline_mean_ghz`、`precondition.mean_ghz`、`tests[].check_mean_ghz`。判定には使いません）。要約では、基準クロックだけ平均を並べます（`baseline 2.52GHz(max-worker, mean 2.26)`）。`chk` は最大の値です。判定の線（95%、3%）は変えていません。
- 計測全体には、開発環境の CLI で約 40 秒（診断モードでは約 90 秒）かかりました。端末では、回復待ちや測り直しの分だけ延びます（ピーク段階の確かめ直しは合計 30 秒まで）。
- **計測中にアプリが前面を離れたら、計測を中止して無効にします**（v0.2.2〜）。ホーム画面に戻った、別のアプリに切り替えた、などです（Android は `Activity.onStop`。画面の回転などの構成変更によるものは除きます。iOS は `UIApplication.didEnterBackgroundNotification`）。それまでに終わったテストの結果は残りますが、結果全体は無効（`valid: false`）になり、JSON に `"interrupted": true, "interruption": "left_foreground"` と出ます。利用者が「中止」を押した場合（`cancelled`）とは区別します。診断モードの計測中でも同じです。通知の領域を引き下ろすなど、アプリが見えたまま一時的に操作を受けなくなる場合は対象外です。iOS の動作は実機で確かめていません。中止と中断は、休みと確認の間と、テストの回と回の間で見ます（6 つの窓の途中では見ません）。
- **計測中の画面へのタッチを記録します**（v0.2.2〜）。アプリの画面に指が触れた回数と時刻（計測の開始からの ms。JSON の `input`）と、テストごとの回数（`tests[].touches`）、回ごとの回数（`tests[].attempt_log[].touches`。v0.3.0〜）です。開始のタッチ（「計測開始」ボタン）は入りません。「中止」ボタンへのタッチは入ります。アプリの外（通知の領域など）へのタッチは記録できません。判定とスコアには使わず、画面にも出しません（要約と JSON にだけ出ます）。iOS の動作は実機で確かめていません。

### JSON の例（抜粋。schema 9）

```json
{
  "schema_version": 9,
  "benchmark_version": "0.4.0",
  "score_formula": "reference_ns_per_unit / median_ns_per_unit * 1000",
  "overall_score": 689.096,
  "scores": { "peak": { "score": 689.096, "valid": true, "stable": false },
              "sustained": { "score": 698.662, "valid": true, "stable": true },
              "retention": 1.0139 },
  "valid": true,
  "config": { "warmup_windows": 1, "measured_windows": 5, "logical_cores": 4,
              "check_clock": "worker_max", "start_touch_ghz": 3.100, "start_touch_mean_ghz": 3.100,
              "start_wait_ms": 10000, "baseline_ghz": 2.900, "baseline_mean_ghz": 2.789,
              "recheck": { "max_per_attempt": 2, "interval_ms": 3000, "budget_ms": 30000, "used_ms": 0, "exhausted": false },
              "precondition": { "ms": 5500, "ghz": 3.400, "mean_ghz": 3.400, "settled": true } },
  "build": { "os": "linux", "arch": "x86_64", "compiler": "gcc 13.3.0",
             "flags_profile": 2, "flags": "-O2 -ffp-contract=on", "optimized": true },
  "tests": [
    { "phase": "peak", "id": "cpu.single.sieve", "name": "CPU Single-thread Integer (Sieve)",
      "category": "cpu_single", "threads": 1, "window_ms": 200,
      "reference_ns_per_unit": 840000, "median_ns_per_unit": 1340042, "score": 626.846,
      "valid": true, "checksum_ok": true, "stable": true, "spread": 0.0239, "attempts": 2,
      "wait_ms": 2000, "recovered": true, "check_ghz": [3.100], "check_mean_ghz": [3.096],
      "checksum": "78498", "expected_checksum": "78498",
      "windows": [ { "warmup": true, "units": 151, "ns_per_unit": 1328532, "units_per_sec": 752.710,
                     "workers": [ {"units": 151, "ns": 200608380, "cpus": [3], "unit_ns_min": 1086843, "unit_ns_max": 1471150} ] },
                   ... ],
      "attempt_log": [ { "attempt": 1, "adopted": false, "wait_ms": 2000, "check_ghz": [3.100], "check_mean_ghz": [3.100], ... },
                       { "attempt": 2, "adopted": true, "wait_ms": 2000, "check_ghz": [3.100], "check_mean_ghz": [3.096], ... } ] }
  ],
  "cpu_topology": { ... }
}
```

（数値は開発用 x86_64 環境で CLI を診断モードで 1 回実行した結果からの抜粋です。端末の値ではありません。）

## Android と iOS で同じ基準にするための仕組み

1. **同一ソース**：`core/` を Android（NDK clang）と iOS（Apple clang）でそのままコンパイルします。
2. **コンパイルフラグの統一**：フラグは「プロファイル 2」（v0.4.0〜。`-O2 -ffp-contract=on`、C++17。AArch64 だけ `-mcpu=generic -mfix-cortex-a53-835769`）として定義しています。
   - Android / Linux：`core/cmake/MobileBenchFlags.cmake`（ビルドタイプが Debug でも必ず `-O2`）
   - iOS：`ios/project.yml`（`GCC_OPTIMIZATION_LEVEL=2`。Debug / Release 共通。AArch64 の 2 つは `OTHER_CFLAGS[arch=arm64]`）
   - `-mcpu=generic` は、対象 CPU を両 OS でそろえるためです（指定しないと、NDK の clang は generic、Apple clang の iOS 向けは apple-a7 になります。`docs/DESIGN.md` §6 C1）。`-mfix-cortex-a53-835769` は、NDK の clang が Android 向けに既定で入れている Cortex-A53 の不具合対策を、iOS と Linux（AArch64）にも明示して入れるものです。x86_64 には付けません。
   - どちらも `MB_FLAGS_PROFILE=2` を定義します。未定義や違う値だと `build_profile.h` が `#error` でビルドを止めます。
   - 実際に最適化が有効だったか（`__OPTIMIZE__`）とコンパイラ名を JSON の `build` に記録します。
   - CI でも検査します：Android は `compile_commands.json` から core の全ソースが `-O2 -ffp-contract=on -DMB_FLAGS_PROFILE=2`（arm64-v8a は加えて `-mcpu=generic -mfix-cortex-a53-835769`）でコンパイルされたことを確認し（`.github/scripts/check_android_flags.py`）、iOS は `xcodebuild` のログのコンパイルのコマンドで同じことを確認します（`.github/scripts/check_ios_flags.py`。違えば失敗）。
   - カーネルの最内ループと関数全体の命令の並びを、Android の `.so` と iOS の実機向け（署名なし）のビルドで比べます。v0.4.0 から、スコア対象のカーネルで違えば CI が失敗します。同じ Mac の上で Apple clang と LLVM 18 系の clang の速度比も出します（`kernel-compare.yml`。速度比は報告だけ）。
3. **最適化で処理が消されない工夫**：入力値を `launder()`（インライン asm）でコンパイラから「不明」に見せて定数畳み込みを防ぎ、結果は `do_not_optimize()` で使われたことにします。
4. **チェックサムによる自己検証**：各テストは計算結果のチェックサム（素数の個数、行列積の重み付き総和）を返し、毎回期待値と照合します。不一致なら `valid: false` になり、総合スコアは 0 になります。
   処理を省略されていないことと、両 OS で同じ計算をしたことが毎回の計測で保証されます。
5. **浮動小数点の再現性**：行列の要素は小さな整数値を `double` で表したものです。積和がすべて 2^53 未満の整数に収まるので、FMA の有無やベクトル化の違いに関係なく、結果は全プラットフォームでビット単位まで一致します（演算自体は通常の倍精度演算です）。
6. **スレッド条件**：論理コア数は Android ではオフラインのコアも含む `_SC_NPROCESSORS_CONF`、iOS では `hw.logicalcpu_max` で取得します。iOS は QoS によって P コアと E コアのどちらに割り当てられるかが変わるため、計測スレッドを `USER_INITIATED` に揃えています（v0.3.0 から、設定は core の `Runner::run` の入口とワーカーのスレッドで行います）。
7. **JSON の小数はロケール非依存**：自前の整形で、常に `.` 区切りで出力します。

> 注：GCC と clang では最適化の度合いが違います（例：clang は `-O2` でも行列積をベクトル化するため 2 倍以上速い）。
> モバイルは両 OS とも clang 系です。v0.4.0 から、カーネルの最内ループの命令の並びが NDK の clang と Apple clang で同じことを CI で確かめています（`docs/DESIGN.md` §6 C2）。iPhone の実機での確認は済んでいないので、iOS と Android の比較は暫定の扱いです（D8）。Linux の GCC で測ったスコアはスマホのスコアと比べないでください。

## 計測の内訳と診断モード（切り分け用）

スコアの計算には使わない観測データを JSON に記録しています。
画面ではテストごとの「窓ごとの内訳を表示」から見られます。

- **「要約をコピー」**：切り分けに必要な情報を 1 窓 1 行にまとめたテキストです（JSON の `summary_parts`。`summary_text` は全パートをつないだもの）。貼り付けが 10,000 文字で切れたことがあるため、v0.2.1 から **1 つ 8,000 バイト（UTF-8）以内のパートに分け、パートごとにコピーボタンを出します**。各パートの先頭に「`… | run <開始時刻> | part 1/2`」、最後に「`END part 1/2 chars=…`」の行があり、END の行がなければ途中で切れています。端末の状態（`cond`）は先頭で 1 回だけ全項目を出し、各テストでは変わった項目だけを出します。基準値の計算に要る値（`npu` = 1 単位あたりの時間、窓ごとの単位数）は丸めずに整数で出します。**結果を共有するときは基本的にこちらを使ってください。**
- 「JSON をコピー」「共有」：JSON 全体です。診断モードでは数十KBになるので、チャットに貼ると切れることがあります。

### 常に記録するもの（採用した回。`tests[]` の直下）

| フィールド | 内容 |
|---|---|
| `windows[]` | 窓ごとの `units`（全ワーカーの単位数）、`ns_per_unit`、`units_per_sec`。`workers[]` にワーカーごとの `units`、`ns`（その窓の実時間）、`cpus`（単位の開始時に見た CPU 番号）、`unit_ns_min` / `unit_ns_max`（いちばん短い / 長い 1 単位） |
| `workers[]` | ワーカーごとの `ghz_before` / `ghz_after`：6 つの窓の直前・直後に推定した**実効クロック**（GHz） |
| `cpu_khz_before` / `cpu_khz_after` | 計測の直前・直後の各コアの周波数（OS の報告値、kHz） |
| `cpu_cap_khz` | 計測直前の各コアの**周波数上限**（`scaling_max_freq`）。発熱や省電力でこの上限が下げられると、性能が頭打ちになる |
| `check_ghz`, `check_mean_ghz`, `wait_ms`, `recovered`, `recheck_budget_exhausted` | ピーク段階の回復待ち：確認ごとのクロック（スレッドごとの推定値の最大。`check_mean_ghz` は記録だけの平均）、待った時間、回復したか、合計の上限で打ち切ったか |
| `attempt_log[]` | すべての回（採用しなかった回を含む）の、待ち・確認の値・ばらつき・本計測の窓の値・タッチの数 |
| `tests[].conditions_before` / `conditions_after` | テスト開始時・終了時の端末の状態（下記） |
| `cpu_topology` | 各コアの最大周波数、`cpu_capacity`、L2/L3 キャッシュのサイズと共有範囲（iOS は `perf_levels`） |

- マルチのテストでは、コアより多いスレッドが動く端末があります（HONOR 端末は 8 本が 6 コア）。そのとき `unit_ns_max` には順番待ちの時間が入ります。1 単位そのものの長さは、診断モードのクラスタ別の計測（`max_ms_per_unit`）で見ます。
- **実効クロックの推定**：1サイクルで終わる整数加算を、前の結果に依存させて（並列に実行できないように）連続実行し、その時間から求めます。OS の権限が不要なので、Android と iOS で同じ方法を使えます。計測時間には含めません。
  - 加算は**レジスタ同士**で行います。即値の加算だと、一部の CPU（Intel Golden Cove 以降など）はリネーム段で命令を消してしまい、実際の5倍以上のクロックに見えるためです（開発環境で確認済み）。
- **OS 報告の周波数**：Android / Linux は sysfs の `scaling_cur_freq` から読みます。SELinux で拒否される端末や iOS では空配列になります。
- CPU 番号は Android / Linux では `sched_getcpu()` で取得します。iOS では取得できないので -1 または空になります。
- **端末の状態**（`conditions_*`）は各 OS の公式 API で取得します。
  - Android：`PowerManager` の `thermal_status`（NONE が通常）・`thermal_headroom_10s`（1.0 で発熱による制限が始まる目安）・`power_save`、電池の `battery_temp_c`・`battery_level`・`charging`
  - iOS：`ProcessInfo` の `thermal_state`（nominal が通常）・`low_power`

### 実機データからわかったこと（HONOR Magic7 RSR / Snapdragon 8 Elite、v0.1.x の診断より）

v0.2.0 の 2 段階計測は、この結果をもとに設計しました。

- **メーカーの電力制御による 3 つの状態**（Android の発熱 API は終始 `NONE` のままで、この切り替えを表しません）
  - **S1**：プライムコア（cpu6・7）が 4.32GHz。数百 ms 単位で付いたり切れたりし、出ない回もあります。
  - **S2**：プライム 3.07GHz、パフォーマンスコア（cpu0〜5）2.75GHz。計測を始めたときは、毎回この状態か S1 でした。
  - **S3**：プライムコアを休止させ、パフォーマンスコアを 2.23GHz に制限。全コア負荷を約 1.1〜1.5 秒続けると入り、その後 4 秒休んでも 30 秒以上続きました。この間は、プライムコアにスレッドを固定しても OS に無視されます。
- **シングルスレッドのばらつき**（110ms と 147ms）は、S1 か S2 かの違いでした。同じ状態の中では、ばらつきは 0.2% 程度でした。
- **パフォーマンスコアの浮動小数点性能は、1 クロックあたりでプライムコアの約半分**（4.21 → 約 2.1 FLOP/cycle）でした。整数はほぼ同じ（約 0.97 倍）です。
  - コア同士の取り合いや、メモリ帯域が原因ではありませんでした。クラスタ内で 6 スレッドにしても性能低下は 5% 以内で、行列サイズを 46MB まで大きくしてもマルチの伸びはほぼ一定でした。
  - v0.1 で「MT Float が ST Float より低い」と見えたのは、この特性に加えて、MT 行列積が毎回直前の MT 篩のせいで S3 で測られていたためです。
- 実効クロックの推定値は、時間の比と一致しました（1.33 倍）。OS が報告する周波数（1.41 倍）より、実際の性能をよく表しています。

### 診断モード（スイッチでオン、スコアには含めない）

スコア対象のテスト（ピーク・持続）の後に、次の計測を追加で行います（1分程度）。v0.3.0 から、どの計測も固定時間方式の単位（`TimedKernel`）で動きます。

- **ブーストの持続**（`diagnostics.boost`）：1秒・4秒休ませた後、1コアに2秒間連続で負荷をかけ、作業単位ごとの実効クロックと実行 CPU を記録します。休止でブーストが回復するか、何秒続くかを確認するためのものです。
- **状態を確かめるクロックの比較**（`diagnostics.clock_probe`、v0.2.1〜）：ピーク段階の回復の確認と同じ「2秒休んで全コアに100msの負荷」を12回行い、1 回の負荷から次の値を並べて記録します（`docs/DESIGN.md` §5.5、§6 V22）。ここで測った値は判定に使いません。
  - 平均（`current`）：各スレッドが負荷の直後に短く推定した値の平均。v0.3.x までの判定の求め方です。
  - (a)（`current_max`）：同じ推定値の最大。v0.4.0 からの判定の求め方です。
  - 候補 (b)（`inload`、v0.2.2〜）：全スレッドが負荷を続けたまま、負荷の開始から 85ms の同じ時刻に推定した値の平均（`inload_at_ms`。最小と最大も記録します）。
  - 要約の `probe` の集計の行に、平均、(a)、(b)、(b) の最大のそれぞれについて、12 個の平均と幅（(最大 − 最小) ÷ 平均）を出します。v0.2.1 の案（負荷の後半 50ms に回した加算の数から求める `counted`）は、実機で幅が広がったので v0.2.2 で消しました。
- **コアの種類ごとの性能**（`diagnostics.clusters`）：同じ capacity・最大周波数のコア群（クラスタ）ごとに、篩（`sieve` = 上限 4000 万の 1 回、`sieve1m` = 上限 100 万の 1 回）と行列積（`matmul128` = n=128 の 1 回、キャッシュに収まるサイズ。`matmul576p` = n=576 の 1/81 の片）を測ります。1スレッドの場合と、クラスタの全コアに1スレッドずつ載せた場合の両方です。`sieve1m` と `matmul576p` はスコア対象の単位で、単位の大きさの規則（最も遅いコアで 10 ms 以下）を確かめるための計測です（`docs/DESIGN.md` §6 V21）。`matmul576p` は、行列積 1 回ぶん（81 片）のウォームアップの後に 3 回ぶん（243 片）を測ります。`sieve` と `matmul128` は v0.2.x と同じ処理で、ビルドの間の比較（§6 V24）に使います（v0.4.0 からは新しいカーネルで測るので、v0.3.x 以前の値とは機械語が違います）。v0.4.0 から、篩の変種 `sieve1m@0`、`sieve1m@16`、`sieve1m@32`、`sieve1m@48`（`sieve1m` と同じ処理で、最内ループの位置だけを 0〜48 バイトずらしたもの）も測ります。同じビルドの中で、ループの位置によって速さが変わるかを見るためです（§6 V24）。
  - いちばん長かった 1 単位（`max_ms_per_unit`。要約では `max`）も出します。`matmul576p` では片の最大時間です（v0.3.0〜。v0.2.x の `matmul576` = n=576 の 1 回は、`matmul576p` に置き換えました）。
  - 結果は **1単位あたりのサイクル数（Mcycles/unit = ms × 負荷中の GHz）** と **1サイクルあたりの FLOP 数** で出します。こうするとクロック状態の違いに左右されず、コアの種類どうしを比べられます。
  - スレッドをコアに固定（`sched_setaffinity`）するのは Android / Linux の**診断のときだけ**です。スコア対象のテストでは固定しません。iOS は固定できないので、全コアをまとめて固定なしで測ります。
- **負荷中のクロック**（`ghz_load_avg` / `ghz_load_max`）：診断の計測では、作業単位の合間に5msごとに約15µsの短いクロック推定を挟み、負荷をかけている最中の実効クロックを記録します。

- **行列サイズの掃引**（`diagnostics.matmul_sweep`）：n = 64〜768 について、シングルとマルチの GFLOPS と作業領域の大きさ（WS）を測ります。v0.3.0 から、行列積の片（n の 1/(n/64)^2）を 200ms の窓（ウォームアップ 1 + 本計測 3）で測り、本計測の窓のスループットの中央値から GFLOPS を出します。
  WS が L2 キャッシュ（`cpu_topology.caches`）を超えたところで性能が落ちるかどうかで、キャッシュやメモリ帯域が原因かを判別できます。
- **周波数の定期記録**（`diagnostics.freq_samples`）：計測中、100ms ごとに各コアの周波数を記録します（Android / Linux のみ）。
  `tests[].t_start_ms`（負荷の開始）と同じ時間軸なので、どの計測の最中に周波数が下がったかを対応づけられます。

CLI でも `mobilebench_cli --diagnostics` で同じ計測ができます。

## GitHub Actions

| ワークフロー | 実行条件 | 内容 |
|---|---|---|
| `core-test.yml` | `core/`、`docs/measurements/tools/`、`.github/scripts/` の変更 | Ubuntu 上で GCC と clang の両方でビルドし、ユニットテストと全テストの実行（チェックサム確認）を行う。3 か所のバージョンの一致を検査する。`analyze_summary.py` に保存済みの記録と CLI の要約を読ませる（0.2.1 の記録と CLI の要約は `--strict`） |
| `android.yml` | `android/`、`core/`、`.github/scripts/` の変更、手動 | バージョンの一致と JNI の宣言（関数名・シグネチャ）を検査し、デバッグ APK をビルドして Artifacts に `MobileBench-debug-apk` としてアップロード（30 日保持）。CLI の JSON を Kotlin のパーサに読ませるユニットテストを実行し、カーネルの関数とループの位置（64 と 4096 で割った余り）と、`.so` の読み込み区画の境界（`PT_LOAD` の `Align`）を `kernel-layout` として上げる（90 日保持）。v0.4.0 から、カーネルの関数が 4096 バイト境界にない、外への呼び出しがある、篩の変種の位置がずれていない、`PT_LOAD` の境界が 16 KiB 未満、のどれかなら失敗する（`kernel_layout.py --check`） |
| `ios.yml` | `ios/`、`core/` の変更、手動 | ランナーは `macos-26`、Xcode 26.6（ビルド 17F113）を選び、違う版なら失敗する。バージョンの一致を検査し、Apple clang で core のユニットテスト → CLI の JSON を Swift のパーサに読ませる → XcodeGen → 署名なしでシミュレータ向けにビルド → ビルドのログで core のフラグ（`-O2` だけ、`-ffp-contract=on`、`MB_FLAGS_PROFILE=2`、arm64 向けは `-mcpu=generic -mfix-cortex-a53-835769`）を検査（`check_ios_flags.py`。違えば失敗） |
| `kernel-compare.yml` | `core/`、`ios/project.yml`、`android/app/src/main/cpp/`、自身と使うスクリプトの変更、手動 | `docs/DESIGN.md` §6 の C1〜C3。NDK のツールチェーンで `libmobilebench_jni.so` を、Xcode 26.6 で署名なしの実機向け（`iphoneos`、Release）をビルドし、カーネルの最内ループの命令の並びを比べる（`compare_kernels.py`）。両方のコンパイラの既定の対象 CPU を記録する。v0.4.0 から、スコア対象のカーネルの最内ループか関数全体の命令の並びに差がある(関数全体の一致は、速度比 3% 以内の判定の代わり。`docs/DESIGN.md` D8)、カーネルの関数が 4096 バイト境界にない、外への呼び出しがある、スカラーのカーネルがベクトル化された、カーネルのソースのコンパイルで警告が出た、のどれかなら失敗する（篩の変種は報告だけ）。macOS のランナーで、カーネルをアプリと同じフラグで Apple clang と LLVM 18 系の clang で作り、交互に 60 回ずつ動かして速度比（中央値と最小値）を出す（`core/tools/kernel_ratio.cpp`。速度比は報告だけ）。結果は成果物 `kernel-compare`、`kernel-ratio` と実行の Summary（90 日保持） |
| `kernel-layout.yml` | 手動 | 一度だけの比較（`docs/DESIGN.md` §6 C8。済み）。build 12 と build 15 のコミットをビルドし直し、実機で使った APK の `.so` と比べる。比べる APK の成果物が期限で消えたので、今は手動で動かしても失敗する |

どれも、Actions タブでワークフローを選んで「Run workflow」を押せば手動でも実行できます（`main` に入っているワークフローに限る）。

### 開発環境についての注意

この構成は「Android SDK や Xcode がない環境で書き、検証は Actions で行う」前提です。
- core：Linux 上で CMake / CTest を使ってビルド・テストできます。
  ```bash
  cmake -S core -B build && cmake --build build --parallel && ctest --test-dir build --output-on-failure
  ./build/mobilebench_cli          # JSON を出力 (開始待ち 10 秒を含む。--start-wait-ms N で縮められる。確認用)
  ```
- Android / iOS：ビルドできるかは Actions の結果で確認します。

## APK のダウンロードからインストールまで（Android）

スマホだけで完結する手順です。

### 1. APK をダウンロードする

1. スマホの**ブラウザ**（Chrome など）で GitHub にログインし、このリポジトリを開きます。
   - GitHub の公式アプリでは Artifacts をダウンロードできないことがあるため、ブラウザを使ってください。
   - Artifacts のダウンロードにはログインが必要です。
2. 上部の **Actions** タブ → 左の一覧（スマホでは「All workflows」のメニュー）から **Android** を選びます。
3. 一覧から、緑のチェック ✅ が付いている最新の実行を開きます。
   - 実行がない、または古い場合は「Run workflow」→「Run workflow」で手動実行し、数分待ちます。
4. ページ下部の **Artifacts** 欄にある **MobileBench-debug-apk** をタップします。zip ファイルがダウンロードされます。
   - Artifacts 欄が見つからないときは、ブラウザのメニューで「PC 版サイト」をオンにすると表示されます。

### 2. zip を展開する

1. 「Files by Google」などのファイルアプリで「ダウンロード」フォルダを開きます。
2. `MobileBench-debug-apk.zip` をタップして **展開（解凍）** します。
3. 中に `MobileBench-debug-b<ビルド番号>-<コミットID先頭7文字>.apk` が入っています。

### 3. インストールする

1. `.apk` ファイルをタップします。
2. 「このソースからのアプリはインストールできません」と表示されたら **設定** → **この提供元のアプリを許可** をオンにして戻ります。
   （許可が必要なのは、APK を開いたアプリ＝ファイルアプリやブラウザです。後から「設定 → アプリ → 特別なアプリアクセス → 不明なアプリのインストール」でオフに戻せます。）
3. **インストール** をタップします。
   - Google Play プロテクトの警告が出た場合は「詳細」→「このままインストール」を選びます（自分でビルドした未登録のアプリなので出る警告です）。
4. ホーム画面またはアプリ一覧の **MobileBench** を開き、**計測開始** を押します。

### 更新するとき・ビルド番号

`versionCode`（ビルド番号）は GitHub Actions の **Android ワークフローの実行番号**（`GITHUB_RUN_NUMBER`）から自動で決まり、ビルドのたびに増えます。
アプリ上部に `アプリ 0.1.1 (build 12 · 1b8ba08)` のように表示され、結果 JSON の `device.app_build` にも記録されます。
ローカルでビルドした場合は `build 1 · local` になります。

> 注意：実行番号はワークフローごとに数えられます。`android.yml` のファイル名を変えると番号が 1 から数え直しになり、インストール済みのものより古い番号になってしまうため、上書きインストールできなくなります。


同じ手順で新しい APK をダウンロードし、そのままインストールすれば上書き更新されます。
APK はリポジトリ内の固定デバッグ鍵（`android/app/debug.keystore`）で署名しているので、
アンインストールは不要です（この鍵はデバッグ専用です。Play ストア配布用には使わないでください）。

### 計測のコツ

- 充電中、本体が熱い状態、省電力モードではスコアが下がることがあります。
- 対応 ABI は `arm64-v8a`（実機）と `x86_64`（エミュレータ）です。32bit のみの端末には対応していません。

## iOS について

- 現在は Actions の macOS ランナーで「署名なしでシミュレータ向けビルドが通ること」を確認しています。`kernel-compare.yml` は、カーネルの機械語を見るために、署名なしで実機向け（`iphoneos`）にもビルドします（インストールや配布はできません）。
- 実機で動かすには Apple Developer Program への登録（または無料の個人チームでの署名）と、署名用の証明書・プロファイルを Actions のシークレットに登録する作業が必要です。登録後に `ios.yml` へ実機用（`-sdk iphoneos`）のジョブを追加する予定です。
- Xcode プロジェクトは `ios/project.yml` から XcodeGen で生成するので、`.xcodeproj` はリポジトリに含めていません。

## テストの追加方法（Phase 2 以降）

1. `core/src/tests/` に処理単位を追加します。CPU 系は `mb::detail::TimedKernel`（`timed_kernels.h`）として書き、`TimedUnitTest` に載せます。計測するループは `core/src/kernels/` に、標準ライブラリに依存しない関数として置き（`kernel_attrs.h` の属性とループの指定を付ける）、CI の検査（`kernel_layout.py`、`compare_kernels.py`）の一覧に名前を足します。
   - `prepare()`：計測対象外の準備（作業領域の確保、入力の生成）
   - `begin()` / `run_unit()`：計測対象。`run_unit()` が 1 単位。照合できるまとまりが完成したら、その場で照合する（メモリを確保しない）
   - `finish()`：計測の外で、途中のまとまりを完成させて照合する
   - 単位は、最も遅いコアで窓の 1/20 以下、最も速いコアで 100 µs 以上の大きさにする（`docs/DESIGN.md` §4-Q5）
   - 別の形のテストは `mb::BenchmarkTest::run_windows` を直接実装する
2. `core/include/mobilebench/reference_times.h` に基準値（1 単位あたりの時間）を追加します。
3. `core/src/registry.cpp` に 1 行追加します（`category` と窓の長さ `window_ms` を含む）。
4. `core/CMakeLists.txt` の `add_library` にソースを追加します（iOS は `core/src` 以下を自動で取り込みます）。
5. `version.h` のバージョンを上げます。

UI は JSON の `tests` 配列を表示しているだけなので、変更は不要です。

予定している拡張と、その置き場所（`docs/DESIGN.md` §4-Q4、§8）：

| 予定 | 方針 |
|---|---|
| メモリ帯域（`mem.single.copy`、`mem.multi.copy`。フェーズ 4） | キャッシュより十分大きいバッファのコピー。`setup()` でバッファを確保してページを割り当て済みにしておく。分野別スコア（重み CPU シングル 3:CPU マルチ 3:GPU 3:メモリ 1）と一緒に入れる |
| GPU（`gpu.fill`、`gpu.geom`、`gpu.compute`。フェーズ 5） | Android は Vulkan、iOS は Metal。画面に出さないオフスクリーン描画で測る。Android を先に作る |
| ストレージ順次読み書き | 総合スコアには入れない（OS で意味が揃いにくい）。測るとしても参考値に留める |
| 長時間モード（フェーズ 6） | 任意実行で、総合スコアには入れない。ピークと持続は別スコアのまま |

## 基準値の差し替え方

現在の `reference_times.h` の値は、開発用 Linux コンテナ（x86_64、論理 4 コア、GCC 13.3.0）で
v0.3.0 の CLI を 3 回実行して測った**暫定値**です（その環境でスコアが約 1000 になります）。基準機（Nothing Phone (1)）の実測値に替えるのはフェーズ 3 です（`docs/DESIGN.md` D2）：

1. 基準機でアプリを実行し、「ピーク」段階の各テストの `median_ns_per_unit` を控えます（要約の `npu`。「要約をコピー」で確認できます）。
2. `core/include/mobilebench/reference_times.h` の値を差し替えます（推定や換算ではなく、実測の値を使います）。
3. `core/include/mobilebench/version.h` の `kBenchmarkVersion` を上げます（スコアは同じバージョン同士でしか比較できません）。
