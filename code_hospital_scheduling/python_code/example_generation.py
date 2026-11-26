import os
import uuid
from pathlib import Path
import pandas as pd
from datetime import datetime, timedelta
from shift_decompress import *
from rule_generation import write_rules, ASSOCIATION_PAIRS

def filter_shift_by_week(df, target_n, verbose=True):
    """
    按周顺序、按 M → W → D 分层加入，超出 target_n 时删除当前层时间最晚的行。
    计数单位为展开后的行数。
    """
    if target_n <= 0 or df is None or len(df) == 0:
        return df.iloc[0:0].copy() if df is not None else pd.DataFrame()

    df = df.copy()
    df["week_id"] = pd.to_numeric(df["week_id"], errors="coerce")
    df = df[df["week_id"].notna()].copy()
    df["week_id"] = df["week_id"].astype(int)
    weeks = sorted(df["week_id"].unique())

    kept_idx = []
    total = 0
    log = []

    for w in weeks:
        week_df = df[df["week_id"] == w]
        m_rows = week_df[week_df["type"] == "M"].sort_values(["begin_time", "id"])
        w_rows = week_df[week_df["type"] == "W"].sort_values(["begin_time", "id"])
        d_rows = week_df[week_df["type"] == "D"].sort_values(["begin_time", "id"])
        week_total = len(m_rows) + len(w_rows) + len(d_rows)

        if total + week_total <= target_n:
            kept_idx.extend(week_df.index.tolist())
            total += week_total
            log.append(f"[W{w}] 整周保留 {week_total} 行，累计 {total}")
            if total == target_n:
                break
            continue

        need = target_n - total
        if len(m_rows) >= need:
            keep = m_rows.iloc[:need].index.tolist()
            kept_idx.extend(keep)
            total += len(keep)
            log.append(f"[W{w}] M 层截断：保留 {len(keep)}/{len(m_rows)} 行")
            break
        kept_idx.extend(m_rows.index.tolist())
        total += len(m_rows)
        log.append(f"[W{w}] M 层全保留 {len(m_rows)} 行，累计 {total}")

        need = target_n - total
        if len(w_rows) >= need:
            keep = w_rows.iloc[:need].index.tolist()
            kept_idx.extend(keep)
            total += len(keep)
            log.append(f"[W{w}] W 层截断：保留 {len(keep)}/{len(w_rows)} 行")
            break
        kept_idx.extend(w_rows.index.tolist())
        total += len(w_rows)
        log.append(f"[W{w}] W 层全保留 {len(w_rows)} 行，累计 {total}")

        need = target_n - total
        if len(d_rows) >= need:
            keep = d_rows.iloc[:need].index.tolist()
            kept_idx.extend(keep)
            total += len(keep)
            log.append(f"[W{w}] D 层截断：保留 {len(keep)}/{len(d_rows)} 行")
            break
        kept_idx.extend(d_rows.index.tolist())
        total += len(d_rows)
        log.append(f"[W{w}] D 层全保留 {len(d_rows)} 行，累计 {total}")

    if verbose:
        for line in log:
            print(line)
        print(f"最终保留 {total} 行（目标 {target_n}）")

    return df.loc[kept_idx].sort_values(["begin_time", "id"]).reset_index(drop=True)


def build_case_by_week_filter(df_base, start, end, target_n,
                               shift_xlsx_path=None, tmp_dir=None, verbose=True, process_supplements=True):
    """
    新生成方式：先按日期范围完整展开，再按周顺序、M→W→D 分层筛选到 target_n 行。
    返回 (df_expanded, df_filtered, actual_n)。
    """
    import os
    import uuid

    if shift_xlsx_path is not None:
        df_exp = shift_decomposition(shift_xlsx_path, start, end, process_supplements=process_supplements)
    else:
        tmp_name = f"_tmp_case_{uuid.uuid4().hex}.xlsx"
        tmp_path = os.path.join(tmp_dir, tmp_name) if tmp_dir else tmp_name
        df_base.to_excel(tmp_path, index=False)
        try:
            df_exp = shift_decomposition(tmp_path, start, end, process_supplements=process_supplements)
        finally:
            if os.path.exists(tmp_path):
                os.remove(tmp_path)

    total_avail = len(df_exp)
    if total_avail < target_n:
        if verbose:
            print(f"  [警告] 日期范围内总行数 {total_avail} < target_n {target_n}，"
                  f"返回全部行")
        return df_exp, df_exp.copy(), total_avail

    df_sel = filter_shift_by_week(df_exp, target_n, verbose=verbose)
    return df_exp, df_sel, len(df_sel)

