#!/usr/bin/env python3
"""Android の NDK ビルドで core が「フラグプロファイル 2」でコンパイルされたか検査する。

AGP が生成する compile_commands.json を読み、core/ 配下の全ソースについて
  - 最後に指定された -O フラグが -O2 であること
  - -ffp-contract=on と MB_FLAGS_PROFILE=2 が付いていること
  - arm64-v8a(--target=aarch64-…)なら -mcpu=generic と -mfix-cortex-a53-835769 が付き、ほかの -mcpu / -march / -mtune が
    ないこと。x86_64 には付かないこと(0.4.0。core/cmake/MobileBenchFlags.cmake)
を確認する。iOS 側は check_ios_flags.py が同じ検査をする。
"""
import glob
import json
import re
import shlex
import sys

files = glob.glob("android/app/.cxx/**/compile_commands.json", recursive=True)
if not files:
    sys.exit("compile_commands.json not found under android/app/.cxx")

checked = 0
aarch64 = 0
errors = []
for path in files:
    for entry in json.load(open(path)):
        src = entry["file"].replace("\\", "/")
        if "/core/src/" not in src:
            continue
        args = entry.get("arguments") or shlex.split(entry["command"])
        opts = [a for a in args if re.fullmatch(r"-O[0-3sz]?", a)]
        problems = []
        if not opts or opts[-1] != "-O2":
            problems.append(f"optimization={opts}")
        if "-ffp-contract=on" not in args:
            problems.append("missing -ffp-contract=on")
        if "-DMB_FLAGS_PROFILE=2" not in args:
            problems.append("missing -DMB_FLAGS_PROFILE=2")
        target = next((a.split("=", 1)[1] for a in args if a.startswith("--target=")), "")
        if not target:
            target = next((args[i + 1] for i, a in enumerate(args[:-1]) if a in ("-target", "--target")), "")
        cpu = [a for a in args if re.fullmatch(r"-m(cpu|arch|tune)=.*", a)]
        a53 = "-mfix-cortex-a53-835769" in args
        if target.startswith("aarch64"):
            aarch64 += 1
            if cpu != ["-mcpu=generic"]:
                problems.append(f"cpu={cpu} (arm64-v8a は -mcpu=generic だけであること)")
            if not a53:
                problems.append("missing -mfix-cortex-a53-835769")
        elif cpu or a53:
            problems.append(f"AArch64 用のフラグが {target or '?'} 向けにある")
        if problems:
            errors.append(f"{src}: {', '.join(problems)}")
        checked += 1

print(f"checked {checked} core compile commands in {len(files)} file(s) (arm64-v8a: {aarch64})")
if checked == 0:
    sys.exit("no core sources found in compile_commands.json")
if aarch64 == 0:
    sys.exit("no arm64-v8a core sources found in compile_commands.json")
if errors:
    print("\n".join(errors))
    sys.exit(1)
print("OK: all core sources use flag profile 2 (-O2 -ffp-contract=on; arm64-v8a: -mcpu=generic -mfix-cortex-a53-835769)")
