# MobileBench — Claude Code 用ルール

iOS と Android の端末性能を、同じ数値の基準で比べるベンチマークアプリ。
**最優先: OS や GPU API が違っても、スコアが同じ意味を持つこと。** 迷ったらこれで判断する。

根拠、検討した選択肢、実機で確かめる項目、ロードマップは `docs/DESIGN.md` にある。
`README.md` と食い違う場合は、本ファイルと `docs/DESIGN.md` を優先する。

## 主要ディレクトリ

- `core/` 計測ロジック(C++17)。Android / iOS / Linux で同一ソース
  - `include/mobilebench/` 公開 API。`runner.h`(`mb::Runner`、`RunPolicy`)、`benchmark_test.h`(`mb::BenchmarkTest`)、`result.h`、`reference_times.h`(基準値)、`version.h`、`build_profile.h`
  - `src/runner.cpp` 計測手順 / `src/registry.cpp` 既定スイート / `src/window_recorder.h` 窓の数え方 / `src/kernels/` 計測するカーネルの関数(標準ライブラリに依存しない。属性とループの指定は `kernel_attrs.h`。0.4.0)/ `src/tests/` テスト本体(`timed_kernels.*` 固定時間方式の単位、`timed_unit_test.h` 窓を続けて測るテスト)/ `src/platform.*` OS 依存処理
  - `tests/` ユニットテスト(`mini_test.h`)/ `tools/cli_main.cpp` CLI / `cmake/MobileBenchFlags.cmake` コンパイルフラグ
- `android/` Kotlin + Jetpack Compose。`app/src/main/cpp/jni_bridge.cpp` が core を呼ぶ(`libmobilebench_jni.so`)
- `ios/` SwiftUI + Objective-C++ ブリッジ。`project.yml`(XcodeGen)から Xcode プロジェクトを生成する
- `.github/workflows/` `core-test.yml` / `android.yml`(デバッグ APK)/ `ios.yml`(シミュレータ向けビルド)
- `docs/measurements/` 実機で取った要約テキストの記録と、解析スクリプト(`tools/`)。基準値ではない

## ビルドとテスト

```bash
cmake -S core -B build && cmake --build build --parallel
ctest --test-dir build --output-on-failure        # 約 1 分強
./build/tests/mobilebench_tests <テスト名の一部>    # ユニットテストを絞って実行
./build/mobilebench_cli --only cpu.single.sieve   # 1 テストだけ計測して JSON を出力 (開始待ち 10 秒を含む)
./build/mobilebench_cli --only cpu.single.sieve --start-wait-ms 100   # 開始待ちを縮める (確認用。正式な手順は既定値)
```

- core を変更したら、コミット前に上の `ctest` を通す。
- Android / iOS はこの環境ではビルドできない。push 後に GitHub Actions の結果で確認する。
- CI は、3 か所のバージョンの一致(`.github/scripts/check_versions.py`)、JNI の宣言(`check_jni.py`)、CLI の JSON を Kotlin と Swift のパーサに読ませる検査、`analyze_summary.py --strict` を行う。版、JNI、JSON の形、要約の書式を変えたら、push の前に手元で該当するスクリプトを実行する。
- Android の CI は、カーネルの関数とループの位置(`kernel_layout.py`)を成果物 `kernel-layout` に出す(`docs/DESIGN.md` §6 C8)。iOS の CI は Xcode 26.6(17F113)に固定してあり、イメージの版が変わると失敗する。iOS の CI は、ビルドのログで core のフラグも検査する(`check_ios_flags.py`)。
- `kernel-compare.yml` は、カーネルの最内ループの命令の並びを Android と iOS の実機向けで比べ(C2)、macOS で Apple clang と LLVM 18 系の clang の速度比を出す(C3)。0.4.0 から、スコア対象のカーネルの命令の並び(最内ループと関数全体)が違う、カーネルの関数が 4096 バイト境界にない、外への呼び出しがある、スカラーのカーネルがベクトル化された、カーネルのソースで警告が出た、のどれかなら失敗する(C2、C4)。関数全体の一致は、C3(速度比 3% 以内)の判定の代わりである(2026-12-17 の依頼者の決定。D8)。速度比は参考として出すだけ。Android の CI も、`kernel_layout.py --check` でカーネルの位置と `PT_LOAD` の 16 KiB を検査する。
- 実機の結果は、アプリの「要約をコピー」のテキストで受け取る(JSON 全体はチャットで途切れる)。
  - 貼り付けは 1 回 10,000 文字で切れる。0.2.1 から、要約は core が 8,000 バイト(UTF-8)以内のパートに分ける(`docs/DESIGN.md` §5.6)。全パートを受け取り、各パートの終端の行(`END part i/n chars=…`)で欠けがないことを確かめる。0.2.0 の診断モードの要約は、末尾(行列サイズ掃引の表と周波数の行)が欠けている。
  - 受け取った要約は、書き換えずに `docs/measurements/<日付>-<端末>/` に保存する。数値は `docs/measurements/tools/analyze_summary.py` で取り出す(パートの欠けと切れも検査する)。