def select_m_types_to_cover(df_base, start_date, end_date, target_n):
    """
    按展开行数升序选 M 类型，直到累计估算行数 >= target_n 或 M 类型耗尽。
    返回 (selected, estimated_total, weekday_count)。
    estimated_total 可能略大于 target_n，供后续精调删除。
    """
    wc = build_weekday_count(start_date, end_date)
    m_sizes = estimate_m_type_sizes(df_base, wc)
    sorted_types = sorted(m_sizes.items(), key=lambda x: (x[1], x[0]))

    selected = []
    cumulative = 0
    for mid, size in sorted_types:
        if cumulative >= target_n:
            break
        selected.append(mid)
        cumulative += size

    return selected, cumulative, wc


def refine_expanded_to_target(df_exp, target_n, protect_per_week=0):
    """
    在展开结果上逐行删除 D 实例，精确到 target_n 行。
    - 只删 D 行，M 与 W 不动，闭包完整
    - 删除顺序：workload 升序 → training_efficiency 升序 → begin_time 降序
      即优先删低负荷、无培训价值、时间靠后的 D
    - protect_per_week: 每个 W 至少保留的 D 数（默认 0，允许某 W 无 D）
    返回 (df_refined, actual_n)。
    """
    n = len(df_exp)
    if n <= target_n:
        return df_exp.copy(), n

    excess = n - target_n
    d_df = df_exp[df_exp["type"] == "D"].copy()

    if len(d_df) < excess:
        # D 不够删，只能由上游选型阶段减少 M 类型，这里原样返回
        return df_exp.copy(), n

    d_per_w = d_df["upper_shift"].astype(str).value_counts().to_dict()
    d_sorted = d_df.sort_values(
        by=["workload", "training_efficiency", "begin_time"],
        ascending=[True, True, False]
    )

    drop_idx = []
    dropped_per_w = {}
    for idx, row in d_sorted.iterrows():
        if len(drop_idx) >= excess:
            break
        wid = str(row["upper_shift"])
        if protect_per_week > 0:
            remain = d_per_w.get(wid, 0) - dropped_per_w.get(wid, 0)
            if remain <= protect_per_week:
                continue
        drop_idx.append(idx)
        dropped_per_w[wid] = dropped_per_w.get(wid, 0) + 1

    if len(drop_idx) < excess:
        for idx in d_sorted.index:
            if len(drop_idx) >= excess:
                break
            if idx in drop_idx:
                continue
            drop_idx.append(idx)

    df_refined = df_exp.drop(index=drop_idx).reset_index(drop=True)
    return df_refined, len(df_refined)


def build_case_exact(df_base, start_date, end_date, target_n, tmp_dir=None,
                     protect_per_week=0, max_rounds=8):
    """
    精确构建 target_n 行的展开算例。
    流程：选型覆盖 target_n → 展开 → 若不足则补选 M 类型重展开 → 若超出则逐行删 D。
    返回 (df_exp, df_selected, actual_n)。
    """
    import uuid, os

    selected, est, wc = select_m_types_to_cover(df_base, start_date, end_date, target_n)
    if not selected:
        raise ValueError(f"底表无 M 类型可用于 target_n={target_n}")

    df_exp = None
    df_selected = None

    for _ in range(max_rounds):
        keep = set(selected)
        df_m = df_base[(df_base["type"] == "M") & (df_base["id"].astype(str).isin(keep))].copy()
        df_w = df_base[(df_base["type"] == "W") & (df_base["upper_shift"].astype(str).isin(keep))].copy()
        w_ids = set(df_w["id"].astype(str))
        df_d = df_base[(df_base["type"] == "D") & (df_base["upper_shift"].astype(str).isin(w_ids))].copy()
        df_selected = pd.concat([df_m, df_w, df_d], ignore_index=True)

        tmp_name = f"_tmp_{uuid.uuid4().hex}.xlsx"
        tmp_path = os.path.join(tmp_dir, tmp_name) if tmp_dir else tmp_name
        df_selected.to_excel(tmp_path, index=False)
        try:
            df_exp = shift_decomposition(tmp_path, start_date, end_date)
        finally:
            if os.path.exists(tmp_path):
                os.remove(tmp_path)

        if len(df_exp) >= target_n:
            break

        # 不足：继续补选下一个 M 类型
        m_sizes = estimate_m_type_sizes(df_base, wc)
        remaining = sorted(
            [(mid, sz) for mid, sz in m_sizes.items() if mid not in keep],
            key=lambda x: (x[1], x[0])
        )
        if not remaining:
            break
        selected.append(remaining[0][0])

    if df_exp is None:
        raise RuntimeError("展开失败")

    df_exp, actual_n = refine_expanded_to_target(
        df_exp, target_n, protect_per_week=protect_per_week
    )

    if actual_n != target_n:
        print(f"  [警告] target_n={target_n} 实际={actual_n}，差额={target_n - actual_n}")

    return df_exp, df_selected, actual_n

