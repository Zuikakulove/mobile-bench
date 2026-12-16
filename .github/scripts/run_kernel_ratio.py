#!/usr/bin/env python3
"""2 つのコンパイラで作った kernel_ratio の実行ファイルを交互に起動し、速度比を出す(docs/DESIGN.md §6 C3)。

core/tools/kernel_ratio.cpp を、カーネルのソースだけコンパイラを替えて作った 2 つの実行ファイル(A と B)を、
A B B A A B … の順に、それぞれ --rounds 回ずつ起動する(順番による偏りを打ち消すため)。
各起動は、篩と行列積の片の 1 単位あたりの時間(5 つの窓の中央値)を 1 行で出す。
コンパイラごとに、--rounds 回の値の中央値を求め、比 B ÷ A を出す(1 より大きければ B のほうが遅い)。

docs/PHASE2_PLAN.md の PR-E では報告だけで、比の大きさでは失敗させない(目標の 3% 以内かどうかを出すだけ)。
起動が失敗した、照合が合わなかった、出力が読めない、のどれかなら終了コード 1。

使い方:
  python3 -I run_kernel_ratio.py --a ./kr-apple --a-label "Apple clang" --b ./kr-llvm --b-label "LLVM 18" \\
      --rounds 20 --out ratio.txt
"""
import argparse
import re
import statistics
import subprocess
import sys

LINE_RE = re.compile(r"sieve_ns=([0-9.]+) matmul_ns=([0-9.]+) ok=1")
KERNELS = [("sieve", "篩(上限 100 万)"), ("matmul", "行列積の片(n=576 の 81 等分)")]
TARGET = 0.03  # docs/DESIGN.md §4-Q2 の目標(差 3% 以内)


def run_once(exe):
    res = subprocess.run([exe], capture_output=True, text=True)
    m = LINE_RE.search(res.stdout)
    if res.returncode != 0 or not m:
        raise SystemExit(f"ERROR: {exe} が失敗した (終了コード {res.returncode}): {res.stdout.strip()} {res.stderr.strip()}")
    return {"sieve": float(m.group(1)), "matmul": float(m.group(2))}


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--a", required=True)
    ap.add_argument("--a-label", default="A")
    ap.add_argument("--b", required=True)
    ap.add_argument("--b-label", default="B")
    ap.add_argument("--rounds", type=int, default=20)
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
            log.append(f"  {i + 1:2d} {side}: sieve {r['sieve'] / 1e3:9.1f} µs  matmul {r['matmul'] / 1e3:9.1f} µs")
            print(log[-1], flush=True)

    out = ["# コンパイラの間の速度比(docs/DESIGN.md §6 C3)", "",
           f"A: {args.a_label} ({args.a})", f"B: {args.b_label} ({args.b})",
           f"起動: A と B を交互に {args.rounds} 回ずつ(A B B A …)。1 回の起動は、ウォームアップ 200 ms と 200 ms の窓 5 つ、"
           "1 スレッド。値は 1 単位あたりの時間(5 つの窓の中央値)", ""]
    out.append("-- 結果(中央値。括弧は最小〜最大)")
    for key, name in KERNELS:
        a = [r[key] for r in runs["A"]]
        b = [r[key] for r in runs["B"]]
        ma, mb = statistics.median(a), statistics.median(b)
        ratio = mb / ma
        out.append(f"{name}: A {ma / 1e3:.1f} µs ({min(a) / 1e3:.1f}〜{max(a) / 1e3:.1f}) / "
                   f"B {mb / 1e3:.1f} µs ({min(b) / 1e3:.1f}〜{max(b) / 1e3:.1f}) / "
                   f"比 B÷A = {ratio:.4f}(差 {abs(ratio - 1) * 100:.2f}%。目標の 3% 以内: {'はい' if abs(ratio - 1) <= TARGET else 'いいえ'})")
    out.append("")
    out.append("-- 起動ごとの値")
    out += log
    with open(args.out, "w", encoding="utf-8") as f:
        f.write("\n".join(out) + "\n")
    print("\n".join(out[:out.index("-- 起動ごとの値")]))


if __name__ == "__main__":
    main()
