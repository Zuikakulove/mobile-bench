#!/usr/bin/env python3
"""コアより多いワーカーが動くときの、固定時間方式の窓の数え方の誤差の見積もり(docs/PHASE1_PLAN.md P7 の PR-D)。

条件は HONOR 端末のマルチ: 8 本のワーカーが 6 コアで動く(docs/DESIGN.md §1.8 (3))。単位は篩が 1.03〜1.13 ms、
行列積の片が 0.90 ms(§1.8 (1))。窓は 200 ms × 6(ウォームアップ 1 + 本計測 5)。数え方は core/src/window_recorder.h
(docs/PHASE1_PLAN.md P3.2)と同じ。

PR-C の模型(core/tests/test_windows.cpp の shared_cores)は、ワーカーが決まった周期で「動く / 待つ」を繰り返し、
位相を固定していた。ここでは、スケジューラの模型を乱数で動かし、回ごとに位相とタイムスライスの長さを変えて、
「5 窓の中央値 ÷ 真のスループット」の回ごとのばらつき(スコアの変動係数への寄与)を求める。

スケジューラの模型(どれも推測。実機のスケジューラそのものではない):
  - global : 全体で 1 本の待ち行列。スライスが切れたら列の後ろに回り、先頭のワーカーがそのコアに入る
  - percore: コアごとの待ち行列(2 本のコアでは交互に動く)。mig > 0 なら、平均 mig ms ごとに、
             待っているワーカーを 1 本、1 本だけのコアへ移す(負荷の分散を模す)
  - q      : タイムスライスの長さ(ms)。各スライスは q × U(1 - jit, 1 + jit)
真のスループット = コア数 ÷ 単位の時間(コアは常に埋まっている。切り替えの費用とキャッシュの影響は入れない)。
数え方の誤差だけを見るための模型で、周波数の変化は入れない。

使い方: python3 -I simulate_oversubscription.py [乱数の種 (既定 1)] [条件ごとの回数 (既定 300)]
"""
import random, statistics, sys, heapq

MS = 1.0  # 時間の単位は ms
WINDOW = 200.0
NWIN = 6  # ウォームアップ 1 + 本計測 5


def sched_global_rr(rng, n, cores, q, jit, horizon):
    """全体で 1 本の待ち行列。スライスが切れたら列の後ろに回る。各ワーカーの動いた区間の列を返す。"""
    runs = [[] for _ in range(n)]
    order = list(range(n)); rng.shuffle(order)
    queue = order[cores:]
    heap = []  # (end, core, task, start)
    for c, t in enumerate(order[:cores]):
        st = rng.uniform(0, 0.1)
        heapq.heappush(heap, (st + q * rng.uniform(1 - jit, 1 + jit) * rng.uniform(0, 1) + 0.05, c, t, st))
    while heap:
        end, c, t, st = heapq.heappop(heap)
        runs[t].append((st, end))
        if end > horizon:
            continue
        queue.append(t)
        nt = queue.pop(0)
        heapq.heappush(heap, (end + q * rng.uniform(1 - jit, 1 + jit), c, nt, end))
    return runs


def sched_percore(rng, n, cores, q, jit, horizon, mig_ms):
    """コアごとの待ち行列 (順番に回す)。mig_ms > 0 なら、平均 mig_ms ごとに、
    2 本以上のコアから待っているワーカーを 1 本、1 本だけのコアへ移す。"""
    runs = [[] for _ in range(n)]
    tasks = list(range(n)); rng.shuffle(tasks)
    rq = [[] for _ in range(cores)]
    for i, t in enumerate(tasks):
        rq[i % cores].append(t)
    # 各コア: 現在動いているワーカーとスライスの終わり
    cur = [None] * cores
    t_now = 0.0
    events = []
    for c in range(cores):
        t = rq[c].pop(0)
        st = rng.uniform(0, 0.1)
        end = st + (q * rng.uniform(1 - jit, 1 + jit) * rng.uniform(0.0, 1.0) + 0.05 if rq[c] else horizon + 10)
        cur[c] = (t, st)
        heapq.heappush(events, (end, 0, c))
    next_mig = rng.expovariate(1.0 / mig_ms) if mig_ms > 0 else float('inf')
    gen = [0] * cores
    while events:
        if next_mig < events[0][0] and next_mig < horizon:
            tm = next_mig
            next_mig += rng.expovariate(1.0 / mig_ms)
            src = [c for c in range(cores) if rq[c]]
            dst = [c for c in range(cores) if not rq[c]]
            if src and dst:
                s = rng.choice(src); d = rng.choice(dst)
                t = rq[s].pop(rng.randrange(len(rq[s])))
                rq[d].append(t)
                # 移した先のコアは、今動いているワーカーのスライスを決め直す
                gen[d] += 1
                heapq.heappush(events, (tm + q * rng.uniform(1 - jit, 1 + jit) * rng.uniform(0, 1), gen[d], d))
                if not rq[s]:
                    gen[s] += 1
                    heapq.heappush(events, (horizon + 10, gen[s], s))
            continue
        end, g, c = heapq.heappop(events)
        if g != gen[c]:
            continue
        t, st = cur[c]
        if end > horizon:
            runs[t].append((st, end))
            continue
        if not rq[c]:
            # 1 本だけ: 動き続ける
            heapq.heappush(events, (horizon + 10, gen[c], c))
            continue
        runs[t].append((st, end))
        rq[c].append(t)
        nt = rq[c].pop(0)
        cur[c] = (nt, end)
        heapq.heappush(events, (end + q * rng.uniform(1 - jit, 1 + jit), gen[c], c))
    for r in runs:
        r.sort()
    return runs


