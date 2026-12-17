#!/usr/bin/env python3
"""2 つのビルドのカーネルの最内ループを、命令の並びで比べる(docs/DESIGN.md §4-Q2 の検証 2、§6 C2)。

入力は、llvm-objdump -d --no-show-raw-insn -C の出力(.so でもオブジェクトでもよい)を 2 つ。
Android(NDK の clang)の .so と、iOS の実機向け(iphoneos。Apple clang)のオブジェクトを比べるのに使う
(docs/PHASE2_PLAN.md P3.6 の 2)。

カーネルの関数(KERNEL_PATTERNS の名前の関数)ごとに:
  - 関数の中の後ろ向きの分岐(飛び先が分岐の位置以前で、関数の中にあるもの)を 1 つのループとみなし、
    [飛び先, 分岐の位置] の範囲のうち、ほかのループの範囲を中に含まないもの(いちばん内側)を「最内ループ」とする
  - 最内ループを、アドレスの順に 1 番目どうし、2 番目どうし…と組にして、命令の並びを比べる
  - 比べるのは、命令の名前と、オペランドの種類(レジスタの種類と、ベクトルの並び(.2d など)、即値、
    メモリの形、シフトや拡張の種類、条件)である。レジスタの番号、即値の値、分岐の飛び先のアドレスは比べない
結果はログと --out のファイルに出す。原因の判断はしない(事実だけを出す)。

関数全体の比較(0.4.0。docs/DESIGN.md §6 C3 の代わり。2026-12-17 の依頼者の決定):
  必須のカーネル(REQUIRED)は、最内ループに加えて、関数全体の命令の並び(最内ループと同じ正規化。先頭から最後の命令まで。
  関数の後ろの 4096 バイト境界までの詰め物の nop と、再配置の行は除く)も比べる。違えば --fail-on-diff で終了コード 1。
  診断だけのカーネル(篩の変種)は、関数全体も報告だけ。

あわせて、各カーネルの関数について次を確かめる(0.4.0。docs/PHASE2_PLAN.md P3.6 の PR-F、§6 C4):
  - 外への呼び出しがない(bl、blr、br、関数の外へ飛ぶ b、分岐の再配置。memset などを呼んでいない)
  - --require-align N: 関数の先頭のアドレスが N の倍数(4096 バイト境界。オブジェクトでは節の中の位置)
  - スカラーのカーネル(SCALAR_KERNELS)に、ベクトルの命令(v レジスタの並び、q レジスタ)がない(ベクトル化されていない)
これらは、カーネルの関数が見つかれば --fail-on-diff の有無によらず確かめ、満たさなければ終了コード 2 にする。

終了コード: 比べられたら 0(差があっても 0。--fail-on-diff を付けると、必須のカーネル(REQUIRED)の最内ループか関数全体に差があれば 1。
診断だけのカーネル(篩の変種)は報告だけ)。カーネルの関数がどちらかの入力に見つからない、最内ループが 1 つもない、
上の検査を満たさない、などで比べられなければ 2。

使い方:
  python3 -I compare_kernels.py --a android.txt --a-label "Android (NDK clang)" \\
      --b ios.txt --b-label "iOS iphoneos (Apple clang)" --out compare.txt [--fail-on-diff]
"""
import argparse
import difflib
import re
import sys

# 比べるカーネルの関数(デマングル後の名前の、引数の括弧の前まで)。0.4.0 から core/src/kernels/ の関数。
# kernel_layout.py の KERNEL_PATTERNS と同じ関数にする
REQUIRED = [  # スコア対象(差があれば --fail-on-diff で失敗。docs/PHASE2_PLAN.md P3.6 の PR-F)
    "mb::kernels::sieve_segmented",
    "mb::kernels::matmul_zero",
    "mb::kernels::matmul_piece",
    "mb::kernels::matmul_checksum_rows",
]
REPORT_ONLY = [  # 診断だけ(篩の変種。報告だけ)
    "mb::kernels::sieve_segmented_shift0",
    "mb::kernels::sieve_segmented_shift16",
    "mb::kernels::sieve_segmented_shift32",
    "mb::kernels::sieve_segmented_shift48",
]
KERNEL_PATTERNS = REQUIRED + REPORT_ONLY
# ベクトルの命令があってはならない(スカラーで測る)カーネル。行列積の片とゼロ埋めは NEON で書いている
SCALAR_KERNELS = {"mb::kernels::sieve_segmented", "mb::kernels::matmul_checksum_rows"} | set(REPORT_ONLY)
CALLS = {"bl", "blr", "br", "blraa", "blrab", "blraaz", "blrabz", "braa", "brab", "braaz", "brabz"}
# llvm-objdump -r の再配置の行 (ELF: R_AARCH64_*、Mach-O: ARM64_RELOC_*)。分岐の再配置は外への呼び出し
RELOC_RE = re.compile(r"^\s*([0-9a-f]+):\s+((?:R_AARCH64|ARM64_RELOC)_\w+)\s+(.*)$")

