#!/usr/bin/env python3
"""MobileBench の「要約をコピー」のテキストを読み、実機検証の観点の数値を出す。

読める書式:
  - 0.2.1 以降: パートに分けた要約。各パートは見出し「MobileBench v… | run … | part i/n」で始まり、
    終端の行「END part i/n chars=N」で終わる。パートごとに別のファイルでも、1 つのファイルに
    続けて保存したものでもよい。同じ実行のパートを見出しでまとめ、欠けや切れを報告する。
  - 0.2.0: 分割していない 1 本の要約 (1 ファイル = 1 回の実行)。
  - 0.2.2: 0.2.1 の書式に、中断 (scores の行の INTERRUPTED(理由))、input の行 (画面へのタッチ)、
    テストの見出しの touches N、診断のクロックの比較の候補 (a)(b) (probe の行の inload) が加わった。
  - 0.3.0: 固定時間方式 (docs/PHASE1_PLAN.md P3.15)。clock の行 (開始のタッチ直後のクロック、開始待ち、基準クロック、
    確かめ直しの合計)、テストの見出し (npu、ref、win、wait の後の chk)、ghz の行、窓の行 (単位数と ns/unit)、
    採用しなかった回の行 (rej)、クラスタ別の行の max (いちばん長かった 1 単位)。
  - 0.4.0: 状態の判定のクロックが、ワーカーごとの推定値の平均から最大に替わった (docs/DESIGN.md §5.5)。clock の行の
    「baseline 2.26GHz(all-core)」が「baseline 2.52GHz(max-worker, mean 2.26)」になり、chk なども最大の値になった。

見る観点: V2・V3・V7 (テストごとの時間、busy、回復待ち)、V21 (クラスタ別の単位の案)、
V22 (状態を確かめるクロックの求め方。0.2.1 は現行と counted、0.2.2 は現行と候補 (a)(b))、
V25 (前面を離れたら無効になるか)、V26 (画面へのタッチの記録)。
0.3.0 では加えて: V4 (窓ごとの単位数と ns/unit、ばらつき、窓を追って下がる傾向)、V15 (ウォームアップの窓と本計測の窓の CPU)、
採用しなかった回、V5 (d) (開始のタッチ直後のクロックと基準クロックの比、「回復せず」の数、タッチの数)、
V21 (片の最大時間と 10 ms の比較)、V14 (実行をまたいだスコアの変動係数。3 回以上あるとき)、
回復の確認の値 ÷ 基準クロックの最小と 0.96 未満の数、事前負荷の時間 (docs/PHASE2_PLAN.md M1)。

解釈できない行は「?? 」を付けて出す。読み飛ばす行 (columns:、行列サイズ掃引の表など) は、既知の行として扱う。

--strict: 次のどれかがあれば、終了コード 1 で終わる (CI の検査用。docs/PHASE1_PLAN.md P3.16)。
  - 「!!」の問題 (パートの欠け、切れ、終端の行の文字数の不一致、行の切れ)
  - テストが 1 本も読めない実行
  - 解釈できない行

使い方: python3 -I analyze_summary.py [--strict] run1-part1.txt run1-part2.txt [run2.txt ...]
"""
import argparse
import re
import statistics
import sys

HEADER_RE = re.compile(r"^(MobileBench v\S+ \|.*) \| part (\d+)/(\d+)$")
# 0.3.0 の回復待ちの記録: " wait 8000ms(NOT recovered)(budget) chk 2.10 2.12" (待っていなければ、ない)。グループは 4 つ
WAIT_RE = r"(?: wait (\d+)ms(\(NOT recovered\))?(\(budget\))?(?: chk((?: [\d.]+)+))?)?"
# 回復の確認の値 ÷ 基準クロックを数える線 (docs/PHASE2_PLAN.md L12。判定の線 0.95 より少し上。判定そのものではない)
CHECK_RATIO_LINE = 0.96
END_RE = re.compile(r"^END part (\d+)/(\d+) chars=(\d+)$")


def split_runs(paths):
    """ファイルを読み、実行ごとの本文 (行のリスト) と、パートの検査結果を返す。"""
    runs = {}  # key -> {"parts": {i: lines}, "total": n, "problems": [], "paths": set(), "legacy": bool}
    order = []
    for path in paths:
        text = open(path, encoding="utf-8").read().replace("\r\n", "\n")
        lines = text.split("\n")
        if not any(HEADER_RE.match(ln) for ln in lines):
            key = f"{path} (0.2.0 の書式)"
            runs[key] = {"parts": {1: lines}, "total": 1, "problems": [], "paths": {path}, "legacy": True,
                         "chars": len(text)}
            order.append(key)
            continue
        i = 0
        while i < len(lines):
            m = HEADER_RE.match(lines[i])
            if not m:
                i += 1
                continue
            key, part, total = m.group(1), int(m.group(2)), int(m.group(3))
            run = runs.get(key)
            if run is None:
                run = runs[key] = {"parts": {}, "total": total, "problems": [], "paths": set(), "legacy": False}
                order.append(key)
            run["paths"].add(path)
            body = []
            consumed = [lines[i]]
            j = i + 1
            ended = False
            while j < len(lines) and not HEADER_RE.match(lines[j]):
                e = END_RE.match(lines[j])
                if e:
                    chars = len("\n".join(consumed)) + 1
                    if (int(e.group(1)), int(e.group(2))) != (part, total):
                        run["problems"].append(f"part {part}: 終端の行の番号が違う ({lines[j]})")
                    elif int(e.group(3)) != chars:
                        run["problems"].append(f"part {part}: 文字数が合わない (END は {e.group(3)}、実際は {chars})")
                    ended = True
                    j += 1
                    break
                body.append(lines[j])
                consumed.append(lines[j])
                j += 1
            if not ended:
                run["problems"].append(f"part {part}: 終端の行がない (切れている)")
            if part in run["parts"]:
                run["problems"].append(f"part {part}: 2 回出てきた (後のほうを使う)")
            run["parts"][part] = body
            i = j
    out = []
    for key in order:
        run = runs[key]
        missing = [p for p in range(1, run["total"] + 1) if p not in run["parts"]]
        if missing:
            run["problems"].append(f"欠けているパート: {missing}")
        lines = []
        for p in sorted(run["parts"]):
            lines += run["parts"][p]
        out.append((key, run, lines))
    return out