def measure(runs, unit_fn, bounds):
    """P3.2 の数え方。ワーカーごとの窓の (units, ns) を返す"""
    out = []
    for r in runs:
        if not r:
            out.append([(0, 0)] * len(bounds)); continue
        start = r[0][0]
        k = 0; split = start; units = 0
        wins = []
        need = unit_fn(); idx = 0
        seg_i = 0; pos = r[0][0]
        done = False
        while not done and seg_i < len(r):
            s, e = r[seg_i]
            if pos < s: pos = s
            avail = e - pos
            if need <= avail:
                pos += need
                units += 1
                need = unit_fn()
                if pos >= bounds[k]:
                    wins.append((units, pos - split)); split = pos; units = 0; k += 1
                    while k < len(bounds) and pos >= bounds[k]:
                        wins.append((0, 0)); k += 1
                    if k >= len(bounds):
                        done = True
            else:
                need -= avail
                seg_i += 1
                if seg_i < len(r):
                    pos = r[seg_i][0]
        while len(wins) < len(bounds):
            wins.append((0, 0))
        out.append(wins)
    return out


def one_run(rng, model, q, jit, u_fn, u_mean, mig=0.0, n=8, cores=6):
    horizon = WINDOW * NWIN + 50
    if model == 'global':
        runs = sched_global_rr(rng, n, cores, q, jit, horizon)
    else:
        runs = sched_percore(rng, n, cores, q, jit, horizon, mig)
    bounds = [WINDOW * (k + 1) for k in range(NWIN)]
    rec = measure(runs, u_fn, bounds)
    truth = cores / u_mean
    ratios = []
    for k in range(1, NWIN):
        thr = sum(w[k][0] / w[k][1] for w in rec if w[k][1] > 0)
        ratios.append(thr / truth)
    return ratios


def main():
    seed = int(sys.argv[1]) if len(sys.argv) > 1 else 1
    reps = int(sys.argv[2]) if len(sys.argv) > 2 else 300
    rng = random.Random(seed)
    cases = []
    for u_name, u in (('sieve 1.03', 1.03), ('sieve 1.13', 1.13), ('matmul 0.90', 0.90)):
        for model, mig in (('global', 0.0), ('percore', 0.0), ('percore', 20.0), ('percore', 5.0)):
            for q in (1.0, 3.0, 6.0, 12.0):
                cases.append((u_name, u, model, mig, q))
    print('unit        model      mig   q   | window min..max  | median: mean   sd     min..max')
    for u_name, u, model, mig, q in cases:
        if u_name.startswith('matmul'):
            # 9 片に 1 回ずつ、+5% (ゼロ埋め) と +8% (照合) の片が入る (P3.21 (3) の試作の値の範囲)
            cnt = [0]
            base = u / (1 + (0.05 + 0.08) / 9)
            def u_fn(cnt=cnt, base=base):
                p = cnt[0] % 9; cnt[0] += 1
                return base * (1.05 if p == 0 else 1.08 if p == 8 else 1.0)
            u_mean = u
        else:
            u_fn = lambda u=u: u
            u_mean = u
        meds = []; wmin = 9; wmax = 0
        for _ in range(reps):
            r = one_run(rng, model, q, 0.2, u_fn, u_mean, mig)
            wmin = min(wmin, min(r)); wmax = max(wmax, max(r))
            meds.append(sorted(r)[2])
        print(f'{u_name:11s} {model:8s} {mig:5.0f} {q:4.0f} | {wmin:.4f}..{wmax:.4f} | {statistics.mean(meds):.4f} {statistics.stdev(meds)*100:.3f}% {min(meds):.4f}..{max(meds):.4f}')


if __name__ == '__main__':
    main()
