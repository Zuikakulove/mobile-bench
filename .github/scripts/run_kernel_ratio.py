#!/usr/bin/env python3
"""2 つのコンパイラで作った kernel_ratio の実行ファイルを交互に起動し、速度比を出す(docs/DESIGN.md §6 C3)。

core/tools/kernel_ratio.cpp を、カーネルのソースだけコンパイラを替えて作った 2 つの実行ファイル(A と B)を、
A B B A A B … の順に、それぞれ --rounds 回ずつ起動する(順番による偏りを打ち消すため)。
各起動は、篩と行列積の片の 1 単位あたりの時間を、5 つの窓の中央値と最小値で 1 行に出す。

出すもの(カーネルごと。比はどれも B ÷ A で、1 より大きければ B のほうが遅い):
  - 中央値の比: 起動ごとの「窓の中央値」の、--rounds 回の中央値どうしの比(PR-E と同じ値)
  - 最小値の比: 起動ごとの「窓の最小値」の、--rounds 回の最小値どうしの比(0.4.0 で足した。共有のランナーでは、
    ほかの処理との重なりは時間を延ばす向きにしか働かないので、最小値は重なりの少ない回の値に近づく)
  - 同じ実行ファイルの中のばらつき: A と B のそれぞれで、奇数番目と偶数番目の起動に分けて求めた同じ値の比
    (同じコンパイラどうしなので、本来は 1。1 から離れた分が、この計測で見分けられる差の目安になる)

参考の判定(docs/DESIGN.md §4-Q2 の目標「差 3% 以内」。docs/PHASE2_PLAN.md P7 の PR-F で決めた暫定の規則)。
2026-12-17 の依頼者の決定で、C3 の判定は「スコア対象のカーネルの関数全体の命令の並びが両 OS で一致すること」
(compare_kernels.py)に代えた。ここで出す判定は参考で、合否には使わない:
  最小値の比で判定する。同じ実行ファイルの中のばらつき(最小値。A と B の大きいほう)を u として、
    |比 - 1| + u <= 3%  なら「3% 以内」
    |比 - 1| - u >  3%  なら「3% を超える」
    どちらでもなければ「ばらつきのため判定できない」
  判定で失敗にはしない(報告だけ。P3.6 の PR-F)。

起動が失敗した、照合が合わなかった、出力が読めない、のどれかなら終了コード 1。

使い方:
  python3 -I run_kernel_ratio.py --a ./kr-apple --a-label "Apple clang" --b ./kr-llvm --b-label "LLVM 18" \\
      --rounds 60 --out ratio.txt
"""
import argparse
import re
import statistics
import subprocess

LINE_RE = re.compile(r"sieve_ns=([0-9.]+) matmul_ns=([0-9.]+) sieve_min_ns=([0-9.]+) matmul_min_ns=([0-9.]+) ok=1")
KERNELS = [("sieve", "篩(上限 100 万)"), ("matmul", "行列積の片(n=576 の 81 等分)")]
TARGET = 0.03  # docs/DESIGN.md §4-Q2 の目標(差 3% 以内)


def run_once(exe):
    res = subprocess.run([exe], capture_output=True, text=True)
    m = LINE_RE.search(res.stdout)
    if res.returncode != 0 or not m:
        raise SystemExit(f"ERROR: {exe} が失敗した (終了コード {res.returncode}): {res.stdout.strip()} {res.stderr.strip()}")
    v = [float(m.group(i)) for i in range(1, 5)]
    return {"sieve": v[0], "matmul": v[1], "sieve_min": v[2], "matmul_min": v[3]}


def split_half(values, fn):
    """奇数番目と偶数番目に分けて fn を求めた比(同じ実行ファイルの中のばらつきの目安)。"""
    odd, even = values[0::2], values[1::2]
    if not odd or not even:
        return 1.0
    return fn(even) / fn(odd)


def judge(ratio, noise):
    d = abs(ratio - 1)
    if d + noise <= TARGET:
        return "3% 以内"
    if d - noise > TARGET:
        return "3% を超える"
    return "ばらつきのため判定できない"


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--a", required=True)
    ap.add_argument("--a-label", default="A")
    ap.add_argument("--b", required=True)
    ap.add_argument("--b-label", default="B")
    ap.add_argument("--rounds", type=int, default=60)
    ap.add_argument("--out", required=True)
    args = ap.parse_args()

    runs = {"A": [], "B": []}
    exe = {"A": args.a, "B": args.b}
    log = []
    for i in range(args.rounds):
        order = ("A", "B") if i % 2 == 0 else ("B", "A")
        for side in order:
            r = run_once(exe[side])
            runs[side].append(r)
            log.append(f"  {i + 1:3d} {side}: sieve {r['sieve'] / 1e3:9.1f} µs (min {r['sieve_min'] / 1e3:9.1f})  "
                       f"matmul {r['matmul'] / 1e3:9.1f} µs (min {r['matmul_min'] / 1e3:9.1f})")
            print(log[-1], flush=True)

    out = ["# コンパイラの間の速度比(docs/DESIGN.md §6 C3)", "",
           f"A: {args.a_label} ({args.a})", f"B: {args.b_label} ({args.b})",
           f"起動: A と B を交互に {args.rounds} 回ずつ(A B B A …)。1 回の起動は、ウォームアップ 200 ms と 200 ms の窓 5 つ、"
           "1 スレッド。値は 1 単位あたりの時間", ""]
    out.append("-- 結果(比は B÷A。ばらつきは、同じ実行ファイルの奇数番目と偶数番目の起動の比の、1 からの差の大きいほう)")
    verdicts = []
    for key, name in KERNELS:
        a = [r[key] for r in runs["A"]]
        b = [r[key] for r in runs["B"]]
        amin = [r[key + "_min"] for r in runs["A"]]
        bmin = [r[key + "_min"] for r in runs["B"]]
        ma, mb = statistics.median(a), statistics.median(b)
        na, nb = min(amin), min(bmin)
        r_med, r_min = mb / ma, nb / na
        u_med = max(abs(split_half(a, statistics.median) - 1), abs(split_half(b, statistics.median) - 1))
        u_min = max(abs(split_half(amin, min) - 1), abs(split_half(bmin, min) - 1))
        verdict = judge(r_min, u_min)
        verdicts.append(f"{name}: {verdict}")
        out.append(f"{name}:")
        out.append(f"  中央値: A {ma / 1e3:.1f} µs ({min(a) / 1e3:.1f}〜{max(a) / 1e3:.1f}) / "
                   f"B {mb / 1e3:.1f} µs ({min(b) / 1e3:.1f}〜{max(b) / 1e3:.1f}) / 比 {r_med:.4f}"
                   f"(差 {abs(r_med - 1) * 100:.2f}%)/ ばらつき {u_med * 100:.2f}%")
        out.append(f"  最小値: A {na / 1e3:.1f} µs / B {nb / 1e3:.1f} µs / 比 {r_min:.4f}(差 {abs(r_min - 1) * 100:.2f}%)/ "
                   f"ばらつき {u_min * 100:.2f}%")
        out.append(f"  参考の判定(最小値の比 ± ばらつき と 3%。合否には使わない): {verdict}")
    out.append("")
    out.append("参考の判定のまとめ(合否には使わない。C3 の判定は関数全体の命令の並びの一致に代えた): " + " / ".join(verdicts))
    out.append("")
    out.append("-- 起動ごとの値")
    out += log
    with open(args.out, "w", encoding="utf-8") as f:
        f.write("\n".join(out) + "\n")
    print("\n".join(out[:out.index("-- 起動ごとの値")]))


if __name__ == "__main__":
    main()