# 中身は使わないが、書式どおりの行として認める行 (core/src/summary.cpp)
KNOWN_LINES = [
    re.compile(r"^$"),
    re.compile(r"^MobileBench v\S+ \| app .*"),  # 0.2.0 の見出し (0.2.1 以降は split_runs が読む)
    re.compile(r"^columns: run time cpu .*"),
    re.compile(r"^columns: window units ns/unit cpu .*"),  # 0.3.0
    re.compile(r"^cond: only keys that differ from cond\(base\) .*"),
    re.compile(r"^\[diagnostics\]( cond .* -> .*)?$"),
    re.compile(r"^  cluster: kernel threads ms/unit .*"),
    re.compile(r"^  n +ws1T +wsMT +1T_GF@GHz\(cpu\) +MT_GF@GHz +MT/1T +worker_units$"),
    # 行列サイズ掃引の行: n ws1T wsMT 1T_GF@GHz(cpu) MT_GF@GHz MT/1T [worker_units]
    re.compile(r"^  \d+ \d+K \d+K [\d.]+@[\d.]+\(cpu\S+\) [\d.]+@[\d.]+ [\d.]+x( INVALID)? \[[\d,]*\]$"),
    re.compile(r"^  freq min/max MHz \(\d+ samples @\d+ms\): .*"),
    re.compile(r"^  freq samples: none .*"),
]


def parse_conditions(text):
    if text in ("-", "="):
        return {}
    out = {}
    for item in text.split(" "):
        k, _, v = item.partition("=")
        out[k] = v
    return out


