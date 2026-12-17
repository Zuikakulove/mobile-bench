#!/usr/bin/env python3
"""iOS の Xcode ビルドで core が「フラグプロファイル 2」でコンパイルされたか検査する(docs/PHASE2_PLAN.md P3.6 の 1)。

xcodebuild のログ(標準出力をそのまま保存したもの)から、core/src の下のソースをコンパイルしたコマンドを取り出し、
各ソースについて
  - -O の指定が -O2 だけであること(ほかの -O がないこと)
  - -ffp-contract=on と -DMB_FLAGS_PROFILE=2 が付いていること
  - arm64 向け(-target arm64-…)なら、-mcpu=generic と -mfix-cortex-a53-835769 が付き、ほかの -mcpu / -march / -mtune が
    ないこと(0.4.0。core/cmake/MobileBenchFlags.cmake と同じ。シミュレータの x86_64 向けには付かないこと)
を確かめる。check_android_flags.py と同じ考え方で、違えば終了コード 1 で終わる。
あわせて、リポジトリの core/src の下の .cpp が、すべてコンパイルされたことを確かめる(ログの取り違えや、
差分ビルドでコンパイルが飛ばされた場合に、検査が空振りしないようにする)。

Xcode は、コマンドの一部を応答ファイル(引数の "@ファイル")に入れることがある。応答ファイルは中身を展開してから調べる
(ビルドの後、同じ場所にあること)。

使い方:
  python3 -I check_ios_flags.py --log xcodebuild.log --repo-root . [--print-target-cpu cpu_matmul.cpp]

--print-target-cpu: 指定した名前のソースのコンパイルのコマンドに -### を付けて実行し、コンパイラの既定の対象 CPU
(-target-cpu)と、有効になる機能(-target-feature)を出す(docs/DESIGN.md §6 C1)。コンパイルはしない。
"""
import argparse
import os
import re
import shlex
import subprocess
import sys

# コンパイルのコマンドの行: clang か clang++ の実行ファイル(パスつき)で始まり、-c でソースを渡すもの
COMPILER_RE = re.compile(r"(^|/)clang(\+\+)?$")
OPT_RE = re.compile(r"-O([0-3sz]|fast)?")
PROFILE = "2"
AARCH64_FLAGS = ["-mcpu=generic", "-mfix-cortex-a53-835769"]
CPU_RE = re.compile(r"-m(cpu|arch|tune)=.*")


def target_of(args):
    for i, a in enumerate(args[:-1]):
        if a in ("-target", "--target"):
            return args[i + 1]
    return next((a.split("=", 1)[1] for a in args if a.startswith("--target=")), "")


def expand_response_files(args, cwd, depth=0):
    """引数の中の "@ファイル" を、ファイルの中身で置き換える(入れ子も展開する)。"""
    if depth > 8:
        raise SystemExit("ERROR: 応答ファイルの入れ子が深すぎる")
    out = []
    for a in args:
        if a.startswith("@") and len(a) > 1:
            path = a[1:]
            if not os.path.isabs(path):
                path = os.path.join(cwd, path)
            if not os.path.exists(path):
                raise SystemExit(f"ERROR: 応答ファイルがない: {path}(ビルドの後に、同じ場所で実行すること)")
            with open(path, encoding="utf-8") as f:
                out += expand_response_files(shlex.split(f.read()), cwd, depth + 1)
        else:
            out.append(a)
    return out


def parse_log(path):
    """xcodebuild のログ -> [(cwd, 展開前の引数, ソースのパス)]。core/src の下のソースだけ。"""
    commands = []
    cwd = None
    with open(path, encoding="utf-8", errors="replace") as f:
        for raw in f:
            line = raw.strip()
            if not line:
                continue
            if line.startswith("cd "):
                try:
                    cwd = shlex.split(line[3:])[0]
                except ValueError:
                    cwd = line[3:].strip()
                continue
            if "/core/src/" not in line or " -c " not in line:
                continue
            try:
                args = shlex.split(line)
            except ValueError:
                continue
            if not args or not COMPILER_RE.search(args[0]):
                continue
            src = None
            for i, a in enumerate(args[:-1]):
                if a == "-c":
                    src = args[i + 1]
            if src is None or "/core/src/" not in src.replace("\\", "/"):
                continue
            commands.append((cwd or os.getcwd(), args, src))
    return commands