- x86_64、シミュレータ、エミュレータのスコアは動作確認用。実機のスコアと比べない。

## 決定事項(変更には依頼者の承認が必要)

番号は `docs/DESIGN.md` §3 と同じ。具体的な定義もそこにある。

- **D1 スコア**: 基準機は Nothing Phone (1)(Snapdragon 778G+。実機のコアは 2515 MHz × 1、2400 MHz × 3、1804 MHz × 4)で、各テスト 1000 点。スコア = 基準機の 1 単位あたりの時間 ÷ 計測した 1 単位あたりの時間 × 1000。
  総合スコアは、分野ごとにテストを幾何平均し、分野を重みつきで幾何平均する。重みは CPU シングル 3:CPU マルチ 3:GPU 3:メモリ 1。必須の分野がすべて有効なときだけ出す。
- **D2 基準値**: 基準機で測った結果を、定数としてコードに埋め込む(`reference_times.h`)。測るたびに第 2 の端末(8 Elite 搭載機の HONOR WIN RT)でも同じ手順で測り、結果を一緒に保存する。測るのは固定時間方式に移した後で、保存するのは要約テキスト(全パート)。LG 端末(Snapdragon 765G)は使用不可になり、参考端末から外した(2026-11-15)。
  - 第 2 の端末は、2026-12-14 に HONOR Magic7 RSR から HONOR WIN RT に替えた(Magic7 RSR は、操作のない状態で総合が基準機の約 1.08 倍しかないため。12 月 9 日までの記録は当時のものとして残す)。比を保つため、今後はずっと WIN RT で測り、OS は更新しない(更新したらビルド番号を記録する)。測るときは、性能モードを「標準」にし、冷却ファンはオンにしない(既定のまま)。
  - HONOR 端末が毎回「回復せず」になる場合の扱い(未決だった)は、K1 の結果で解消した(0.3.0 では、Magic7 RSR も WIN RT も「回復せず」は 0 本。`docs/DESIGN.md` §1.9 (4))。手順 2(警告が出た回を捨てる)の扱いは、フェーズ 3 の前に決める。
- **D3 計測方式**: 固定回数ではなく固定時間方式(一定時間内にこなせた処理単位数で数える)。
- **D4 GPU の描画**: 画面に出さないオフスクリーン描画で行い、リフレッシュレート上限を回避する。
- **D5 GPU の機能**: Vulkan 1.1 の範囲に収める(古い端末も対象にするため)。
- **D6 OS 固有の情報**: Android 専用の情報(CPU 周波数、クラスタ構成など)はスコア計算に使わず、参考値として JSON に記録する。
- **D7 版**: テスト内容を変更したら `benchmark_version` を上げ、基準値も測り直す。
- **D8 比較の扱い**: iOS と Android の比較は、コンパイラ差を確認できるまで暫定扱いとする。GPU テストは、出力の照合が両 OS の実機で通るまで暫定扱いとする。コンパイラ差の確認は、CI で、スコア対象のカーネルの最内ループと関数全体の命令の並びが両 OS で一致することとする(2026-12-17 に、速度比 3% 以内の条件から改めた)。
- **D9 メーカーの制御**: 特定メーカーの省電力制御(HONOR 端末のタッチ直後だけ高性能になる挙動など)に合わせて、テストの処理量を変えない。待機や判定の値も同じ扱いとする。ピークは操作のない状態で測り、タッチを計測の手順に組み込まない。

## 採用済みの方針(根拠と詳細は `docs/DESIGN.md` §4・§5)