def parse(key, run, lines):
    out = {"key": key, "paths": sorted(run["paths"]), "parts": len(run["parts"]), "total_parts": run["total"],
           "problems": run["problems"], "legacy": run["legacy"],
           "chars": run.get("chars", sum(len(ln) + 1 for ln in lines)),
           "tests": [], "boost": [], "clusters": [], "probe": [], "cond_base": {}, "unknown": [],
           "check_clock": "all-core"}  # 状態の判定のクロック: all-core = 平均 (0.3.x まで)、max-worker = 最大 (0.4.0 から)
    cur = None
    cluster = None
    for ln in lines:
        if ln.endswith(" [cut]"):  # 1 行だけでパートの上限を超えたので、core が切った行
            out["problems"].append(f"行が切れている: {ln[:60]}…")
            continue
        if ln.startswith("freq") or ln.startswith("  freq"):
            out["freq_line"] = True
        m = re.match(r"device: (.*?) (\S+) (\S+)(?: build=(.*?))? \| (.*)", ln)
        if m and "device" not in out:
            out["device"] = ln[len("device: "):]
            out["os_build"] = m.group(4)
            continue
        m = re.match(r"os (.*)", ln)
        if m:
            out["os"] = m.group(1)
            continue
        m = re.match(r"scores (.*) valid=(yes|no)( CANCELLED)?(?: INTERRUPTED\((\S*)\))? cores=(\d+) diag=(yes|no)$", ln)
        if m:
            out["phase_scores"] = {k: float(v) for k, v in re.findall(r"(peak|sustained) ([\d.]+)", m.group(1))}
            out["valid"] = m.group(2) == "yes"
            out["cancelled"] = bool(m.group(3))
            out["interrupted"] = m.group(4)  # None = 中断なし
            continue
        m = re.match(r"input touches (\d+)((?: at_ms \d+)?(?: \d+)*)$", ln)
        if m:  # 0.2.2 以降
            out["touches"] = int(m.group(1))
            out["touch_ms"] = [int(x) for x in m.group(2).replace(" at_ms", "").split()]
            continue
        m = re.match(r"cond\(base\) (.*)", ln)
        if m:
            out["cond_base"] = parse_conditions(m.group(1))
            continue
        m = re.match(r"clock touch ([\d.]+)GHz -> wait (\d+)ms -> baseline ([\d.]+)GHz"
                     r"\((?:all-core|max-worker, mean ([\d.]+))\) \| recheck used (\d+)/(\d+)ms"
                     r" \| precondition (\d+)ms -> ([\d.]+)GHz (\S+)$", ln)
        if m:  # 0.3.0 以降
            out["format"] = "0.3"
            out["start_touch"] = float(m.group(1))
            out["start_wait"] = int(m.group(2))
            out["baseline"] = float(m.group(3))
            if m.group(4) is not None:  # 0.4.0 以降: 判定はワーカーごとの最大。平均は記録だけ
                out["check_clock"] = "max-worker"
                out["baseline_mean"] = float(m.group(4))
            out["recheck_used"], out["recheck_budget"] = int(m.group(5)), int(m.group(6))
            out["precondition_ms"] = int(m.group(7))
            out["precondition_ghz"] = float(m.group(8))
            out["settled"] = m.group(9)
            continue
        m = re.match(r"baseline ([\d.]+)GHz\(all-core\) precondition (\d+)ms -> ([\d.]+)GHz (\S+)", ln)
        if m:
            out["baseline"] = float(m.group(1))
            out["precondition_ms"] = int(m.group(2))
            out["precondition_ghz"] = float(m.group(3))
            out["settled"] = m.group(4)
            continue
        m = re.match(r"topology max_mhz (.*) capacity (.*)", ln)
        if m:
            out["max_mhz"], out["capacity"] = m.group(1), m.group(2)
            continue
        m = re.match(
            r"\[(peak|sustained) (\S+)\] npu (\d+) ref (\d+) score ([\d.]+) threads (\d+) win (\d+)ms @([\d.]+)G "
            r"spread ([\d.]+)%( UNSTABLE)? attempts (\d+)" + WAIT_RE + r"(?: touches (\d+))?( INVALID)?(?: error=(.*))?$",
            ln,
        )
        if m:  # 0.3.0 以降
            chk = [float(x) for x in m.group(15).split()] if m.group(15) else []
            cur = {
                "format": "0.3", "phase": m.group(1), "id": m.group(2), "npu": int(m.group(3)), "ref": int(m.group(4)),
                "median": int(m.group(3)) / 1e6, "score": float(m.group(5)), "threads": int(m.group(6)),
                "window": int(m.group(7)), "ghz": float(m.group(8)), "spread": float(m.group(9)),
                "unstable": bool(m.group(10)), "attempts": int(m.group(11)),
                "wait": int(m.group(12)) if m.group(12) else None, "not_recovered": bool(m.group(13)),
                "budget": bool(m.group(14)), "chk": chk, "rec": chk[-1] if chk else None,
                "touches": int(m.group(16)) if m.group(16) else 0, "invalid": bool(m.group(17)),
                "error": m.group(18), "runs": [], "windows": [], "rejected": [],
            }
            out["tests"].append(cur)
            continue
        m = re.match(
            r"\[(peak|sustained) (\S+)\] median ([\d.]+)ms score ([\d.]+) threads (\d+) @([\d.]+)G spread ([\d.]+)%"
            r"( UNSTABLE)? attempts (\d+)(?: wait (\d+)ms(\(NOT recovered\))? rec ([\d.]+)G)?(?: touches (\d+))?",
            ln,
        )
        if m:
            cur = {
                "phase": m.group(1), "id": m.group(2), "median": float(m.group(3)), "score": float(m.group(4)),
                "threads": int(m.group(5)), "ghz": float(m.group(6)), "spread": float(m.group(7)),
                "unstable": bool(m.group(8)), "attempts": int(m.group(9)),
                "wait": int(m.group(10)) if m.group(10) else None, "not_recovered": bool(m.group(11)),
                "rec": float(m.group(12)) if m.group(12) else None,
                "touches": int(m.group(13)) if m.group(13) else 0, "runs": [],
            }
            out["tests"].append(cur)
            continue
        m = re.match(r"  cond (.*) -> (.*)", ln)
        if m and cur is not None:
            if out["legacy"]:  # 0.2.0: 全項目
                cur["cond_before"], cur["cond_after"] = parse_conditions(m.group(1)), parse_conditions(m.group(2))
            else:  # 0.2.1 以降: base と違う項目だけ
                cur["cond_before"] = {**out["cond_base"], **parse_conditions(m.group(1))}
                cur["cond_after"] = {**out["cond_base"], **parse_conditions(m.group(2))}
            continue
        m = re.match(r"  ghz (?:([\d.]+)>([\d.]+)(?:\(([\d.]+)-([\d.]+)\))?|-) cur (.*?)(?: cap (.*?))?$", ln)
        if m and cur is not None and cur.get("format") == "0.3":
            cur["ghz_before"] = float(m.group(1)) if m.group(1) else 0.0
            cur["ghz_after"] = float(m.group(2)) if m.group(2) else 0.0
            cur["cur"] = m.group(5)
            cur["cap"] = m.group(6) if m.group(6) is not None else "(max)"
            continue
        m = re.match(r"  (W |#\d+) (\d+)u (\d+)ns cpu(\S+)(?: w (\d+)-(\d+))? umax ([\d.]+)$", ln)
        if m and cur is not None and cur.get("format") == "0.3":
            cur["windows"].append({
                "label": m.group(1).strip(), "units": int(m.group(2)), "npu": int(m.group(3)), "cpus": m.group(4),
                "w_min": int(m.group(5)) if m.group(5) else None, "w_max": int(m.group(6)) if m.group(6) else None,
                "umax": float(m.group(7)),
            })
            continue
        m = re.match(r"  rej (\d+)" + WAIT_RE + r" spread ([\d.]+)% npu((?: \d+)*)(?: touches (\d+))?( INVALID)?$", ln)
        if m and cur is not None and cur.get("format") == "0.3":
            cur["rejected"].append({
                "attempt": int(m.group(1)), "wait": int(m.group(2)) if m.group(2) else None,
                "not_recovered": bool(m.group(3)), "budget": bool(m.group(4)),
                "chk": [float(x) for x in m.group(5).split()] if m.group(5) else [],
                "spread": float(m.group(6)), "npu": [int(x) for x in m.group(7).split()],
                "touches": int(m.group(8)) if m.group(8) else 0, "invalid": bool(m.group(9)),
            })
            continue
        # cap は 0.2.1 以降、最大周波数と違うときだけ出る
        m = re.match(r"  (W |#\d) +([\d.]+)ms cpu(\S+)(?: ghz ([\d.]+)>([\d.]+)(?:\(([\d.]+)-([\d.]+)\))?)? cur (.*?)"
                     r"(?: cap (.*?))?(?: u ((?:[\d.]+ ?)+)| units (\d+)-(\d+) busy ([\d.]+)-([\d.]+)ms)$", ln)
        if m and cur is not None:
            run_ = {
                "label": m.group(1).strip(), "ms": float(m.group(2)), "cpus": m.group(3),
                "ghz_before": float(m.group(4)) if m.group(4) else 0.0,
                "ghz_after": float(m.group(5)) if m.group(5) else 0.0,
                "after_min": float(m.group(6)) if m.group(6) else None,
                "after_max": float(m.group(7)) if m.group(7) else None,
                "cur": m.group(8), "cap": m.group(9) if m.group(9) is not None else "(max)",
            }
            if m.group(10):
                run_["units_ms"] = [float(x) for x in m.group(10).split()]
            else:
                run_["units_min"], run_["units_max"] = int(m.group(11)), int(m.group(12))
                run_["busy_min"], run_["busy_max"] = float(m.group(13)), float(m.group(14))
            cur["runs"].append(run_)
            continue
        m = re.match(r"  boost idle (\d+)ms .*?\) (.*)", ln)
        if m:
            segs = []
            for seg in m.group(2).split(" | "):
                sm = re.match(r"(\d+):([\d.]+)G u([\d.]+) cpu(\S+)", seg)
                if sm:
                    segs.append((int(sm.group(1)), float(sm.group(2)), float(sm.group(3)), sm.group(4)))
            out["boost"].append({"idle": int(m.group(1)), "segs": segs})
            continue
        m = re.match(r"  probe rest (\d+)ms load (\d+)ms workers (\d+)", ln)
        if m:
            out["probe_rest"], out["probe_load"], out["probe_workers"] = (int(m.group(i)) for i in (1, 2, 3))
            continue
        # 0.2.1 は current と counted、0.2.2 以降は current と inload (候補 (b))
        m = re.match(r"    (\d+)ms current ([\d.]+) \(([\d.]+)-([\d.]+)\) (counted|inload) ([\d.]+) \(([\d.]+)-([\d.]+)\)$", ln)
        if m:
            v = [float(m.group(i)) for i in (2, 3, 4, 6, 7, 8)]
            other = m.group(5)
            out["probe"].append({"t": int(m.group(1)), "current": v[0], "current_min": v[1], "current_max": v[2],
                                 "kind": other, other: v[3], other + "_min": v[4], other + "_max": v[5]})
            continue
        m = re.match(r"  probe (\d+) samples: current mean .*", ln)
        if m:  # 集計の行。値は各回の行から求め直す (report)
            out["probe_summary_samples"] = int(m.group(1))
            continue
        m = re.match(r"  cpu(\S+) max(\d+|\?) cap(\d+|\?):", ln)
        if m:
            cluster = {"cpus": m.group(1), "max": m.group(2), "cap": m.group(3), "measures": []}
            out["clusters"].append(cluster)
            continue
        # 0.3.0 から、ms の後に max (いちばん長かった 1 単位) が入る
        m = re.match(r"    (\S+) (\d+)T(\(unpinned\))? ([\d.]+)ms(?: max ([\d.]+)ms)? @([\d.]+)G = ([\d.]+)Mc"
                     r"(?: \| ([\d.]+)GF ([\d.]+)f/c)? cpu(\S+)( error=.*)?", ln)
        if m and cluster is not None:
            cluster["measures"].append({
                "kernel": m.group(1), "threads": int(m.group(2)), "unpinned": bool(m.group(3)),
                "ms": float(m.group(4)), "max": float(m.group(5)) if m.group(5) else None,
                "ghz": float(m.group(6)), "mc": float(m.group(7)),
                "gf": float(m.group(8)) if m.group(8) else None, "fc": float(m.group(9)) if m.group(9) else None,
                "cpus": m.group(10), "error": m.group(11).strip() if m.group(11) else None,
            })
            continue
        if any(k.match(ln) for k in KNOWN_LINES):
            continue
        out["unknown"].append(ln)
    if not out["tests"]:
        out["problems"].append("テストが 1 本も読めない")
    for t in out["tests"]:  # 0.3.0: 窓の行は、ウォームアップ 1 + 本計測 5
        if t.get("format") == "0.3" and len(t["windows"]) != 6:
            out["problems"].append(f"{t['phase']} {t['id']}: 窓の行が {len(t['windows'])} 行 (6 行のはず)")
    # 0.2.0 の診断モードの要約は 10,000 文字で切れていて、末尾 (周波数の行) がない (docs/DESIGN.md §1.7 (8))
    if out["legacy"] and re.search(r"^scores .* diag=yes", "\n".join(lines), flags=re.MULTILINE) \
            and not out.get("freq_line"):
        out["problems"].append("末尾 (周波数の行) がない (切れている)")
    return out