def check(args):
    problems = []
    opts = [a for a in args if OPT_RE.fullmatch(a)]
    if opts != ["-O2"] * len(opts) or not opts:
        problems.append(f"optimization={opts}(-O2 だけであること)")
    if "-ffp-contract=on" not in args:
        problems.append("missing -ffp-contract=on")
    defines = set()
    for i, a in enumerate(args):
        if a == "-D" and i + 1 < len(args):
            defines.add(args[i + 1])
        elif a.startswith("-D"):
            defines.add(a[2:])
    if f"MB_FLAGS_PROFILE={PROFILE}" not in defines:
        problems.append(f"missing -DMB_FLAGS_PROFILE={PROFILE}")
    cpu = [a for a in args if CPU_RE.fullmatch(a)]
    a53 = "-mfix-cortex-a53-835769" in args
    if target_of(args).startswith(("arm64-", "aarch64-")):
        if cpu != ["-mcpu=generic"]:
            problems.append(f"cpu={cpu}(arm64 向けは -mcpu=generic だけであること)")
        if not a53:
            problems.append("missing -mfix-cortex-a53-835769")
    elif cpu or a53:
        problems.append(f"arm64 以外の向けに AArch64 用のフラグがある({cpu + (['-mfix-cortex-a53-835769'] if a53 else [])})")
    return problems


def print_target_cpu(cwd, args, src):
    """コンパイルのコマンドに -### を付けて実行し、-cc1 に渡る対象 CPU と機能を出す。"""
    cmd = list(args) + ["-###"]
    res = subprocess.run(cmd, cwd=cwd, capture_output=True, text=True)
    jobs = res.stderr + res.stdout
    cc1 = next((ln for ln in jobs.splitlines() if '"-cc1"' in ln), None)
    print(f"-- -### の結果 ({os.path.basename(src)})")
    print(f"compiler: {args[0]}")
    target = next((args[i + 1] for i, a in enumerate(args[:-1]) if a in ("-target", "--target")), None)
    if target is None:
        target = next((a.split("=", 1)[1] for a in args if a.startswith("--target=")), "(指定なし)")
    print(f"-target (コマンド): {target}")
    if cc1 is None:
        print(jobs)
        raise SystemExit("ERROR: -### の出力に -cc1 の行がない")
    toks = shlex.split(cc1)
    def values(flag):
        return [toks[i + 1] for i, t in enumerate(toks[:-1]) if t == flag]
    print(f"-triple: {' '.join(values('-triple'))}")
    print(f"-target-cpu: {' '.join(values('-target-cpu')) or '(なし)'}")
    feats = values("-target-feature")
    print(f"-target-feature ({len(feats)} 個): {' '.join(feats)}")


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--log", required=True, help="xcodebuild の出力を保存したファイル")
    ap.add_argument("--repo-root", default=".", help="リポジトリの最上位(core/src の .cpp を数える)")
    ap.add_argument("--print-target-cpu", metavar="NAME", help="このファイル名のソースの -target-cpu を出す")
    args = ap.parse_args()

    commands = parse_log(args.log)
    core_src = os.path.join(args.repo_root, "core", "src")
    expected = set()
    for dirpath, _, files in os.walk(core_src):
        for name in files:
            if name.endswith(".cpp"):
                expected.add(os.path.relpath(os.path.join(dirpath, name), core_src).replace("\\", "/"))

    errors = []
    seen = set()
    for cwd, raw_args, src in commands:
        full = expand_response_files(raw_args, cwd)
        rel = src.replace("\\", "/").split("/core/src/", 1)[1]
        seen.add(rel)
        n_resp = sum(1 for a in raw_args if a.startswith("@"))
        problems = check(full)
        opts = [a for a in full if OPT_RE.fullmatch(a)] + [a for a in full if CPU_RE.fullmatch(a)] + \
            [a for a in full if a == "-mfix-cortex-a53-835769"]
        print(f"  core/src/{rel}: {target_of(full) or '?'} {' '.join(opts)} | 応答ファイル {n_resp} 個 | {'NG: ' + ', '.join(problems) if problems else 'OK'}")
        if problems:
            errors.append(f"core/src/{rel}: {', '.join(problems)}")

    print(f"checked {len(commands)} core compile commands ({len(seen)} sources) in {args.log}")
    missing = sorted(expected - seen)
    if not commands:
        errors.append("ログに core/src のコンパイルのコマンドがない(差分ビルドで飛ばされたか、ログの形が変わった)")
    elif missing:
        errors.append(f"コンパイルのコマンドが見つからない core/src のソース: {', '.join(missing)}")

    if args.print_target_cpu:
        hit = [c for c in commands if os.path.basename(c[2]) == args.print_target_cpu]
        if not hit:
            errors.append(f"--print-target-cpu: {args.print_target_cpu} のコンパイルのコマンドがない")
        else:
            print_target_cpu(*hit[0])

    if errors:
        print("\n".join(errors))
        sys.exit(1)
    print(f"OK: all core sources use flag profile {PROFILE} (-O2 -ffp-contract=on -DMB_FLAGS_PROFILE={PROFILE}, "
          f"arm64: {' '.join(AARCH64_FLAGS)})")


if __name__ == "__main__":
    main()