- **GPU API**: Android は Vulkan、iOS は Metal。シェーダーは 1 本の GLSL から、SPIR-V と Metal 用をビルド時に生成する。MoltenVK は使わない。
- **CPU カーネル**: スカラーのループは自動ベクトル化を止める。SIMD を測る最内ループだけ NEON の組み込み関数で書く。指定はソース内に書き、生成コードの一致を CI で検査する。0.4.0 で実装した(`core/src/kernels/`。関数は 4096 バイト境界に置き、展開させない。計測区間で `memset` を使わない)。
- **テスト構成**: CPU 4 本に、`mem.single.copy`、`mem.multi.copy`、`gpu.fill`、`gpu.geom`、`gpu.compute` を足す。ストレージは総合に入れない。
- **処理単位**: 均質で、チェックサムを確かめられる大きさにする。最も遅いコアで窓の 1/20 以下、最も速いコアで 100 µs 以上。締切を過ぎたら実行中の単位を完了し、ワーカーごとの(完了数 ÷ 実時間)を合計する。
  - CPU の単位(基準機の実測で決めた初期値): 篩は上限 1,000,000。行列積は n=576 の 81 等分(基準機の遅いコアで 1 片 7.0〜7.1 ms。V21)。カーネルの機械語を変えたら測り直し、10 ms を超えたら 243 等分にする。
  - 窓は 200 ms × 5 とウォームアップ 200 ms。6 つの窓は止めずに続け、窓と窓の間でクロックの推定や進捗の通知をしない。
- **発熱**: ピークと持続は別スコアのままにし、1 つの数字に混ぜない。長時間モードは任意実行で、総合に入れない。
- **ピークの手順**(§5.5。数値は初期値): 開始のタッチのあと 10 秒待ってから基準クロックを測る。各テストの前に 2 秒休む。回復を待つのは、テストごとに 8 秒、ピーク段階の合計で 30 秒まで。戻らなければ「回復せず」と記録して測る。判定の値(95%、3%)は変えない。
- **信頼性**: 現行の安定判定(ばらつき 6%、測り直し 2 回)は、実機データなしに変えない。計測中に前面を離れたら無効にする。状態の判定に使う全コアのクロックは、0.4.0(フェーズ 2)で候補 (a)(ワーカーごとの推定値の最大)に替える(2026-12-16 の依頼者の決定。0.3.0 の診断で、幅が 6 回とも 2% 以内だった。§5.5、§6 V22)。0.3.x は現行の求め方のままにする。負荷の間の加算の量から求める案は、実機で幅が広がったので採用しない。
- **要約テキスト**(§5.6): core がパートに分けて作り、UI はパートごとのコピーボタンを出すだけにする。1 パートは 8,000 バイト(UTF-8。終端の行を含む)以内で、末尾に終端の行を入れる。
- **動かないテスト**: 状態(`unsupported` / `failed`)と理由を記録する。スコアは 0 ではなく値なし(`null`)にし、総合は出さない。
- **iOS**: `core/src` を Xcode で直接コンパイルする現行の構成を維持する。配布は TestFlight の方針だが、**Apple Developer Program の登録と iOS の実機検証は保留中**。
- **GPU の計測中表示**(§5.4): アニメーションはフレーム番号で進める。縮小画像を core から UI に渡して表示し、その間は計測の時計を止める。表示のあり・なしを切り替えられるようにする。基準値は「表示なし」で測り、「表示あり」は差が小さいと確認できるまで参考値とする。

## 決定に実装が追いついていない点(解消したらこの節から消す)

- 0.2.x(固定仕事量方式)のマルチのスコアは、基準機で、端末の状態が同じまま 24% 動いた(`docs/DESIGN.md` §1.7)。0.2.x のマルチのスコアと「不安定」の印を、端末の比較や状態の判断に使わない。0.2.0 と 0.2.1 の間でも、基準機の遅いコアの篩が約 3 割遅くなった。0.3.0 では 0.2.0 と同じ水準に戻ったが(142〜144 ms。基準機の OS のビルドも変わっていた)、原因は未確認のまま(対策はフェーズ 2)。ビルドの違うスコアを比べない。0.3.0 の固定時間方式は、受け入れ基準(V14)を基準機と HONOR WIN RT で満たした(2026-12-09、2026-12-15。`docs/DESIGN.md` §1.9 (1))。
- `reference_times.h` は開発用 x86_64 環境の暫定値(0.3.0 の CLI で測った「1 単位あたりの時間」)。基準機の実測値に替えるまで、スコアを基準機の基準として扱わない。
- 分野別の総合スコア、メモリテスト、GPU テスト、計測中表示、「暫定」の表示は未実装。iOS はシミュレータ向けビルドのみ。
- 状態の判定に使うクロックは現行の求め方のまま(0.3.0 の §5.5 の手順でも同じ)。V22 の実機の結果で候補 (a) を採ることに決まった(2026-12-16)が、入れるのは 0.4.0(フェーズ 2)である。それまで、診断モードは候補 (a)(b) を現行の値と並べて記録するだけで、判定には使わない。