def spread(values):
    mean = statistics.mean(values)
    return mean, (max(values) - min(values)) / mean * 100


def trend(values):
    """窓を追った変化: 最小二乗の傾き × (個数 - 1) ÷ 平均 (%)。窓を追って下がると負になる (V4)。"""
    n = len(values)
    if n < 2:
        return 0.0
    mean_x = (n - 1) / 2
    mean_y = statistics.mean(values)
    sxx = sum((i - mean_x) ** 2 for i in range(n))
    sxy = sum((i - mean_x) * (v - mean_y) for i, v in enumerate(values))
    return sxy / sxx * (n - 1) / mean_y * 100 if mean_y else 0.0


def check_ratios(r):
    """回復の確認の値 ÷ 基準クロック (0.3.0 以降)。採用しなかった回と、確かめ直しの前の値も含める。"""
    if not r.get("baseline"):
        return []
    values = [g for t in r["tests"] for a in [t, *t.get("rejected", [])] for g in a.get("chk", [])]
    return [g / r["baseline"] for g in values]


def ratio_text(ratios):
    low = sum(1 for x in ratios if x < CHECK_RATIO_LINE)
    return f"確認の値 ÷ 基準: {len(ratios)} 個 最小 {min(ratios):.3f} | {CHECK_RATIO_LINE} 未満 {low} 個"