# 関数の見出し: "000000000006ccc0 <name>:"(objdump)と "0x6ccc0 <name>:"(kernel_layout.py の出力)の両方を読む
FUNC_RE = re.compile(r"^(?:0x)?([0-9a-f]+) <(.+)>:\s*$")
# アセンブラの一時ラベル (Mach-O の ltmp0 など)。関数と同じアドレスに置かれる。関数の見出しとしては使わない
TEMP_LABEL_RE = re.compile(r"^(ltmp[0-9]+|lCPI.*|l_.*|LBB.*|Ltmp.*)$")
# 呼ばれにくい経路を別の関数に切り出したもの (Apple clang の "(.cold.1)" など)。比べる対象にしない
# Apple 式の NEON の表記 ("fmla.2d v3, v1, v0[0]")。Mach-O の逆アセンブルの既定。通常の表記と比べられないので、
# objdump に -mllvm --aarch64-neon-syntax=generic を付けて通常の表記 ("fmla v3.2d, v1.2d, v0.d[0]") にする
APPLE_NEON_RE = re.compile(r"^[a-z0-9]+\.[0-9]+[bhsdq]$")
COLD_RE = re.compile(r" \(\.cold(\.[0-9]+)?\)$")
INSN_RE = re.compile(r"^\s*([0-9a-f]+):\s+(\S+)(?:\s+(.*))?$")
BRANCHES = {"b", "cbz", "cbnz", "tbz", "tbnz"}
TARGET_RE = re.compile(r"^(?:0x)?([0-9a-f]+)$")

GPR_RE = re.compile(r"^([xw])([0-9]+)$")
VEC_ARR_RE = re.compile(r"^v([0-9]+)\.([0-9]*[bhsdq])$")
VEC_LANE_RE = re.compile(r"^v([0-9]+)\.([bhsdq])\[([0-9]+)\]$")
FPR_RE = re.compile(r"^([bhsdqzp])([0-9]+)(\.[0-9]*[bhsdq])?(/[zm])?$")
IMM_RE = re.compile(r"^#")
SHIFT_RE = re.compile(r"^(lsl|lsr|asr|ror|msl|uxt[bhwx]|sxt[bhwx])(\s+#.*)?$")


def is_branch(mnem):
    return mnem in BRANCHES or mnem.startswith("b.") or mnem.startswith("bc.")


def split_operands(text):
    """オペランドを、[] と {} の外のカンマで分ける。"""
    out, depth, cur = [], 0, ""
    for ch in text:
        if ch in "[{":
            depth += 1
        elif ch in "]}":
            depth -= 1
        if ch == "," and depth == 0:
            out.append(cur.strip())
            cur = ""
        else:
            cur += ch
    if cur.strip():
        out.append(cur.strip())
    return out


def norm_operand(op):
    op = op.strip()
    if op.startswith("["):
        inner, _, rest = op[1:].partition("]")
        return "[" + ", ".join(norm_operand(x) for x in split_operands(inner)) + "]" + rest.strip()
    if op.startswith("{"):
        inner, _, rest = op[1:].partition("}")
        parts = []
        for x in split_operands(inner):
            parts.append("-".join(norm_operand(y) for y in x.split("-")))
        return "{" + ", ".join(parts) + "}" + rest.strip()  # 後ろの [1] (レーンの番号) はそのまま
    if IMM_RE.match(op):
        return "imm"
    m = SHIFT_RE.match(op)
    if m:
        return m.group(1) + (" imm" if m.group(2) else "")
    m = GPR_RE.match(op)
    if m:
        return m.group(1)
    if op in ("sp", "wsp", "xzr", "wzr", "fp", "lr"):
        return op
    m = VEC_ARR_RE.match(op)
    if m:
        return "v." + m.group(2)
    m = VEC_LANE_RE.match(op)
    if m:
        return f"v.{m.group(2)}[n]"
    m = FPR_RE.match(op)
    if m:
        return m.group(1) + (m.group(3) or "") + (m.group(4) or "")
    return op  # 条件(ne など)やプリフェッチの種類は、そのまま比べる


