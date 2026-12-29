# 実機の記録

実機で取った「要約をコピー」のテキストを、受け取ったままの形で置く場所。
分析の結果と、そこから決めたことは `docs/DESIGN.md`(§1.7 以降)に書く。

- ここの値は**基準値ではない**。基準値の生データは `docs/reference/<benchmark_version>/` に置く(`docs/DESIGN.md` の D2)。
- ディレクトリ名は `<受け取った日>-<端末>` にする。
- テキストは書き換えない。途中で切れていたら、切れたまま置き、そのことを下の表に書く。
- 0.2.1 以降の要約はパートに分かれている(`docs/DESIGN.md` §5.6)。パートごとに `run1-part1.txt`、`run1-part2.txt` のように保存する。各パートの最後の行が `END part i/n chars=…` であることを確かめ、欠けたパートがあれば下の表に書く。
- 0.3.0 の実機の確認(`docs/PHASE1_PLAN.md` P5.2)からは、回の名前をファイル名の頭に付ける。段階 1 は `s1-run<回>-part<i>.txt`、段階 2 は `s2-run<2 桁の回>-part<i>.txt`、PR-B の確認は `b1-touch-part<i>.txt` のように `b<番号>-<内容>-part<i>.txt` にする。

## 一覧

| ディレクトリ | 端末 | アプリ | 内容 | 欠け |
|---|---|---|---|---|
| `2026-11-12-nothing-phone-1/` | Nothing Phone (1)(A063、SM7325、Android 15) | 0.2.0 build 12(`8145938`) | 診断モードをオンにして、続けて 2 回実行(`run1.txt`、`run2.txt`) | どちらも 10,000 文字で切れている。行列サイズ掃引の表(`run1.txt` は全行、`run2.txt` は 2 行目以降)と、周波数の最小・最大の行がない |
| `2026-11-15-nothing-phone-1/` | Nothing Phone (1)(A063、SM7325、Android 15、OS のビルド V3.2-260416-1140) | 0.2.1 build 15(`7dcf4a1`) | 診断モードをオンにして、続けて 2 回実行(`run1-part1.txt`、`run1-part2.txt`、`run2-part1.txt`、`run2-part2.txt`) | なし。4 パートとも終端の行があり、文字数が一致 |
| `2026-11-15-honor-magic7-rsr/` | HONOR 端末(8 Elite 搭載機。型番の報告値 PTP-AN20、SM8750、Android 17、OS のビルド PTP-AN20 11.0.0.117(SP2C00E117R102P1)) | 0.2.1 build 15(`7dcf4a1`) | 診断モードをオンにして 2 回実行(約 3 時間あけた。ファイル名は上と同じ形)。性能モードは 2 回とも「標準」。2 回目の実行中、画面には触れていない | なし。4 パートとも終端の行があり、文字数が一致 |
| `2026-11-17-kernel-layout/` | なし(CI の出力。要約ではない) | 0.2.0 build 12(`8145938`)、0.2.1 build 15(`7dcf4a1`) | `kernel-layout.yml` の実行 `43984178710` の成果物 `kernel-layout-build12-build15` の中のテキストを、そのまま置いた。2 つのコミットを CI でビルドし直した `libmobilebench_jni.so`(arm64-v8a)と、実機で使った APK(Android の実行 `42952127373`、`43670028049`)の `.so` の比較と、カーネルの関数とループの位置、逆アセンブル(`docs/DESIGN.md` §6 C8)。`analyze_summary.py` には読ませない | なし |
| `2026-12-09-nothing-phone-1/` | Nothing Phone (1)(A063、SM7325、Android 15、OS のビルド V3.2-260618-1045。2026-11-15 の V3.2-260416-1140 から変わっている) | 0.3.0 build 40(`3268732`) | `docs/PHASE1_PLAN.md` P5.2 の手順の 16 ファイル。段階 1(診断オンで 2 回。`s1-run1-part1.txt`、`s1-run1-part2.txt`、`s1-run2-part1.txt`、`s1-run2-part2.txt`)、PR-B の確認の B-1(計測中に 3 回タッチ。`b1-touch-part1.txt`)と B-2(ホームへ戻る。`b2-home-part1.txt`)、段階 2(診断オフで 10 回。触れない。`s2-run01-part1.txt`〜`s2-run10-part1.txt`)。B-3、B-4(任意)は行っていない。条件は `docs/DESIGN.md` §1.9 | なし。16 パートとも終端の行があり、文字数が一致 |
| `2026-12-09-honor-magic7-rsr/` | HONOR Magic7 RSR(8 Elite 搭載機。型番の報告値 PTP-AN20、SM8750、Android 17、OS のビルド PTP-AN20 11.0.0.117(SP2C00E117R102P1)。2026-12-14 まで第 2 の端末だった) | 0.3.0 build 40(`3268732`) | 段階 1 の 2 回(`s1-run1-part1.txt`、`s1-run2-part1.txt`)と B-1(`b1-touch-part1.txt`)。ファイル名の付け方は上と同じ。段階 2 と B-2 は行っていない(第 2 の端末を替えたため。`docs/DESIGN.md` D1) | 段階 1 の 2 回は、パート 2/2 を受け取っていない(診断のクラスタ別の計測の cpu0〜5 の分、行列サイズ掃引の表、周波数の最小・最大の行がない)。受け取ったパート 1/2 と B-1 は、終端の行があり、文字数が一致 |
| `2026-12-15-honor-win-rt/` | HONOR WIN RT(8 Elite 搭載機。型番の報告値 AAK-AN00、SM8750、冷却ファン内蔵、Android 17、OS のビルド AAK-AN00 11.0.0.117(SP3C00E117R102P2)。2026-12-14 から第 2 の端末) | 0.3.0 build 40(`3268732`) | 構成とファイル名は `2026-12-09-nothing-phone-1/` と同じ(16 ファイル)。性能モードは「標準」、冷却ファンはオンにしていない(既定のまま)。段階 2 の 2 回目は、1 回目の結果が出てから約 2 分で始めた(3 分以上あける規則より短い) | なし。16 パートとも終端の行があり、文字数が一致 |