def report_windows(r):
    """0.3.0 (固定時間方式) の要約の、テストごと・診断の報告。"""
    not_recovered = sum(1 for t in r["tests"] if t["not_recovered"])
    budget = sum(1 for t in r["tests"] if t["budget"])
    rejected = sum(len(t["rejected"]) for t in r["tests"])
    print(f"「回復せず」 {not_recovered} 本 | 合計の上限で打ち切り {budget} 本 | 採用しなかった回 {rejected} 回 (V5 (d))")
    ratios = check_ratios(r)
    if ratios:
        print(f"{ratio_text(ratios)} (要約の小数 2 桁の値から。M1)")
    print()
    print("-- テストごと (窓 = ウォームアップ 1 + 本計測 5。npu = 1 単位あたりの時間 ns)")
    for t in r["tests"]:
        line = (f"{t['phase']:9s} {t['id']:18s} npu {t['npu']} ref {t['ref']} score {t['score']} "
                f"spread {t['spread']:.1f}%{' UNSTABLE' if t['unstable'] else ''} attempts {t['attempts']}")
        if t["wait"] is not None:
            line += f" wait {t['wait']} chk {t['chk']}"
            if r.get("baseline") and t["chk"]:
                line += f" (last {t['chk'][-1] / r['baseline'] * 100:.1f}% of baseline)"
            if t["not_recovered"]:
                line += " NOT-RECOVERED"
            if t["budget"]:
                line += " BUDGET"
        if t["touches"]:
            line += f" touches {t['touches']}"
        if t["invalid"]:
            line += " INVALID" + (f" ({t['error']})" if t["error"] else "")
        print(line)
        measured = [w for w in t["windows"] if w["label"] != "W"]
        warm = [w for w in t["windows"] if w["label"] == "W"]
        if measured:
            units = [w["units"] for w in measured]
            npus = [w["npu"] for w in measured]
            falling = all(b < a for a, b in zip(units, units[1:]))
            print(f"    units {units} npu {npus} | 単位数の傾向 {trend(units):+.1f}% "
                  f"{'(窓ごとに下がり続ける)' if falling else ''}(V4)")
            umax = max(w["umax"] for w in measured)
            wrange = ""
            if measured[0]["w_min"] is not None:
                wrange = " | ワーカーごとの単位数 " + " ".join(f"{w['w_min']}-{w['w_max']}" for w in measured)
            print(f"    cpu W {warm[0]['cpus'] if warm else '-'} / 本計測 {sorted({w['cpus'] for w in measured})} (V15)"
                  f" | umax {umax:.2f}ms{wrange}")
        for j in t["rejected"]:
            extra = f" wait {j['wait']} chk {j['chk']}" if j["wait"] is not None else ""
            extra += " NOT-RECOVERED" if j["not_recovered"] else ""
            extra += " BUDGET" if j["budget"] else ""
            extra += f" touches {j['touches']}" if j["touches"] else ""
            extra += " INVALID" if j["invalid"] else ""
            print(f"    rej {j['attempt']}: spread {j['spread']}% npu {j['npu']}{extra}")
    print()
    print("-- ブースト")
    for b in r["boost"]:
        print(f"idle {b['idle']}ms:", " ".join(f"{t}:{g}G/{u}ms/cpu{c}" for t, g, u, c in b["segs"]))
    print()
    report_probe(r)
    print("-- クラスタ")
    for c in r["clusters"]:
        for m in c["measures"]:
            extra = f" {m['gf']}GF {m['fc']}f/c" if m["gf"] else ""
            err = f" {m['error']}" if m["error"] else ""
            mx = f" max {m['max']}ms" if m["max"] is not None else ""
            print(f"cpu{c['cpus']:4s} max{c['max']} {m['kernel']:10s} {m['threads']}T{'(unpinned)' if m['unpinned'] else ''} "
                  f"{m['ms']}ms{mx} @{m['ghz']}G {m['mc']}Mc{extra} cpu{m['cpus']}{err}")
    v21 = [(c, m) for c in r["clusters"] for m in c["measures"] if m["kernel"] in ("sieve1m", "matmul576p")]
    if v21:
        print()
        print("-- スコア対象の単位 (V21。規則 4: 最も遅いコアで 1 単位が 10 ms 以下。max はいちばん長かった 1 単位)")
        for c, m in v21:
            label = "篩 上限 100 万の 1 回" if m["kernel"] == "sieve1m" else "行列積 n=576 の 1 片"
            worst = m["max"] if m["max"] is not None else m["ms"]
            print(f"cpu{c['cpus']:4s} {m['threads']}T{'(unpinned)' if m['unpinned'] else ''} {label}: 平均 {m['ms']:.2f} ms "
                  f"max {worst:.2f} ms ({worst / 10 * 100:.0f}% of 10 ms){'  > 10 ms' if worst > 10 else ''}")
    report_sieve_variants(r)
    print()