def strip_comment(text):
    # 飛び先やデータの注記 "<関数名+0x10>" は行の終わりにある。関数名にカンマや <> が入るので、最初の " <" から後ろを消す
    text = re.sub(r"\s+<.*>\s*$", "", text)
    for mark in ("//", ";"):
        if mark in text:
            text = text.split(mark, 1)[0]
    return text.strip()


def normalize(mnem, operands):
    if is_branch(mnem):
        ops = split_operands(operands)
        # 最後のオペランドが飛び先(アドレス)。比べない
        if ops and TARGET_RE.match(ops[-1]):
            ops = [norm_operand(o) for o in ops[:-1]] + ["label"]
        else:
            ops = [norm_operand(o) for o in ops]
        return f"{mnem} {', '.join(ops)}".strip()
    ops = [norm_operand(o) for o in split_operands(operands)]
    return f"{mnem} {', '.join(ops)}".strip()


def parse(path):
    """objdump の出力 -> [(関数名, [(アドレス, 命令, オペランド, 元の行), ...], 先頭のアドレス)](出てきた順)。

    同じアドレスに見出しが続くとき(--show-all-symbols)は、1 つの関数とみなし、一時ラベルでない名前を使う。
    再配置の行(objdump -r)は、命令の名前を "reloc" として入れる(最内ループの比較では除く)。
    関数と関数の間の詰め物(4096 バイト境界までの nop)は、前の関数の末尾に入る。
    """
    funcs = []
    cur = None
    cur_addr = None
    with open(path, encoding="utf-8", errors="replace") as f:
        for ln in f:
            ln = ln.rstrip("\n")
            m = FUNC_RE.match(ln)
            if m:
                addr, name = int(m.group(1), 16), m.group(2)
                if cur is not None and not cur[1] and addr == cur_addr:
                    if not TEMP_LABEL_RE.match(name):
                        funcs[-1] = cur = (name, cur[1], addr)
                    continue
                cur, cur_addr = (name, [], addr), addr
                funcs.append(cur)
                continue
            if cur is None:
                continue
            m = RELOC_RE.match(ln)
            if m:
                cur[1].append((int(m.group(1), 16), "reloc", f"{m.group(2)} {m.group(3)}", ln.strip()))
                continue
            m = INSN_RE.match(ln)
            if m:
                operands = strip_comment(m.group(3) or "")
                cur[1].append((int(m.group(1), 16), m.group(2), operands, ln.strip()))
    return funcs


def base_name(name):
    """デマングル後の名前から、引数の括弧と、前に付く戻り値の型を除く。"""
    head = name.split("(")[0].strip()
    return head.rsplit(" ", 1)[-1]


def pick_kernels(funcs, label):
    """KERNEL_PATTERNS ごとに、名前の一致する関数を 1 つ選ぶ。"""
    picked = {}
    for pat in KERNEL_PATTERNS:
        hits = [(name, insns, addr) for name, insns, addr in funcs
                if base_name(name) == pat and insns and not COLD_RE.search(name)]
        names = sorted({h[0] for h in hits})
        if len(names) > 1:
            raise SystemExit(f"ERROR: {label}: {pat} に一致する関数が複数ある: {names}")
        if hits:
            cold = [name for name, _, _ in funcs if name.startswith(hits[0][0] + " (.cold")]
            picked[pat] = (hits[0][0], hits[0][1], cold, hits[0][2])
    return picked


def check_kernel(label, pat, entry, require_align):
    """外への呼び出し、先頭の境界、ベクトル化を確かめる。満たさないものの説明の一覧を返す。"""
    name, insns, _, addr = entry
    problems = []
    real = [x for x in insns if x[1] != "reloc"]
    if not real:
        return [f"{label}: {pat}: 命令がない"]
    lo = real[0][0]
    hi = real[-1][0]
    for a, mnem, operands, raw in insns:
        if mnem == "reloc":
            if "BRANCH26" in operands or "CALL26" in operands or "JUMP26" in operands:
                problems.append(f"{label}: {pat}: 外への呼び出しの再配置がある: {raw}")
            continue
        if mnem in CALLS:
            problems.append(f"{label}: {pat}: 外への呼び出しがある: {raw}")
        elif mnem == "b":
            ops = split_operands(operands)
            m = TARGET_RE.match(ops[-1]) if ops else None
            if m and not (lo <= int(m.group(1), 16) <= hi):
                problems.append(f"{label}: {pat}: 関数の外へ飛ぶ b がある: {raw}")
        if pat in SCALAR_KERNELS:
            shape = normalize(mnem, operands)
            if re.search(r"\bv\.|(^|[ ,\[{])q( |,|$)", " " + shape.split(" ", 1)[-1]) and mnem != "nop":
                problems.append(f"{label}: {pat}: スカラーのカーネルにベクトルの命令がある: {raw}")
    if require_align and addr % require_align:
        problems.append(f"{label}: {pat}: 先頭 0x{addr:x} が {require_align} の倍数でない (余り {addr % require_align})")
    return problems