## 道具

`tools/` のスクリプトは Python 3 の標準ライブラリだけで動く。

```bash
# 要約から、テストごとの時間、busy の最小 ÷ 経過時間、全コアのクロック推定のばらつきなどを出す
python3 -I docs/measurements/tools/analyze_summary.py docs/measurements/2026-11-12-nothing-phone-1/run1.txt docs/measurements/2026-11-12-nothing-phone-1/run2.txt

# 固定仕事量方式と固定時間方式の誤差のシミュレーション(docs/DESIGN.md §1.6(b) の表の元)
python3 -I docs/measurements/tools/simulate_units.py

# コアより多いワーカーが動くとき(8 本が 6 コア)の、窓の数え方の誤差の見積もり(docs/PHASE1_PLAN.md P7 の PR-D。約 25 秒)
python3 -I docs/measurements/tools/simulate_oversubscription.py
```

`analyze_summary.py` は、0.2.1 以降のパートに分けた要約と、0.2.0 の 1 本の要約の両方を読む(書式は `core/src/summary.cpp`)。パートは、別々のファイルでも 1 つのファイルに続けたものでもよい。同じ実行のパートを見出しでまとめ、欠けたパート、終端の行がないパート、文字数の合わないパートを `!!` で報告する。0.2.1 の診断モードの要約からは、クラスタ別の単位の案(§6 V21)と、状態を確かめるクロックの 2 つの求め方の比較(§6 V22)も出す。0.3.0(固定時間方式)の要約からは、テストごとの窓の単位数と 1 単位あたりの時間、窓を追った傾向(§6 V4)、ウォームアップの窓と本計測の窓の CPU(V15)、採用しなかった回、開始のタッチ直後のクロックと基準クロックの比と「回復せず」の数(V5 (d))、片の最大時間(V21)を出す。0.3.0 以降の要約からは、回復の確認の値 ÷ 基準クロックの最小と 0.96 未満の数、事前負荷の時間(`docs/PHASE2_PLAN.md` M1)も出す。0.4.0 から、状態の判定のクロックはワーカーごとの推定値の最大である(要約の `clock` の行の `max-worker`。0.3.x までは平均で `all-core`)。求め方の違う版の値は、まとめでも分けて出す。3 回以上の実行を渡すと、テストと段階ごとのスコアの変動係数(V14。「回復せず」の回を除いた値も)を出す。書式を変えたら、こちらも直す。

解釈できない行は `??` を付けて出す。`--strict` を付けると、`!!` の問題、テストが 1 本も読めない実行、解釈できない行のどれかがあれば、終了コード 1 で終わる。CI(`core-test.yml`)は、0.2.1 の記録、0.3.0 の基準機と HONOR WIN RT の記録、CLI の要約を `--strict` で、0.2.0 の記録(途中で切れている)と 0.3.0 の HONOR Magic7 RSR の記録(パート 2/2 が欠けている)を `--strict` なしで読ませる。0.3.0 の記録は、回ごとに別の実行として読ませる(`*-part*.txt`)。記録のディレクトリを足したら、`core-test.yml` の「Analyze saved device records」にも足す。

```bash
python3 -I docs/measurements/tools/analyze_summary.py docs/measurements/<日付>-<端末>/run1-part*.txt

# 0.3.0 の段階 2 の 10 回の、スコアの変動係数 (V14)
python3 -I docs/measurements/tools/analyze_summary.py docs/measurements/2026-12-15-honor-win-rt/s2-run*.txt
```