def report_sieve_variants(r):
    """篩の変種 (0.4.0。sieve1m@0〜@48。最内ループの位置だけをずらしたもの) の差 (docs/DESIGN.md §6 V24)。"""
    rows = []
    for c in r["clusters"]:
        for threads in sorted({m["threads"] for m in c["measures"]}):
            ms = {m["kernel"]: m for m in c["measures"] if m["threads"] == threads}
            var = [(k, ms[k]) for k in ("sieve1m@0", "sieve1m@16", "sieve1m@32", "sieve1m@48") if k in ms]
            if var:
                rows.append((c, threads, ms.get("sieve1m"), var))
    if not rows:
        return
    print()
    print("-- 篩の変種 (V24。上限 100 万。最内ループの位置を 0/16/32/48 バイトずらした。差 = (最大 - 最小) / 最小)")
    for c, threads, base, var in rows:
        vals = [m["ms"] for _, m in var]
        spread = (max(vals) - min(vals)) / min(vals) * 100 if min(vals) > 0 else 0.0
        flags = "".join(" (unpinned)" for _, m in var[:1] if any(x["unpinned"] for _, x in var))
        text = " ".join(f"{k.split('@')[1]}:{m['ms']:.2f}" for k, m in var)
        b = f" | sieve1m {base['ms']:.2f}" if base else ""
        print(f"cpu{c['cpus']:4s} {threads}T{flags} ms/unit {text}{b} | 差 {spread:.1f}%")


def report_probe(r):
    if not r["probe"]:
        return
    print(f"-- 状態を確かめるクロック (V22): rest {r.get('probe_rest')}ms load {r.get('probe_load')}ms "
          f"workers {r.get('probe_workers')}")
    n = len(r["probe"])
    series = [("current", "current"), ("(a) current-max", "current_max")]
    if all(p["kind"] == "inload" for p in r["probe"]):  # 0.2.2 以降
        series += [("(b) inload", "inload"), ("inload-max", "inload_max")]
    else:  # 0.2.1
        series += [("counted", "counted")]
    cols = []
    for label, key in series:
        values = [p[key] for p in r["probe"] if p.get(key, 0) > 0]
        if values:
            mean, rng = spread(values)
            cols.append(f"{label} mean {mean:.3f} range {rng:.1f}%")
    print(f"{n} samples: " + " | ".join(cols) + " (range = (max-min)/mean。目標は 2% 以内)")
    if r.get("probe_summary_samples") not in (None, n):
        print(f"!! probe の集計の行は {r['probe_summary_samples']} 個、各回の行は {n} 個")
    print()