## 守るべき制約

- 計測手順、スコア計算、JSON 生成は core だけに置く。Kotlin / Swift は core の JSON を表示するだけにする。
- OS 依存の処理は `core/src/platform.*` と各ブリッジに閉じ込める。テスト本体に OS 別の分岐を書かない。
- スコア対象のテストでは、スレッドをコアに固定しない(`pin_current_thread` は診断モード専用)。マルチスレッドのスレッド数は論理コア数。
- 片方の OS でしか取れない情報を、待機・安定・有効性の判定に使わない(端末の状態の判定には、両 OS 共通の実効クロック推定を使う)。
- すべてのテストはチェックサムで結果を検証する。全プラットフォームでビット単位に一致する入力にする。
- 計測区間の中で、メモリ確保、ログ出力、ファイル I/O、JNI / Objective-C の呼び出しをしない。
- コンパイルフラグは `core/cmake/MobileBenchFlags.cmake` と `ios/project.yml` の 2 か所で同じ内容にする。他の場所で最適化フラグを足さない。0.4.0(プロファイル 2)から、AArch64 だけ `-mcpu=generic -mfix-cortex-a53-835769` を足す(対象 CPU を両 OS でそろえ、NDK の既定の Cortex-A53 対策を iOS にも入れる。x86_64 には付けない)。
- 診断モードの計測はスコアに影響させない。
- JSON の形を変えたら `schema_version` を上げ、`BenchmarkResult.kt` と `BenchmarkResult.swift` を両方直す。小数は `JsonWriter::format_fixed` で出す。
- 要約テキストの書式(`core/src/summary.cpp`)を変えたら、`docs/measurements/tools/analyze_summary.py` も直す。
- コメントと文書は日本語、識別子と JSON のキーは英語で書く。

## バージョン

- `benchmark_version`(`core/include/mobilebench/version.h`)は、計測区間の処理、処理単位、計測手順、基準値、コンパイルフラグ、分野の重みのどれかを変えたら上げる。同じバージョン同士でしかスコアを比べない。
- 上げるときは、`android/app/build.gradle.kts` の `versionName`、`ios/project.yml` の `MARKETING_VERSION`、`version.h` の履歴コメントを同時に更新する。

## テストを追加する手順

1. `core/src/tests/` に処理単位を足す。CPU 系は `mb::detail::TimedKernel`(`timed_kernels.h`)として書き、`TimedUnitTest` に載せる(準備は `prepare()`、1 単位は `run_unit()`、照合はカーネルの中)。計測するループは `core/src/kernels/` に置き(標準ライブラリに依存しない関数。`kernel_attrs.h` の `MB_KERNEL_FN` とループの指定を付ける)、`kernel_layout.py` と `compare_kernels.py` の一覧に名前を足す。別の形にするときは `mb::BenchmarkTest::run_windows` を実装する。準備は `setup()` に置き、計測対象だけを計測区間に入れる。
2. `reference_times.h` に基準値(1 単位あたりの時間)を、`core/src/registry.cpp` に登録(`category` と `window_ms` を含む)を足す。`TestInfo.id` は一度決めたら変えない。
3. `core/CMakeLists.txt` の `add_library` にソースを足す(iOS は `core/src` 以下を自動で取り込む)。
4. `core/tests/` にユニットテストを足し、`benchmark_version` を上げる。

## 禁止事項

- 依頼者の指示がない push、PR の作成、`main` の変更。
- `docs/DESIGN.md` で「初期値」「案」とした数値や方針を、実機データや承認なしに確定として扱うこと。
- 保留中の作業(Apple Developer Program の登録、iOS の署名、TestFlight での配布)を、指示なしに進めること。
- 基準値を実測以外(推定、換算、他機種の値)で決めること。
- 署名用の秘密情報(証明書、プロビジョニングプロファイル、API キー)、`.xcodeproj`、ビルド生成物のコミット。
- `android/app/debug.keystore` の差し替えと、配布用の署名への利用(差し替えると上書き更新できなくなる)。
- `.github/workflows/android.yml` のファイル名の変更(ビルド番号が 1 に戻り、上書きインストールできなくなる)。
- 外部仕様(Vulkan、Metal、OS の挙動など)を、未確認のまま断定して書くこと。未確認なら「推測」と明記する。