def build_weekday_count(start_date, end_date):
    wc = {i: 0 for i in range(1, 8)}
    cur = datetime.strptime(start_date, "%Y-%m-%d")
    end = datetime.strptime(end_date, "%Y-%m-%d")
    while cur <= end:
        wc[cur.isoweekday()] += 1
        cur += timedelta(days=1)
    return wc


def count_instances_in_range(cycle_day_str, weekday_count):
    if pd.isna(cycle_day_str) or str(cycle_day_str).strip() == "":
        return 0
    try:
        wds = set(int(x) for x in str(cycle_day_str).split(";") if x.strip())
    except ValueError:
        return 0
    return sum(weekday_count.get(wd, 0) for wd in wds)


def estimate_m_type_sizes(df_base, weekday_count):
    """每个 M 类型在日期范围内展开后的总行数（M + W + D）"""
    w_to_m, d_to_w = {}, {}
    for _, row in df_base.iterrows():
        rid = str(row["id"])
        t = row.get("type")
        upper = str(row.get("upper_shift", "") or "").strip()
        if t == "W" and upper:
            w_to_m[rid] = upper
        if t == "D" and upper:
            d_to_w[rid] = upper

    m_cycle = dict(zip(df_base.loc[df_base["type"] == "M", "id"].astype(str),
                       df_base.loc[df_base["type"] == "M", "cycle_day"]))
    w_cycle = dict(zip(df_base.loc[df_base["type"] == "W", "id"].astype(str),
                       df_base.loc[df_base["type"] == "W", "cycle_day"]))

    m_sizes = {mid: count_instances_in_range(cd, weekday_count)
               for mid, cd in m_cycle.items()}

    for wid, mid in w_to_m.items():
        if mid in m_sizes:
            m_sizes[mid] += count_instances_in_range(w_cycle.get(wid), weekday_count)

    for did, wid in d_to_w.items():
        mid = w_to_m.get(wid, "")
        if mid in m_sizes:
            m_sizes[mid] += count_instances_in_range(w_cycle.get(wid), weekday_count)

    return m_sizes


def select_m_types(df_base, start_date, end_date, target_n):
    """按展开行数升序选 M 类型，返回 (selected, truncate_mid, truncate_target_wd, weekday_count)"""
    wc = build_weekday_count(start_date, end_date)
    m_sizes = estimate_m_type_sizes(df_base, wc)
    sorted_types = sorted(m_sizes.items(), key=lambda x: (x[1], x[0]))

    selected = []
    cumulative = 0
    truncate_mid = None
    truncate_target_wd = None

    for mid, size in sorted_types:
        if cumulative + size <= target_n:
            selected.append(mid)
            cumulative += size
        else:
            if cumulative >= target_n:
                break
            truncate_mid = mid
            selected.append(mid)

            m_row = df_base[(df_base["type"] == "M") & (df_base["id"].astype(str) == mid)]
            n_m = count_instances_in_range(
                m_row.iloc[0].get("cycle_day") if len(m_row) > 0 else "", wc
            )
            truncate_target_wd = max(0, target_n - cumulative - n_m)
            break

    return selected, truncate_mid, truncate_target_wd, wc