def report(r):
    print(f"===== {r['key']}")
    print(f"files {r['paths']} | parts {r['parts']}/{r['total_parts']} | body {r['chars']} chars")
    for p in r["problems"]:
        print(f"!! {p}")
    for ln in r["unknown"]:
        print(f"?? {ln}")
    if "device" in r:
        print(f"device {r['device']}")
    if "os" in r:
        print(f"os {r['os']}")
    if "max_mhz" not in r:
        print("(先頭の情報がない。パートが欠けている可能性がある)")
        print()
        return
    print(f"topology max_mhz {r['max_mhz']} | capacity {r['capacity']}")
    if r.get("format") == "0.3":  # V5 (d): 開始のタッチ直後のクロック -> 開始待ち -> 基準クロック
        ratio = r["baseline"] / r["start_touch"] if r["start_touch"] > 0 else 0.0
        print(f"clock touch {r['start_touch']} -> wait {r['start_wait']}ms -> baseline {r['baseline']} "
              f"(baseline/touch {ratio:.3f}) | recheck used {r['recheck_used']}/{r['recheck_budget']}ms")
    mean = f" (max-worker, mean {r['baseline_mean']})" if "baseline_mean" in r else ""
    print(f"baseline {r['baseline']}{mean} | precondition {r['precondition_ms']}ms -> {r['precondition_ghz']} {r['settled']}")
    status = "valid" if r.get("valid") else "INVALID"
    if r.get("cancelled"):
        status += " CANCELLED"
    if r.get("interrupted") is not None:
        status += f" INTERRUPTED({r['interrupted']})"
    print(f"result {status}")
    if "touches" in r:  # 0.2.2 以降 (V26)
        by_test = ", ".join(f"{t['phase']} {t['id']} {t['touches']}" for t in r["tests"] if t["touches"])
        print(f"input touches {r['touches']} at_ms {r['touch_ms']} | tests with touches: {by_test or '-'}")
    caps = {run["cap"] for t in r["tests"] for run in t["runs"]}
    print("cap (scaling_max_freq) の種類:", caps, *(["((max) = 最大周波数と同じ)"] if "(max)" in caps else []))
    print()
    if any(t.get("format") == "0.3" for t in r["tests"]):
        report_windows(r)
        return
    print("-- テストごと (本計測 5 回)")
    for t in r["tests"]:
        runs = [x for x in t["runs"] if x["label"] != "W"]
        ms = [x["ms"] for x in runs] or [0.0]
        line = (f"{t['phase']:9s} {t['id']:18s} median {t['median']:6.1f} min {min(ms):6.1f} max {max(ms):6.1f} "
                f"spread {t['spread']:4.1f}%{' UNSTABLE' if t['unstable'] else ''} attempts {t['attempts']}")
        if t["wait"] is not None:
            line += f" wait {t['wait']} rec {t['rec']}"
            if r.get("baseline"):
                line += f" ({t['rec'] / r['baseline'] * 100:.1f}% of baseline)"
            if t["not_recovered"]:
                line += " NOT-RECOVERED"
        print(line)
        if "cond_after" in t:
            c = t["cond_after"]
            print(f"    cond after: thermal={c.get('thermal_status', c.get('thermal_state', '?'))} "
                  f"temp={c.get('battery_temp_c', '?')} headroom={c.get('thermal_headroom_10s', '?')}")
        if not runs:
            continue
        if t["threads"] == 1 and all("units_ms" in x for x in t["runs"]):
            first = [x["units_ms"][0] for x in runs]
            rest = [u for x in runs for u in x["units_ms"][1:]]
            w = t["runs"][0]
            if rest:
                print(f"    unit ms: 1 個目 {statistics.mean(first):.2f} / 2 個目以降 {statistics.mean(rest):.2f} "
                      f"(min {min(rest):.1f} max {max(rest):.1f}) -> 1 個目の遅れ "
                      f"{(statistics.mean(first) / statistics.mean(rest) - 1) * 100:+.2f}% | "
                      f"W: 1 個目 {w['units_ms'][0]} cpu{w['cpus']} | 本計測の cpu {sorted({x['cpus'] for x in runs})}")
        else:
            for x in t["runs"]:
                if "busy_min" not in x:
                    continue
                ratio = x["busy_min"] / x["ms"]
                print(f"    {x['label']:2s} {x['ms']:6.1f}ms cpu{x['cpus']:9s} units {x['units_min']}-{x['units_max']} "
                      f"busy {x['busy_min']:6.1f}-{x['busy_max']:6.1f} busy_min/elapsed {ratio:.2f}"
                      f"{'  <0.7' if ratio < 0.7 else ''} ghz {x['ghz_before']:.2f}>{x['ghz_after']:.2f} cur {x['cur']}")
    print()
    print("-- 全コアのプローブ (回復の確認)")
    recs = [t["rec"] for t in r["tests"] if t["rec"] is not None]
    if recs and r.get("baseline"):
        print("rec:", recs, "min/baseline", f"{min(recs) / r['baseline']:.3f}",
              "max/baseline", f"{max(recs) / r['baseline']:.3f}")
    print()
    print("-- ブースト")
    for b in r["boost"]:
        print(f"idle {b['idle']}ms:", " ".join(f"{t}:{g}G/{u}ms/cpu{c}" for t, g, u, c in b["segs"]))
    print()
    report_probe(r)
    print("-- クラスタ")
    for c in r["clusters"]:
        for m in c["measures"]:
            extra = f" {m['gf']}GF {m['fc']}f/c" if m["gf"] else ""
            err = f" {m['error']}" if m["error"] else ""
            print(f"cpu{c['cpus']:4s} max{c['max']} {m['kernel']:9s} {m['threads']}T{'(unpinned)' if m['unpinned'] else ''} "
                  f"{m['ms']}ms @{m['ghz']}G {m['mc']}Mc{extra} cpu{m['cpus']}{err}")
    v21 = [(c, m) for c in r["clusters"] for m in c["measures"] if m["kernel"] in ("sieve1m", "matmul576")]
    if v21:
        print()
        print("-- 単位の案 (V21。規則 4: 最も遅いコアで 1 単位が 10 ms 以下)")
        for c, m in v21:
            unit = m["ms"] if m["kernel"] == "sieve1m" else m["ms"] / 81
            label = "篩 上限 100 万の 1 回" if m["kernel"] == "sieve1m" else "行列積 n=576 の 1/81 (1 回 ÷ 81 の換算)"
            print(f"cpu{c['cpus']:4s} {m['threads']}T{'(unpinned)' if m['unpinned'] else ''} {label}: {unit:.2f} ms"
                  f"{'  > 10 ms' if unit > 10 else ''}")
    print()