def innermost_loops(insns):
    insns = [x for x in insns if x[1] != "reloc"]
    if not insns:
        return []
    start, end = insns[0][0], insns[-1][0]
    ranges = []
    for addr, mnem, operands, _ in insns:
        if not is_branch(mnem):
            continue
        ops = split_operands(operands)
        if not ops:
            continue
        m = TARGET_RE.match(ops[-1])
        if not m:
            continue
        target = int(m.group(1), 16)
        if start <= target <= addr <= end:
            ranges.append((target, addr))
    inner = []
    for r in ranges:
        if any(o != r and r[0] <= o[0] and o[1] <= r[1] for o in ranges):
            continue
        inner.append(r)
    loops = []
    for lo, hi in sorted(set(inner)):
        body = [(a, m, o, raw) for a, m, o, raw in insns if lo <= a <= hi]
        loops.append({"start": lo, "end": hi, "body": body, "sig": [normalize(m, o) for _, m, o, _ in body]})
    return loops


def whole_function(insns):
    """関数全体の正規化した命令の並び。再配置の行と、末尾の詰め物の nop を除く。"""
    body = [x for x in insns if x[1] != "reloc"]
    while body and body[-1][1] == "nop":
        body.pop()
    return [normalize(m, o) for _, m, o, _ in body], body