def truncate_m_type(df_w, df_d, truncate_mid, target_wd_rows, weekday_count):
    """对 truncate_mid 的 W/D 截断：先升序删 D，若不足再升序删 W（连带其 D）"""
    mid = str(truncate_mid)

    def cnt(cd):
        return count_instances_in_range(cd, weekday_count)

    m_w = df_w[df_w["upper_shift"].astype(str) == mid].copy()
    if len(m_w) == 0:
        return df_w, df_d

    m_w["_inst"] = m_w["cycle_day"].apply(cnt)
    m_w_ids = set(m_w["id"].astype(str))
    w_inst_map = dict(zip(m_w["id"].astype(str), m_w["_inst"]))

    m_d = df_d[df_d["upper_shift"].astype(str).isin(m_w_ids)].copy()
    m_d["_inst"] = m_d["upper_shift"].astype(str).map(w_inst_map).fillna(0).astype(int)

    current = int(m_w["_inst"].sum() + m_d["_inst"].sum())
    if current <= target_wd_rows:
        return df_w, df_d

    excess = current - target_wd_rows

    d_drop = []
    for idx, row in m_d.sort_values("_inst", ascending=True).iterrows():
        if excess <= 0:
            break
        inst = int(row["_inst"])
        if 0 < inst <= excess:
            d_drop.append(idx)
            excess -= inst
    if d_drop:
        m_d = m_d.drop(index=d_drop)

    if excess > 0:
        w_drop = []
        for idx, row in m_w.sort_values("_inst", ascending=True).iterrows():
            if excess <= 0:
                break
            wid = str(row["id"])
            w_inst = int(row["_inst"])
            d_under = int(m_d[m_d["upper_shift"].astype(str) == wid]["_inst"].sum())
            total = w_inst + d_under
            if total <= excess:
                w_drop.append(idx)
                m_d = m_d[m_d["upper_shift"].astype(str) != wid]
                excess -= total
        if w_drop:
            m_w = m_w.drop(index=w_drop)

    m_w = m_w.drop(columns=["_inst"])
    if "_inst" in m_d.columns:
        m_d = m_d.drop(columns=["_inst"])

    df_w_new = pd.concat(
        [df_w[df_w["upper_shift"].astype(str) != mid], m_w],
        ignore_index=True
    )

    kept_w = set(df_w_new["id"].astype(str))
    df_d_new = pd.concat(
        [
            df_d[~df_d["upper_shift"].astype(str).isin(m_w_ids)],
            m_d[m_d["upper_shift"].astype(str).isin(kept_w)]
        ],
        ignore_index=True
    )

    return df_w_new, df_d_new


def build_case_from_base(df_base, start_date, end_date, target_n, tmp_dir=None):
    """
    按展开行数升序选 M 类型，超出部分截断最后一个 M 类型的 W/D，
    再调用 shift_decomposition 展开，返回 (df_exp, df_selected)。
    临时文件在返回前删除，不留在磁盘。
    """
    selected, truncate_mid, truncate_target_wd, wc = select_m_types(
        df_base, start_date, end_date, target_n
    )
    keep = set(selected)

    df_m = df_base[(df_base["type"] == "M") & (df_base["id"].astype(str).isin(keep))].copy()
    df_w = df_base[(df_base["type"] == "W") & (df_base["upper_shift"].astype(str).isin(keep))].copy()
    w_ids = set(df_w["id"].astype(str))
    df_d = df_base[(df_base["type"] == "D") & (df_base["upper_shift"].astype(str).isin(w_ids))].copy()

    if truncate_mid is not None:
        df_w, df_d = truncate_m_type(df_w, df_d, truncate_mid, truncate_target_wd, wc)

    df_selected = pd.concat([df_m, df_w, df_d], ignore_index=True)

    tmp_name = f"_tmp_case_{uuid.uuid4().hex}.xlsx"
    tmp_path = os.path.join(tmp_dir, tmp_name) if tmp_dir else tmp_name
    df_selected.to_excel(tmp_path, index=False)
    try:
        df_exp = shift_decomposition(tmp_path, start_date, end_date)
    finally:
        if os.path.exists(tmp_path):
            os.remove(tmp_path)

    return df_exp, df_selected