def main():
    ap = argparse.ArgumentParser(description="MobileBench の要約テキストを読み、実機検証の観点の数値を出す")
    ap.add_argument("--strict", action="store_true",
                    help="「!!」の問題、テストのない実行、解釈できない行があれば終了コード 1 にする")
    ap.add_argument("files", nargs="+")
    args = ap.parse_args()
    results = [parse(*x) for x in split_runs(args.files)]
    for r in results:
        report(r)
    # まとめ: 全コアのプローブのばらつき (回復の確認と事前負荷に使われた値)。求め方の違う版の値は混ぜない
    for kind in ("all-core", "max-worker"):
        probes = []
        for r in results:
            if r["check_clock"] != kind:
                continue
            if "baseline" in r:
                probes += [r["baseline"], r["precondition_ghz"]]
            probes += [t["rec"] for t in r["tests"] if t["rec"] is not None]
        if len(probes) < 2:
            continue
        mean = statistics.mean(probes)
        sd = statistics.stdev(probes)
        label = " (ワーカーごとの最大)" if kind == "max-worker" else ""
        print(f"全コアのプローブ{label} {len(probes)} 個: mean {mean:.3f} sd {sd:.3f} (CV {sd / mean * 100:.1f}%) "
              f"min {min(probes)} max {max(probes)} range {(max(probes) - min(probes)) / mean * 100:.1f}%")
    # まとめ (0.3.0 以降): 回復の確認と事前負荷 (docs/PHASE2_PLAN.md M1)。求め方の違う版は分けて出す
    for kind in ("all-core", "max-worker"):
        runs = [r for r in results if r.get("format") == "0.3" and r["check_clock"] == kind]
        ratios = [x for r in runs for x in check_ratios(r)]
        if len(runs) < 2 or not ratios:
            continue
        # 事前負荷の前に中断した回 (0ms) は、事前負荷の集計に入れない
        pre = [(r["precondition_ms"], r["settled"]) for r in runs if r["precondition_ms"] > 0]
        pre_text = (f"事前負荷 {min(pre)[0]}-{max(pre)[0]}ms、落ち着かず {sum(1 for _, s in pre if s != 'settled')} 回"
                    if pre else "事前負荷 -")
        print(f"回復の確認と事前負荷 ({kind}、{len(runs)} 回の実行): "
              f"「回復せず」 {sum(1 for r in runs for t in r['tests'] if t['not_recovered'])} 本 | {ratio_text(ratios)} | "
              f"{pre_text} (M1)")
    # まとめ (0.3.0): 実行をまたいだスコアの変動係数 (V14。3 回以上あるとき。目標はピーク 2%、持続 3%)。
    # 「回復せず」の付いた回を除いた値も並べる (docs/PHASE1_PLAN.md K1)
    scores = {}
    for r in results:
        for t in r["tests"]:
            if t.get("format") == "0.3" and not t["invalid"]:
                scores.setdefault((t["phase"], t["id"]), []).append((t["score"], t["not_recovered"]))
        for ph, v in r.get("phase_scores", {}).items():
            if any(t.get("format") == "0.3" for t in r["tests"]) and r.get("valid"):
                scores.setdefault((ph, "(phase score)"), []).append((v, False))
    if any(len(v) >= 3 for v in scores.values()):
        print("-- 実行をまたいだスコア (V14。変動係数 = 標準偏差 (n - 1) ÷ 平均。目標はピーク 2% 以下、持続 3% 以下)")
        for (ph, tid), v in scores.items():
            if len(v) < 3:
                continue
            target = 2.0 if ph == "peak" else 3.0

            def cv(values):
                mean = statistics.mean(values)
                return mean, statistics.stdev(values) / mean * 100 if mean else 0.0

            mean, c = cv([x for x, _ in v])
            line = (f"{ph:9s} {tid:18s} n {len(v)} mean {mean:.1f} CV {c:.2f}%"
                    f"{'' if c <= target else f'  > {target:.0f}%'}")
            kept = [x for x, nr in v if not nr]
            if len(kept) != len(v):
                line += (f" | 「回復せず」を除く n {len(kept)}" +
                         (f" mean {cv(kept)[0]:.1f} CV {cv(kept)[1]:.2f}%" if len(kept) >= 3 else " (3 回未満)"))
            print(line)
        print()
    # まとめ: テストごとの中央値の回ごとの差
    by = {}
    for r in results:
        for t in r["tests"]:
            by.setdefault((t["phase"], t["id"]), []).append(t["median"])
    print("-- 回ごとの中央値")
    for k, v in by.items():
        d = (max(v) - min(v)) / min(v) * 100 if min(v) > 0 else 0.0
        print(f"{k[0]:9s} {k[1]:18s} {v} 差 {d:.1f}%")
    bad = [r for r in results if r["problems"] or r["unknown"]]
    if bad:
        print()
        print("-- 検査")
        for r in bad:
            print(f"{r['key']}: 問題 {len(r['problems'])} 件、解釈できない行 {len(r['unknown'])} 行")
        if args.strict:
            sys.exit(1)


if __name__ == "__main__":
    main()