def mnemonic_counts(sig):
    counts = {}
    for s in sig:
        k = s.split(" ", 1)[0]
        counts[k] = counts.get(k, 0) + 1
    return ", ".join(f"{k} {v}" for k, v in sorted(counts.items()))


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--a", required=True, help="1 つ目の逆アセンブル(Android)")
    ap.add_argument("--a-label", default="A")
    ap.add_argument("--b", required=True, help="2 つ目の逆アセンブル(iOS)")
    ap.add_argument("--b-label", default="B")
    ap.add_argument("--out", required=True)
    ap.add_argument("--fail-on-diff", action="store_true", help="必須のカーネルに差があれば終了コード 1(PR-F から)")
    ap.add_argument("--require-align", type=int, default=0, help="カーネルの関数の先頭がこの倍数であること(4096)")
    args = ap.parse_args()

    out = ["# カーネルの最内ループの比較(docs/DESIGN.md §6 C2)", "",
           f"A: {args.a_label} ({args.a})", f"B: {args.b_label} ({args.b})",
           "比べるもの: 命令の名前とオペランドの種類。レジスタの番号、即値の値、分岐の飛び先は比べない",
           f"必須: {', '.join(REQUIRED)} / 報告だけ: {', '.join(REPORT_ONLY)}", ""]
    a = pick_kernels(parse(args.a), "A")
    b = pick_kernels(parse(args.b), "B")
    broken = []
    summary = []
    details = []
    any_diff = False
    for label, d in (("A", a), ("B", b)):
        apple = sorted({m for _, insns, _, _ in d.values() for _, m, _, _ in insns if APPLE_NEON_RE.match(m)})
        if apple:
            broken.append(f"{label}: Apple 式の NEON の表記がある({', '.join(apple[:5])})。objdump に "
                          "-mllvm --aarch64-neon-syntax=generic を付けること")
    required_diff = False
    for pat in KERNEL_PATTERNS:
        if pat not in a or pat not in b:
            broken.append(f"{pat}: 関数が見つからない(A: {'あり' if pat in a else 'なし'}, B: {'あり' if pat in b else 'なし'})")
            continue
        broken += check_kernel("A", pat, a[pat], args.require_align)
        broken += check_kernel("B", pat, b[pat], args.require_align)
        la, lb = innermost_loops(a[pat][1]), innermost_loops(b[pat][1])
        if not la or not lb:
            broken.append(f"{pat}: 最内ループがない(A: {len(la)} 個, B: {len(lb)} 個)")
        pairs = min(len(la), len(lb))
        same = sum(1 for i in range(pairs) if la[i]["sig"] == lb[i]["sig"])
        multiset_same = sorted(map(tuple, (l["sig"] for l in la))) == sorted(map(tuple, (l["sig"] for l in lb)))
        # 位置によらず、同じ並びの最内ループが相手にもあるか
        sb_all = [tuple(l["sig"]) for l in lb]
        a_in_b = sum(1 for l in la if tuple(l["sig"]) in sb_all)
        identical = len(la) == len(lb) and same == pairs
        wa, ba = whole_function(a[pat][1])
        wb, bb = whole_function(b[pat][1])
        whole_same = wa == wb
        any_diff |= not identical or not whole_same
        required_diff |= (not identical or not whole_same) and pat in REQUIRED
        cold = "".join(f"、{side} は .cold に切り出された部分 {len(d[pat][2])} 個(比べない)"
                       for side, d in (("A", a), ("B", b)) if d[pat][2])
        summary.append(f"{pat}: 最内ループ A {len(la)} 個 / B {len(lb)} 個、アドレス順の組 {pairs} のうち一致 {same}、"
                       f"同じ並びが B にもある A の最内ループ {a_in_b} 個、並びの順を問わない全体の一致 "
                       f"{'あり' if multiset_same else 'なし'}{cold} -> {'一致' if identical else '差あり'} / "
                       f"関数全体 A {len(wa)} 命令 / B {len(wb)} 命令 -> {'一致' if whole_same else '差あり'}"
                       f"{'' if pat in REQUIRED else '(診断だけ。報告のみ)'}")
        details.append(f"== {pat}")
        for side, d in (("A", a), ("B", b)):
            cold = f"。切り出された部分 {len(d[pat][2])} 個(比べない): {', '.join(c.rsplit(' ', 1)[-1] for c in d[pat][2])}" \
                if d[pat][2] else ""
            details.append(f"{side}: {d[pat][0]}(命令 {len(d[pat][1])} 個{cold})")
        details.append(f"-- 関数全体: {'一致' if whole_same else '差あり'}(A {len(wa)} 命令 / B {len(wb)} 命令。末尾の詰め物の nop を除く)")
        if not whole_same:
            details.append("  命令の並びの差(正規化。関数の先頭からのバイト数。'- ' A だけ、'+ ' B だけ。一致した部分は数だけ):")
            sm = difflib.SequenceMatcher(a=wa, b=wb, autojunk=False)
            for tag, i1, i2, j1, j2 in sm.get_opcodes():
                if tag == "equal":
                    details.append(f"      (一致 {i2 - i1} 命令)")
                    continue
                details += [f"    - +0x{ba[k][0] - a[pat][3]:x} {wa[k]}" for k in range(i1, i2)]
                details += [f"    + +0x{bb[k][0] - b[pat][3]:x} {wb[k]}" for k in range(j1, j2)]
        for i in range(max(len(la), len(lb))):
            x = la[i] if i < len(la) else None
            y = lb[i] if i < len(lb) else None
            if x and y:
                verdict = "一致" if x["sig"] == y["sig"] else "差あり"
            else:
                verdict = "A だけ" if x else "B だけ"
            details.append(f"-- 最内ループ {i + 1}: {verdict}")
            for side, lp in (("A", x), ("B", y)):
                if lp is None:
                    continue
                details.append(f"  {side}: 0x{lp['start']:x}-0x{lp['end']:x}、{len(lp['body'])} 命令({mnemonic_counts(lp['sig'])})")
            if x and y and x["sig"] != y["sig"]:
                details.append("  命令の並びの差(正規化。'  ' 両方、'- ' A だけ、'+ ' B だけ):")
                sm = difflib.SequenceMatcher(a=x["sig"], b=y["sig"], autojunk=False)
                for tag, i1, i2, j1, j2 in sm.get_opcodes():
                    if tag == "equal":
                        details += [f"      {t}" for t in x["sig"][i1:i2]]
                        continue
                    details += [f"    - {t}" for t in x["sig"][i1:i2]]
                    details += [f"    + {t}" for t in y["sig"][j1:j2]]
            for side, lp in (("A", x), ("B", y)):
                if lp is None:
                    continue
                details.append(f"  {side} の逆アセンブル:")
                details += [f"    {raw}" for _, _, _, raw in lp["body"]]
        details.append("")

    out.append("-- まとめ")
    out += summary
    if broken:
        out.append("")
        out.append("-- 比べられなかったもの")
        out += broken
    out.append("")
    out.append("結果: " + ("比べられないもの、または検査を満たさないものがある" if broken else
                         ("必須のカーネルに差あり" if required_diff else
                          ("診断だけのカーネルに差あり(必須のカーネルは一致)" if any_diff else
                           "すべての最内ループと関数全体が一致"))))
    out.append("")
    head = list(out)
    out += details
    with open(args.out, "w", encoding="utf-8") as f:
        f.write("\n".join(out) + "\n")
    print("\n".join(head))
    if broken:
        sys.exit(2)
    if required_diff and args.fail_on_diff:
        sys.exit(1)


if __name__ == "__main__":
    main()