if __name__ == "__main__":
    import argparse
    parser = argparse.ArgumentParser(description="生成分层排班算例并回算保留结构的虚需求")
    parser.add_argument('--cases', nargs='+', help="只生成指定规模，如 N50 N100")
    parser.add_argument('--no-rebuild-demands', action='store_true', help="关闭普通任务的虚需求回算")
    parser.add_argument('--no-process-supplements', action='store_true', help='关闭补任务配对、孤立项删除和需求跟随，恢复旧版衔接保护')
    args = parser.parse_args()
    source_dir = Path(__file__).resolve().parent
    project_dir = source_dir.parent
    shift_xlsx = source_dir / "shift学术版.xlsx"
    physician_xlsx = source_dir / "physician学术版.xlsx"

    out_dirs = [
        source_dir / "example_data",
    ]

    # full 不作规模截断；所有算例均在展开后处理补任务
    # target_n 为展开后总行数；target_n=None 表示全量展开，不走抽样
    cases = [
        {"name": "N50",  "start": "2026-04-01", "end": "2026-04-26", "target_n": 50},
        {"name": "N100", "start": "2026-04-01", "end": "2026-04-26", "target_n": 100},
        {"name": "N200", "start": "2026-04-01", "end": "2026-04-26", "target_n": 200},
        {"name": "N500", "start": "2026-04-01", "end": "2026-04-26", "target_n": 500},
        {"name": "N1000", "start": "2026-04-01", "end": "2026-05-24", "target_n": 1000},
        {"name": "N2000", "start": "2026-04-01", "end": "2026-06-20", "target_n": 2000},
    ]

    if args.cases:
        unknown = set(args.cases) - {case['name'] for case in cases}
        if unknown:
            parser.error(f"未知算例 {sorted(unknown)}")
        cases = [case for case in cases if case['name'] in args.cases]

    # 1. 读取并校验原始底表（只做一次）
    df_base = pd.read_excel(shift_xlsx)
    errors, warnings = validate_shift_data(df_base)

    if warnings:
        print("=== Shift 数据校验：提示 ===")
        for w in warnings:
            print(f"  [提示] {w}")

    if errors:
        print("=== Shift 数据校验：错误 ===")
        for e in errors:
            print(f"  [错误] {e}")
        raise ValueError(
            f"Shift 数据校验失败，共 {len(errors)} 个错误，请修正后重试"
        )

    print(f"=== Shift 数据校验通过（{len(warnings)} 个提示）===")

    # 2. 逐算例生成
    phys_cache = {}
    for case in cases:
        name = case["name"]
        start, end = case["start"], case["end"]
        target_n = case["target_n"]
        suffix = "" if name == "full" else f"_{name}"

        print(f"\n=== 生成算例: {name}  range={start}~{end}  target_n={target_n} ===")

        if target_n is None:
            df_expanded = shift_decomposition(shift_xlsx, start, end, process_supplements=not args.no_process_supplements)
            df_shift = df_expanded.copy()
        else:
            df_expanded, df_shift, actual_n = build_case_by_week_filter(
                df_base, start, end, target_n,
                shift_xlsx_path=shift_xlsx,
                verbose=True,
                process_supplements=not args.no_process_supplements,
            )
            m_types = df_shift.loc[df_shift["type"] == "M", "project_id"].nunique()
            print(f"  保留 M 类型数={m_types}  实际行数={actual_n}")

        # 先根据本批实际保留的下层结构回算需求，再生成规则与输出数据。
        # 回算与补任务处理分别由开关控制，同时关闭可恢复修改前的生成逻辑。
        df_shift, demand_audit = rebuild_retained_requirements(
            df_shift, df_expanded, enabled=not args.no_rebuild_demands,
            association_pairs=ASSOCIATION_PAIRS,
            process_supplements=not args.no_process_supplements,
        )
        if not demand_audit.empty:
            print(f"  虚需求回算修改任务数={int(demand_audit.changed.sum())} "
                  f"需求人数={int(demand_audit.old_total.sum())}→{int(demand_audit.new_total.sum())}")
        df_shift = format_shift_columns(df_shift)

        key = (start, end)
        if key not in phys_cache:
            phys_cache[key] = physician_update(
                physician_xlsx, start, end, include_f_leave=False
            )
        df_physician = phys_cache[key]
        for d in out_dirs:
            rules, report = write_rules(df_shift, df_physician, d, suffix)
            df_shift.to_csv(os.path.join(d, f"shift{suffix}.csv"), index=False)
            df_physician.to_csv(os.path.join(d, f"physician{suffix}.csv"), index=False)
            print(f"  rules 行数={len(rules)} 分类={report['counts']} 联合可行性已验证")

        # 需求核对与规则校验仅在内存中进行，不落盘核对表、JSON 或额外目录。

        weeks = (
            sorted(df_shift["week_id"].dropna().astype(int).unique().tolist())
            if "week_id" in df_shift.columns else []
        )
        print(f"  shift 行数={len(df_shift)}  physician 行数={len(df_physician)}  "
              f"覆盖周={weeks}")
