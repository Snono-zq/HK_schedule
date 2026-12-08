"""Three-layer Gurobi formulation with explicit variables from main.tex.

Formula references below use the exact LaTeX labels in 项目原问题/main.tex.
The comments distinguish direct translations, equivalent substitutions under
stated assumptions, and differences in the current input or model semantics.

Parameter audit
---------------
* I and J come from the physician and shift CSVs. J_1/J_2/J_3 are selected
  by type. I_1/I_2/I_3 are not fixed input partitions: a shared physician
  set is used, and slot eligibility and parent assignments govern each layer.
* lambda_is and epsilon_js are represented by the skill check and each
  slot's res_num. Eligibility also includes availability and role-specific
  time-window checks. zeta_jk is derived from project_id in the rule resolver.
* mu_j and eta_j come from begin_time and end_time. delta_j is implicit in
  interval comparisons. tau_j and the horizon day sets are not explicit
  model indices. Holiday cost uses interval overlap rather than day counts.
* V_i^R is represented by holiday_intervals. V_i^F has no independent input
  field or constraint. The effect of full leave is included only if the
  input free_intervals already excludes it under the applicable availability
  test.
* theta_ji, xi_ji, pi_jj', kappa_ki, delta_k and Delta_jj' are represented
  by enabled rule rows, targets, and values. gamma_i is not a numeric rank:
  RankBalance resolves same-dimension label groups and a comparison direction.
* C and D come from DutyPattern rows. The shared position formulation uses
  block sizes or cyclic positions. R_k and omega_jr are implicit in DDP
  sequence indices. The paper's v/w variables and Big-M are not constructed.
* phi and psi are encoded by monthly_project_id and weekly_project_id.
* The shift workload comes from the workload input column. Physician-specific beta_ij and its factors
  nu_i, delta_ref, alpha_night, alpha_intensity, alpha_oncall and alpha_postcall
  are not calculated separately. W is calculated from primary slots across all layers.
* rho_i comes from the standardized-training position tag. sigma_j comes
  from training_efficiency. The training term credits each daily task once.
* The three objective weights and component builders are defined below.
  Jain fairness uses primary-role workload across all layers.
"""

import argparse
import os
from collections import defaultdict
from datetime import datetime
from itertools import combinations
from pathlib import Path

import gurobipy as gp
from gurobipy import GRB
import pandas as pd

import matplotlib.pyplot as plt
import matplotlib.dates as mdates
from matplotlib.patches import Patch

RESULT_DIR = Path(__file__).resolve().parent / "result"


# 数据解析、规则处理、目标计算和结果输出在本文件内维护。
def _parse_tag_with_dim(tag):
    """支持 'role:First_line' 格式；无前缀返回 (None, tag)"""
    tag_fields = ("identity", "role", "title", "position", "department")
    if not tag:
        return None, ""
    if ":" in tag:
        dim, val = tag.split(":", 1)
        dim = dim.strip().lower()
        if dim in tag_fields:
            return dim, val.strip()
    return None, tag


def _tag_dimensions(doctors, tag):
    """标签值在哪些维度中出现，返回维度名集合"""
    tag_fields = ("identity", "role", "title", "position", "department")

    def norm(s):
        return str(s).replace("-", "_").replace(" ", "_").lower()

    dims = set()
    tgt = norm(tag)
    for d in doctors.values():
        for f in tag_fields:
            if any(norm(t) == tgt for t in d[f]):
                dims.add(f)
    return dims


def _resolve_doctors_in_dim(doctors, tag, dim):
    """只在指定维度下匹配医生，避免跨维度误命中"""

    def norm(s):
        return str(s).replace("-", "_").replace(" ", "_").lower()

    tgt = norm(tag)
    return [d_id for d_id, d in doctors.items()
            if any(norm(t) == tgt for t in d[dim])]


def compute_max_achievable_holiday(doctors, shifts, shift_req_matches):
    # 与 C++ 一致，分母覆盖全部需求项，仅按静态技能匹配，不筛选时间窗。
    total = 0.0
    for s_id, s in shifts.items():
        for req_str, demand in s['reqs']:
            if demand <= 0:
                continue
            overlaps = []
            for d_id, doc in doctors.items():
                if not check_match(doc, req_str):
                    continue
                overlap = sum(
                    get_overlap_hours(s['begin_time'], s['end_time'], h_start, h_end)
                    for h_start, h_end in doc['holiday_intervals']
                )
                overlaps.append(overlap)
            overlaps.sort(reverse=True)
            total += sum(overlaps[:demand])
    return total


def compute_total_workload(shifts):
    W = 0.0
    for s_id, s in shifts.items():
        for idx, (_, num) in enumerate(s['reqs']):
            if is_primary_role(s, idx):
                W += s['workload'] * num
    return W


def compute_total_holiday_hours(doctors):
    total = 0.0
    for d_id, doc in doctors.items():
        for h_start, h_end in doc['holiday_intervals']:
            total += (h_end - h_start).total_seconds() / 3600.0
    return total


def is_primary_role(shift, idx):
    if idx >= len(shift['labels']):
        return False
    label = shift['labels'][idx]
    if shift['type'] == 'M':
        return label == 'MP'
    if shift['type'] == 'W':
        return label == 'PP'
    if shift['type'] == 'D':
        return label == 'SP'
    return False


def is_str_physician(position):
    if pd.isna(position):
        return False
    return str(position).strip() == "Resident_(Standardized_Training)"


def parse_time(s):
    return datetime.strptime(s, "%Y%m%d_%H%M%S")


def get_overlap_hours(s_start, s_end, h_start, h_end):
    ov_s = max(s_start, h_start)
    ov_e = min(s_end, h_end)
    if ov_s < ov_e:
        return (ov_e - ov_s).total_seconds() / 3600.0
    return 0.0


def check_match(doc, req_str):
    for p in req_str.split('/'):
        if ':' not in p:
            continue
        k, v = p.split(':')
        if v not in doc.get(k, []):
            return False
    return True


def check_available(doc, shift, fully_check):
    s_start, s_end = shift['begin_time'], shift['end_time']
    for f_start, f_end in doc['free_intervals']:
        if fully_check:
            if f_start <= s_start and s_end <= f_end:
                return True
        else:
            if max(f_start, s_start) < min(f_end, s_end):
                return True
    return False


def build_objective_load(m, doctors, shifts, X, config):
    workload_terms = {d_id: [] for d_id in doctors}
    for (d_id, s_id, idx) in X:
        if is_primary_role(shifts[s_id], idx):
            workload_terms[d_id].append(X[(d_id, s_id, idx)] * shifts[s_id]['workload'])

    sum_sq_load = gp.quicksum(
        gp.quicksum(workload_terms[d_id]) ** 2
        for d_id in doctors if workload_terms[d_id]
    )

    W = compute_total_workload(shifts)
    if W == 0 or config['w_month'] == 0:
        return 0.0, W
    # At fixed total workload, n * sum(load_i^2) / W^2 lies in [1, n].
    # The epigraph is tight at an optimum with positive fairness weight.
    scaled_load = m.addVar(lb=1, ub=len(doctors), name="ScaledSquaredLoad")
    jain = m.addVar(lb=1 / len(doctors), ub=1, name="JainIndex")
    m.addQConstr(len(doctors) * sum_sq_load / W ** 2 <= scaled_load)
    m.addGenConstrPow(scaled_load, jain, -1, options="FuncNonlinear=1")
    return config['w_month'] * (1 - jain), W


def build_objective_holiday(doctors, shifts, shift_req_matches, X, config):
    # 分子仅统计实职责 M-MP、W-PP、D-SP 的假期占用。
    holiday_occ = gp.quicksum(
        X[(d_id, s_id, idx)] * get_overlap_hours(
            shifts[s_id]['begin_time'], shifts[s_id]['end_time'], h_start, h_end
        )
        for (d_id, s_id, idx) in X
        if is_primary_role(shifts[s_id], idx)
        for h_start, h_end in doctors[d_id]['holiday_intervals']
    )
    D_holiday = compute_max_achievable_holiday(doctors, shifts, shift_req_matches)
    obj_holiday = config['w_holiday'] * holiday_occ / D_holiday if D_holiday > 0 else 0.0
    return obj_holiday, holiday_occ, D_holiday


def build_objective_training(m, doctors, shifts, shift_req_matches, X, config):
    training_shifts = [s_id for s_id, s in shifts.items() if s['training_efficiency'] > 0]
    total_eff_max = sum(shifts[s_id]['training_efficiency'] for s_id in training_shifts)

    Y_train = {}
    for s_id in training_shifts:
        Y_train[s_id] = m.addVar(vtype=GRB.BINARY, name=f"Y_train_{s_id}")
        eligible = [
            (d_id, idx)
            for idx in range(len(shifts[s_id]['reqs']))
            for d_id in shift_req_matches[(s_id, idx)]
            if (d_id, s_id, idx) in X and doctors[d_id]['is_str']
        ]
        if eligible:
            for d_id, idx in eligible:
                m.addConstr(Y_train[s_id] >= X[(d_id, s_id, idx)],
                            name=f"TrainCoverLB_{s_id}_{idx}_{d_id}")
            m.addConstr(
                Y_train[s_id] <= gp.quicksum(X[(d_id, s_id, idx)] for d_id, idx in eligible),
                name=f"TrainCoverUB_{s_id}"
            )
        else:
            m.addConstr(Y_train[s_id] == 0, name=f"TrainCoverZero_{s_id}")

    current_eff = gp.quicksum(
        shifts[s_id]['training_efficiency'] * Y_train[s_id]
        for s_id in training_shifts
    )
    obj_training = (
        config['w_training'] * (total_eff_max - current_eff) / total_eff_max
        if total_eff_max > 0 else 0.0
    )
    return obj_training, current_eff, total_eff_max, Y_train


def extract_objective_breakdown(m, X, doctors, shifts, config,
                                holiday_occ, current_eff, total_eff_max,
                                total_holiday, D_holiday, total_workload):
    if m.SolCount <= 0:
        return None

    w_vals = {}
    for d_id in doctors:
        w_vals[d_id] = sum(
            X[(d_id, s_id, idx)].x * shifts[s_id]['workload']
            for (d, s_id, idx) in X
            if d == d_id and is_primary_role(shifts[s_id], idx)
        )

    sum_w = sum(w_vals.values())
    sum_w2 = sum(v * v for v in w_vals.values())
    n_docs = len(doctors)
    jain_val = 1.0 if sum_w2 <= 0.0 else (sum_w ** 2) / (n_docs * sum_w2)

    holiday_val = holiday_occ.getValue()
    current_eff_val = current_eff.getValue()

    obj_load_report = config['w_month'] * (1.0 - jain_val)
    obj_holiday_report = (
        config['w_holiday'] * holiday_val / D_holiday if D_holiday > 0 else 0.0
    )
    obj_training_report = (
        config['w_training'] * (total_eff_max - current_eff_val) / total_eff_max
        if total_eff_max > 0 else 0.0
    )
    total_report = obj_load_report + obj_holiday_report + obj_training_report

    return {
        "jain": jain_val,
        "load_range": (max(w_vals.values()) - min(w_vals.values())) if w_vals else None,
        "sum_w": sum_w,
        "sum_sq_load": sum_w2,
        "total_workload": total_workload,
        "obj_load": obj_load_report,
        "holiday_hours": holiday_val,
        "achievable_holiday_hours": D_holiday,
        "holiday_ratio_achievable": (
            min(1.0, holiday_val / D_holiday) if D_holiday > 0 else 0.0
        ),
        "total_holiday_hours": total_holiday,
        "holiday_ratio_total": (
            holiday_val / total_holiday if total_holiday > 0 else 0.0
        ),
        "obj_holiday": obj_holiday_report,
        "total_eff_max": total_eff_max,
        "current_eff": current_eff_val,
        "eff_gap_ratio": (
            (total_eff_max - current_eff_val) / total_eff_max
            if total_eff_max > 0 else 0.0
        ),
        "obj_training": obj_training_report,
        "objective": total_report,
        "solver_obj": m.ObjVal,
    }


def print_solver_log(m, obj_breakdown):
    status_map = {
        GRB.OPTIMAL: "OPTIMAL", GRB.TIME_LIMIT: "TIME_LIMIT",
        GRB.INFEASIBLE: "INFEASIBLE", GRB.INF_OR_UNBD: "INF_OR_UNBD",
    }
    print("=" * 56)
    print(f"求解状态          : {status_map.get(m.status, str(m.status))}")
    print(f"运行时间          : {m.Runtime:.2f} s")
    if m.SolCount > 0:
        try:
            print(f"Gap               : {m.MIPGap * 100.0:.4f}%")
        except gp.GurobiError:
            print(f"Gap               : N/A")
    else:
        print(f"Gap               : N/A")
    if obj_breakdown is not None:
        print(f"Solver objective  : {obj_breakdown['solver_obj']:.6f}")
        print(f"  Jain 公平指数   : {obj_breakdown['jain']:.6f}")
        print(f"  负荷极差        : {obj_breakdown['load_range']:.4f}")
        print(f"  假期占用小时    : {obj_breakdown['holiday_hours']:.4f}"
              f" / 可占用 {obj_breakdown['achievable_holiday_hours']:.4f}")
        print(f"  培训效率覆盖    : {obj_breakdown['current_eff']:.4f}"
              f" / {obj_breakdown['total_eff_max']:.4f}")
        print(f"  三项分解        : load={obj_breakdown['obj_load']:.6f}"
              f"  holiday={obj_breakdown['obj_holiday']:.6f}"
              f"  training={obj_breakdown['obj_training']:.6f}")
    print("=" * 56)


def load_rules(config):
    """Load enabled CSV rules and normalize optional fields."""
    path = config.get("rules_file")
    if not path or not os.path.exists(path):
        return []
    df = pd.read_csv(path)
    df = df[df["is_enforced"].astype(str).str.strip() == "1"].copy()
    for col in ["rule_type", "target_shift", "target_tag_or_physician",
                "associate_shift", "value_param", "period", "slot_role", "rank_measure", "target_layer"]:
        if col in df.columns:
            df[col] = df[col].apply(lambda x: "" if pd.isna(x) else str(x).strip())
    df["rule_id"] = df["rule_id"].astype(str)
    return df.to_dict("records")


def _resolve_shift_ids(shifts, target):
    """target 为实例 id 时直接命中；为 project_id 时展开为全部同族实例"""
    if not target:
        return []
    if target in shifts:
        return [target]
    return [s_id for s_id, s in shifts.items() if s.get("project_id") == target]


def _resolve_rule_shift_ids(shifts, rule):
    """Resolve a rule target, optionally scoped by YYYY-MM or ISO YYYY-Www."""
    ids = _resolve_shift_ids(shifts, rule.get("target_shift"))
    layer = rule.get("target_layer", "")
    if layer:
        ids = [sid for sid in ids if shifts[sid]["type"] == layer]
    period = rule.get("period", "")
    if not period:
        return ids
    return [
        sid for sid in ids
        if period in (
            shifts[sid]["begin_time"].strftime("%Y-%m"),
            shifts[sid]["begin_time"].strftime("%G-W%V"),
        )
    ]


def _resolve_doctors(doctors, target):
    """target 为医生 id 时直接命中；否则按标签（identity/role/title/position/department）匹配"""
    if not target:
        return []
    if target in doctors:
        return [target]
    return [d_id for d_id, d in doctors.items()
            if target in (d["identity"] + d["role"] + d["title"]
                          + d["position"] + d["department"])]


def _rep(rule, status, detail):
    return {"rule_id": rule.get("rule_id", ""),
            "type": rule.get("rule_type", ""),
            "target": rule.get("target_shift", ""),
            "status": status,
            "detail": detail}


def add_mandatory_lock_constraints(m, doctors, shifts, X, rules):
    """
    人员锁定 Mandatory：
      对 target_shift 指定的任务（实例 id 或 project_id），
      要求 target_tag_or_physician 指定的医生被分配到该任务的某个槽位。
    """
    report = []
    for r in rules:
        if r.get("rule_type") != "Mandatory":
            continue
        s_ids = _resolve_shift_ids(shifts, r.get("target_shift"))
        d_ids = _resolve_doctors(doctors, r.get("target_tag_or_physician"))
        if not s_ids:
            report.append(_rep(r, "skipped", f"任务 {r.get('target_shift')} 不在算例中"))
            continue
        if not d_ids:
            report.append(_rep(r, "skipped",
                               f"医生 {r.get('target_tag_or_physician')} 不在 physician 中"))
            continue
        d_id = d_ids[0]
        added = 0
        for s_id in s_ids:
            terms = [X[(d_id, s_id, idx)]
                     for idx in range(len(shifts[s_id]['reqs']))
                     if (d_id, s_id, idx) in X]
            if not terms:
                continue
            m.addConstr(gp.quicksum(terms) >= 1,
                        name=f"Rule_{r['rule_id']}_Mandatory_{s_id}")
            added += 1
        if added:
            report.append(_rep(r, "applied",
                               f"{d_id} 锁定到 {len(s_ids)} 个任务，{added} 条约束"))
        else:
            report.append(_rep(r, "skipped",
                               f"{d_id} 不在 {r.get('target_shift')} 的候选池"))
    return report


def add_avoided_constraints(m, doctors, shifts, X, rules):
    """
    人员避让 Avoided：
      对 target_shift 指定的任务，
      约束 target_tag_or_physician 指定的医生在该任务的所有槽位均为 0。
    """
    report = []
    for r in rules:
        if r.get("rule_type") != "Avoided":
            continue
        s_ids = _resolve_shift_ids(shifts, r.get("target_shift"))
        d_ids = _resolve_doctors(doctors, r.get("target_tag_or_physician"))
        if not s_ids:
            report.append(_rep(r, "skipped", f"任务 {r.get('target_shift')} 不在算例中"))
            continue
        if not d_ids:
            report.append(_rep(r, "skipped",
                               f"医生 {r.get('target_tag_or_physician')} 不在 physician 中"))
            continue
        d_id = d_ids[0]
        added = 0
        for s_id in s_ids:
            for idx in range(len(shifts[s_id]['reqs'])):
                if (d_id, s_id, idx) in X:
                    m.addConstr(X[(d_id, s_id, idx)] == 0,
                                name=f"Rule_{r['rule_id']}_Avoid_{s_id}_{idx}")
                    added += 1
        if added:
            report.append(_rep(r, "applied",
                               f"{d_id} 从 {len(s_ids)} 个任务中被避让，{added} 条约束"))
        else:
            report.append(_rep(r, "applied",
                               f"{d_id} 本就不在候选池，天然避让"))
    return report


def add_workload_limit_constraints(m, doctors, shifts, X, rules):
    """
    负荷限制 WorkloadLimit：
      target_shift 为任务族（实例 id 或 project_id）；
      target_tag_or_physician 为医生 ID 或医生属性标签（如 role:First_line, title:Chief_Physician）；
      value_param 为该医生（或该群体中的每位医生）在这些任务上被分配的总次数上限。
    """
    report = []
    for r in rules:
        if r.get("rule_type") != "WorkloadLimit":
            continue

        s_ids = _resolve_rule_shift_ids(shifts, r)
        tag = r.get("target_tag_or_physician")

        try:
            limit = int(float(r.get("value_param")))
        except (TypeError, ValueError):
            limit = -1

        if not s_ids:
            report.append(_rep(r, "skipped", f"任务 {r.get('target_shift')} 不在算例中"))
            continue
        if not tag or limit < 0:
            report.append(_rep(r, "skipped", "target_tag 或 value_param 缺失/非法"))
            continue

        # 解析目标医生集合
        # 支持精确 ID，也支持标签（如 role:First_line）
        target_docs = _resolve_doctors(doctors, tag)

        if not target_docs:
            report.append(_rep(r, "skipped", f"标签/医生 '{tag}' 未匹配到任何医生"))
            continue

        added = 0
        # 对集合中的每一位医生施加上限约束
        for d_id in target_docs:
            # 收集该医生在目标任务族中所有可能的变量
            terms = [
                X[(d_id, s_id, idx)]
                for s_id in s_ids
                for idx in range(len(shifts[s_id]['reqs']))
                if (d_id, s_id, idx) in X
            ]

            # 如果该医生有资格参与这些任务，则添加约束
            if terms:
                m.addConstr(
                    gp.quicksum(terms) <= limit,
                    name=f"Rule_{r['rule_id']}_WLimit_{d_id}"
                )
                added += 1

        report.append(_rep(
            r, "applied",
            f"标签 '{tag}' 匹配 {len(target_docs)} 名医生，每人限制 ≤ {limit} 次，共生成 {added} 条约束"
        ))

    return report


def add_association_constraints(m, doctors, shifts, X, rules):
    """
    Association 约束：两类班次成组指派给同一人。

    业务前提（最新规则）：
      1) 允许跨天，只要前置任务结束时间早于后继任务开始时间即可（时间不重叠）。
      2) 不限层级，不限槽位数，不限技能是否一致。
      3) 关联逻辑：若医生 d 承担了前置任务 A，则必须承担对应的后继任务 B。

    匹配逻辑：
      对于每一个 target 实例，寻找时间上在它之后最近的一个 associate 实例。
    """
    report = []
    for r in rules:
        if r.get("rule_type") != "Association":
            continue

        target = r.get("target_shift")
        assoc = r.get("associate_shift")
        t_ids = _resolve_shift_ids(shifts, target)
        a_ids = _resolve_shift_ids(shifts, assoc)

        if not t_ids:
            report.append(_rep(r, "applied", f"周期内没有前置班次 {target}，保留规则，不添加配对约束"))
            continue
        if not a_ids:
            report.append(_rep(r, "applied", f"周期内没有后继班次 {assoc}，保留规则，不添加配对约束"))
            continue

        # ---- 配对逻辑：允许跨天，基于时间先后 ----
        pairs = []
        reasons = {"no_successor": 0}
        # 周期首端无前置的后继不产生占用联动，尾端无后继同理。

        # 将后继任务按开始时间排序，便于查找
        a_sorted = sorted(a_ids, key=lambda sid: shifts[sid]['begin_time'])

        for tid in t_ids:
            t = shifts[tid]
            # 寻找时间在 t 结束后，且最近的 associate 任务
            valid_a = [aid for aid in a_sorted if shifts[aid]['begin_time'] >= t['end_time']]

            if valid_a:
                # 取时间最近的一个
                pairs.append((tid, valid_a[0]))
            else:
                reasons["no_successor"] += 1

        if not pairs:
            report.append(_rep(
                r, "applied",
                f"周期边界没有完整配对，保留规则，不添加配对约束"
            ))
            continue

        # ---- 约束施加与统计 ----
        added = 0
        excluded = 0
        samples = []

        for tid, aid in pairs:
            # 如果医生被排入前置任务 tid，则必须被排入后继任务 aid
            pair_added = 0
            pair_excl = 0

            for d_id in doctors:
                # 获取医生 d 在 tid 上的所有可能变量
                t_vars = [X[(d_id, tid, i)]
                          for i in range(len(shifts[tid]['reqs']))
                          if (d_id, tid, i) in X]
                # 获取医生 d 在 aid 上的所有可能变量
                a_vars = [X[(d_id, aid, i)]
                          for i in range(len(shifts[aid]['reqs']))
                          if (d_id, aid, i) in X]

                if not t_vars:
                    continue  # 医生本来就不在 tid 的候选池

                if a_vars:
                    # 原本的逻辑：人相同即可
                    # 现在的逻辑：如果在前置任务占了槽位 i，必须在后置任务占槽位 i
                    for i in range(len(shifts[tid]['reqs'])):
                        if (d_id, tid, i) in X:
                            if (d_id, aid, i) in X:
                                m.addConstr(
                                    X[(d_id, tid, i)] <= X[(d_id, aid, i)],
                                    name=f"Rule_{r['rule_id']}_Assoc_{d_id}_{tid}_{aid}_{i}"
                                )
                            else:
                                # 如果后置任务没有该槽位，则前置任务也不能排此人
                                m.addConstr(
                                    X[(d_id, tid, i)] == 0,
                                    name=f"Rule_{r['rule_id']}_AssocExcl_{d_id}_{tid}_{i}"
                                )
                    pair_added += 1
                else:
                    # 如果医生在 aid 不可用，则他在 tid 也不能被选
                    m.addConstr(
                        gp.quicksum(t_vars) == 0,
                        name=f"Rule_{r['rule_id']}_AssocExcl_{d_id}_{tid}"
                    )
                    pair_added += 1
                    pair_excl += 1

            added += pair_added
            excluded += pair_excl
            if len(samples) < 3:
                # 格式化时间用于输出
                t_end = shifts[tid]['end_time'].strftime("%m-%d %H:%M")
                a_beg = shifts[aid]['begin_time'].strftime("%m-%d %H:%M")
                samples.append(f"{tid}(至{t_end})↔{aid}(起{a_beg})")

        detail_parts = [
            f"{len(pairs)} 对实例配对成功",
            f"约束 {added} 条",
            f"因后继不可用排除 {excluded} 个医生",
        ]
        if reasons["no_successor"]:
            detail_parts.append(f"正常周期尾端 {reasons['no_successor']} 个前置任务无后继，跳过配对")
        unmatched = set(a_ids) - {aid for _, aid in pairs}
        if unmatched:
            detail_parts.append(f'正常周期首端 {len(unmatched)} 个后继任务无前置，跳过配对')
        if samples:
            detail_parts.append("示例：" + "、".join(samples))

        report.append(_rep(r, "applied", "，".join(detail_parts)))

    return report


def add_rank_balance_constraints(m, doctors, shifts, X, rules, eps=1e-3):
    """
    职称平衡 RankBalance（同维度逐对比较）：
      value_param 形如 "A > B" 或 "A >= B"，A、B 必须是同一标签维度的两个取值；
      支持 "role:First_line >= role:Second_line" 的显式维度写法；
      语义：A 组每一位医生在 target 主角色槽位上的累计负荷
            不低于 B 组每一位医生的对应负荷（严格时加 eps）；
      仅统计主角色槽位（M:MP / W:PP / D:SP）。
    """
    report = []
    for r in rules:
        if r.get("rule_type") != "RankBalance":
            continue

        target = r.get("target_shift")
        s_ids = _resolve_rule_shift_ids(shifts, r) if target else list(shifts.keys())
        if not s_ids:
            report.append(_rep(r, "skipped", f"任务 {target} 不在算例中"))
            continue

        vp = r.get("value_param", "")
        if ">=" in vp:
            strict = False
            parts = vp.split(">=", 1)
        elif ">" in vp:
            strict = True
            parts = vp.split(">", 1)
        else:
            report.append(_rep(r, "skipped", f"value_param 缺少 > 或 >= : {vp}"))
            continue

        left_raw, right_raw = parts[0].strip(), parts[1].strip()
        left_hint, left_tag = _parse_tag_with_dim(left_raw)
        right_hint, right_tag = _parse_tag_with_dim(right_raw)
        if not left_tag or not right_tag:
            report.append(_rep(r, "skipped", f"value_param 左右标签为空: {vp}"))
            continue

        # ---- 维度一致性校验 ----
        left_dims = _tag_dimensions(doctors, left_tag)
        right_dims = _tag_dimensions(doctors, right_tag)
        if not left_dims:
            report.append(_rep(r, "skipped", f"A '{left_tag}' 在任何维度都无匹配医生"))
            continue
        if not right_dims:
            report.append(_rep(r, "skipped", f"B '{right_tag}' 在任何维度都无匹配医生"))
            continue

        if left_hint and right_hint and left_hint != right_hint:
            report.append(_rep(
                r, "skipped",
                f"A 指定 {left_hint}、B 指定 {right_hint}，非同一维度"
            ))
            continue

        if left_hint and not right_hint:
            if left_hint not in right_dims:
                report.append(_rep(
                    r, "skipped",
                    f"A 指定 {left_hint}，但 B '{right_tag}' 不在该维度（B 在 {sorted(right_dims)}）"
                ))
                continue
            dim = left_hint
        elif right_hint and not left_hint:
            if right_hint not in left_dims:
                report.append(_rep(
                    r, "skipped",
                    f"B 指定 {right_hint}，但 A '{left_tag}' 不在该维度（A 在 {sorted(left_dims)}）"
                ))
                continue
            dim = right_hint
        else:
            common = left_dims & right_dims
            if not common:
                report.append(_rep(
                    r, "skipped",
                    f"A '{left_tag}' 在 {sorted(left_dims)}，"
                    f"B '{right_tag}' 在 {sorted(right_dims)}，无共同维度"
                ))
                continue
            if len(common) > 1:
                report.append(_rep(
                    r, "skipped",
                    f"'{left_tag}' 与 '{right_tag}' 在 {sorted(common)} 多个维度同时出现，"
                    f"请在 value_param 中加维度前缀（如 role:{left_tag}）"
                ))
                continue
            dim = next(iter(common))

        left_docs = _resolve_doctors_in_dim(doctors, left_tag, dim)
        right_docs = _resolve_doctors_in_dim(doctors, right_tag, dim)
        if not left_docs:
            report.append(_rep(r, "skipped", f"{dim}:{left_tag} 无匹配医生"))
            continue
        if not right_docs:
            report.append(_rep(r, "skipped", f"{dim}:{right_tag} 无匹配医生"))
            continue

        # ---- 有效医生（在 target 上有候选变量） ----
        def has_var(d_id):
            return any(
                (d_id, s_id, idx) in X
                for s_id in s_ids
                for idx in range(len(shifts[s_id]['reqs']))
            )

        left_active = [d for d in left_docs if has_var(d)]
        right_active = [d for d in right_docs if has_var(d)]
        if not left_active:
            report.append(_rep(r, "skipped",
                               f"{dim}:{left_tag} 中无医生在 {target} 上有候选变量"))
            continue
        if not right_active:
            report.append(_rep(r, "skipped",
                               f"{dim}:{right_tag} 中无医生在 {target} 上有候选变量"))
            continue

        # Optional assignment counts include every role slot.
        count_assignments = r.get("rank_measure") == "count"

        def doc_load(d_id):
            terms = [
                X[(d_id, s_id, idx)] * (1 if count_assignments else shifts[s_id]['workload'])
                for s_id in s_ids
                for idx in range(len(shifts[s_id]['reqs']))
                if (count_assignments or is_primary_role(shifts[s_id], idx))
                and (d_id, s_id, idx) in X
            ]
            return gp.quicksum(terms) if terms else 0.0

        max_b = m.addVar(lb=0.0, name=f"Rule_{r['rule_id']}_MaxB")
        for d in right_active:
            m.addConstr(max_b >= doc_load(d),
                        name=f"Rule_{r['rule_id']}_MaxB_{d}")

        delta = (1 if count_assignments else eps) if strict else 0.0
        for d in left_active:
            m.addConstr(doc_load(d) >= max_b + delta,
                        name=f"Rule_{r['rule_id']}_LB_{d}")

        report.append(_rep(
            r, "applied",
            f"{dim}:{left_tag}({len(left_active)}人) 每位 "
            f"{'>' if strict else '≥'} {dim}:{right_tag}({len(right_active)}人) 每位"
            f"{' + ' + format(delta, '.4f') if strict else ''}，"
            f"{len(right_active) + len(left_active)} 条约束"
        ))
    return report


def _add_cdp(m, eligible_docs, units, shifts, X, rule):
    """CDP：连续块分配，按槽位特征独立切块"""
    # 1. 按槽位索引（idx）将单元分组。同样的 idx 代表相同的技能/角色要求
    groups = {}
    for uid in units:
        groups.setdefault(uid[1], []).append(uid)  # 以 slot_idx 为键

    added = 0

    # 2. 在每个组内独立进行 CDP 切块
    for slot_idx, group_units in groups.items():
        # 筛选出能够执行该槽位的医生
        group_docs = [d_id for d_id in eligible_docs
                      if any((d_id, sid, slot_idx) in X for sid, _ in group_units)]
        if not group_docs:
            continue

        m_docs = len(group_docs)
        n_units = len(group_units)

        positions = min(m_docs, n_units)

        a, b = divmod(n_units, positions)
        block_sizes = [a + 1 if k < b else a for k in range(positions)]

        # 位置变量 Q
        Q = {}
        for d_id in group_docs:
            for k in range(positions):
                Q[(d_id, k)] = m.addVar(vtype=GRB.BINARY, name=f"CDP_{rule['rule_id']}_{slot_idx}_Q_{d_id}_{k}")

        for d_id in group_docs:
            m.addConstr(gp.quicksum(Q[(d_id, k)] for k in range(positions)) <= 1)
        for k in range(positions):
            m.addConstr(gp.quicksum(Q[(d_id, k)] for d_id in group_docs) == 1)

        starts, ends = [], []
        acc = 0
        for k in range(positions):
            starts.append(acc)
            ends.append(acc + block_sizes[k] - 1)
            acc += block_sizes[k]

        for j, (sid, _) in enumerate(group_units):
            covering = [k for k in range(positions) if starts[k] <= j <= ends[k]]
            for d_id in group_docs:
                assignment = X.get((d_id, sid, slot_idx), 0)
                indicator = gp.quicksum(Q[(d_id, k)] for k in covering)
                m.addConstr(
                    assignment == indicator,
                    name=f"CDP_{rule['rule_id']}_{d_id}_{sid}_{slot_idx}"
                )
                added += 1

    return added, f"CDP 按槽位独立切块，{added} 条约束"


def _add_ddp(m, eligible_docs, units, shifts, X, rule):
    """DDP：轮转分配，按槽位特征独立轮转"""
    groups = {}
    for uid in units:
        groups.setdefault(uid[1], []).append(uid)

    added = 0

    for slot_idx, group_units in groups.items():
        group_docs = [d_id for d_id in eligible_docs
                      if any((d_id, sid, slot_idx) in X for sid, _ in group_units)]
        if not group_docs:
            continue

        m_docs = len(group_docs)
        n_units = len(group_units)

        positions = min(m_docs, n_units)

        Q = {}
        for d_id in group_docs:
            for k in range(positions):
                Q[(d_id, k)] = m.addVar(vtype=GRB.BINARY, name=f"DDP_{rule['rule_id']}_{slot_idx}_Q_{d_id}_{k}")

        for d_id in group_docs:
            m.addConstr(gp.quicksum(Q[(d_id, k)] for k in range(positions)) <= 1)
        for k in range(positions):
            m.addConstr(gp.quicksum(Q[(d_id, k)] for d_id in group_docs) == 1)

        for j, (sid, _) in enumerate(group_units):
            k = j % positions
            for d_id in group_docs:
                assignment = X.get((d_id, sid, slot_idx), 0)
                m.addConstr(
                    assignment == Q[(d_id, k)],
                    name=f"DDP_{rule['rule_id']}_{d_id}_{sid}_{slot_idx}"
                )
                added += 1

    return added, f"DDP 按槽位独立轮转，{added} 条约束"


def add_duty_pattern_constraints(m, doctors, shifts, X, rules):
    """
    值班模式 DutyPattern：
      CDP（连续值班）：按时间切块，每人负责连续的一段。
      DDP（分散值班）：按时间轮转，每人均匀承担。
    """
    report = []
    for r in rules:
        if r.get("rule_type") != "DutyPattern":
            continue

        target = r.get("target_shift")
        pattern = r.get("value_param", "").upper()
        s_ids = _resolve_rule_shift_ids(shifts, r)

        if not s_ids:
            report.append(_rep(r, "skipped", f"任务 {target} 不在算例中"))
            continue
        if pattern not in ("CDP", "DDP"):
            report.append(_rep(r, "skipped", f"未知模式 {pattern}，应为 CDP 或 DDP"))
            continue

        # 拆分单元并按时间（+任务ID+槽位ID）排序
        slot_role = r.get("slot_role", "")
        units = []
        for sid in s_ids:
            labels = shifts[sid]["labels"]
            for slot in range(len(shifts[sid]['reqs'])):
                if slot_role and (slot >= len(labels) or labels[slot] != slot_role):
                    continue
                units.append((shifts[sid]['begin_time'], sid, slot))
        units.sort(key=lambda x: (x[0], x[1], x[2]))
        units = [(sid, slot) for _, sid, slot in units]

        # 筛选候选医生：必须具备至少一个单元的分配资格
        eligible_docs = []
        for d_id in doctors:
            if any((d_id, sid, slot) in X for sid, slot in units):
                eligible_docs.append(d_id)

        if not eligible_docs:
            report.append(_rep(r, "skipped", f"没有医生能覆盖 {target} 的槽位"))
            continue

        if pattern == "CDP":
            added, info = _add_cdp(m, eligible_docs, units, shifts, X, r)
        else:
            added, info = _add_ddp(m, eligible_docs, units, shifts, X, r)

        report.append(_rep(r, "applied" if added > 0 else "skipped", info))

    return report


def add_shift_interval_constraints(m, doctors, shifts, X, rules):
    """
    班次间隔约束 ShiftInterval：
      对 target_shift 指定的一组任务，任意一名医生如果在周期内承担了该组任务，
      则任意两次任务之间，必须满足最小间隔时间（小时）。
    """
    report = []
    for r in rules:
        if r.get("rule_type") != "ShiftInterval":
            continue

        target = r.get("target_shift")
        s_ids = _resolve_shift_ids(shifts, target)

        # 解析最小间隔小时数
        try:
            gap_hours = float(r.get("value_param", 0))
        except (TypeError, ValueError):
            gap_hours = 0.0

        if not s_ids:
            report.append(_rep(r, "skipped", f"任务 {target} 不在算例中"))
            continue
        if gap_hours <= 0:
            report.append(_rep(r, "skipped", "value_param (间隔小时) 未配置或非法"))
            continue

        # 如果任务族中少于2个实例，无法产生间隔冲突
        if len(s_ids) < 2:
            report.append(_rep(r, "applied", f"任务族仅有 {len(s_ids)} 个实例，天然满足间隔约束"))
            continue

        # 预计算时间距离矩阵，避免重复计算
        # 距离定义：j 结束到 jp 开始的时间。如果是负数，说明有重叠，必然小于 gap_hours。
        # 为了简化，我们计算两个任务之间在不重叠情况下的最小绝对时间间隙
        time_gaps = {}
        for idx1, sid1 in enumerate(s_ids):
            for sid2 in s_ids[idx1 + 1:]:
                t1 = shifts[sid1]
                t2 = shifts[sid2]
                # 如果重叠，最小间隙视为 0
                if max(t1['begin_time'], t2['begin_time']) < min(t1['end_time'], t2['end_time']):
                    gap = 0.0
                else:
                    # 不重叠，计算绝对时间差
                    gap = min(
                        abs((t2['begin_time'] - t1['end_time']).total_seconds() / 3600.0),
                        abs((t1['begin_time'] - t2['end_time']).total_seconds() / 3600.0)
                    )
                time_gaps[(sid1, sid2)] = gap
                time_gaps[(sid2, sid1)] = gap

        added = 0
        pair_count = 0

        # 遍历医生
        for d_id in doctors:
            # 提取该医生在所有相关任务上的所有可能变量
            doc_vars = {}
            for s_id in s_ids:
                terms = [X[(d_id, s_id, idx)]
                         for idx in range(len(shifts[s_id]['reqs']))
                         if (d_id, s_id, idx) in X]
                if terms:
                    doc_vars[s_id] = terms

            # 对该医生涉及的实例两两配对
            active_sids = list(doc_vars.keys())
            for i in range(len(active_sids)):
                for j in range(i + 1, len(active_sids)):
                    sid1 = active_sids[i]
                    sid2 = active_sids[j]

                    # 检查时间间隔是否小于要求
                    if time_gaps[(sid1, sid2)] < gap_hours:
                        # 间距不足，互斥约束：X[医生, 任务1] + X[医生, 任务2] <= 1
                        expr1 = gp.quicksum(doc_vars[sid1])
                        expr2 = gp.quicksum(doc_vars[sid2])

                        m.addConstr(
                            expr1 + expr2 <= 1,
                            name=f"Rule_{r['rule_id']}_Interval_{d_id}_{sid1}_{sid2}"
                        )
                        added += 1
                    pair_count += 1

        report.append(_rep(
            r, "applied",
            f"要求间隔 ≥{gap_hours}小时，{len(s_ids)} 个实例共检查了 {pair_count} 对医生任务组合，生成 {added} 条互斥约束"
        ))

    return report


def apply_special_constraints(m, doctors, shifts, X, rules):
    """按规则职责筛选变量；空职责保留旧规则及衔接的全部槽位语义。"""
    if not rules:
        return []
    handlers = {
        'Mandatory': add_mandatory_lock_constraints,
        'Avoided': add_avoided_constraints,
        'WorkloadLimit': add_workload_limit_constraints,
        'Association': add_association_constraints,
        'RankBalance': add_rank_balance_constraints,
        'DutyPattern': add_duty_pattern_constraints,
        'ShiftInterval': add_shift_interval_constraints,
    }
    report = []
    for rule in rules:
        handler = handlers.get(rule.get('rule_type'))
        if handler is None:
            report.append(_rep(rule, 'skipped', '未知规则类别'))
            continue
        layer = rule.get('target_layer', '')
        scoped_shifts = shifts
        if layer:
            scoped_shifts = {sid: shift for sid, shift in shifts.items() if shift['type'] == layer}
        role = rule.get('slot_role', '')
        scoped = {key: var for key, var in X.items() if key[1] in scoped_shifts}
        if role:
            scoped = {key: var for key, var in scoped.items()
                      if shifts[key[1]]['labels'][key[2]] == role}
        if rule.get('rule_type') == 'ShiftInterval' and rule.get('target_tag_or_physician'):
            selected = set(_resolve_doctors(doctors, rule['target_tag_or_physician']))
            if not selected:
                report.append(_rep(rule, 'skipped', '间隔规则没有匹配医生'))
                continue
            scoped = {key: var for key, var in scoped.items() if key[0] in selected}
        report.extend(handler(m, doctors, scoped_shifts, scoped, [rule]))
    return report


def build_decision_variables(m, shifts, shift_req_matches):
    """决策变量：X[(d, s, idx)]，三维解耦班次内角色"""
    X = {}
    for s_id, s in shifts.items():
        for idx in range(len(s['reqs'])):
            for d_id in shift_req_matches[(s_id, idx)]:
                X[(d_id, s_id, idx)] = m.addVar(
                    vtype=GRB.BINARY, name=f"X_{d_id}_{s_id}_{idx}"
                )
    return X


def add_hierarchical_pool_constraints(m, shifts, X):
    """Enforce direct parent assignment and return the validated ancestor sets."""
    parent_specs = {"W": ("monthly_project_id", "M"), "D": ("weekly_project_id", "W")}
    parents = {}
    for shift_id, shift in shifts.items():
        if shift["type"] not in parent_specs:
            continue
        field, parent_type = parent_specs[shift["type"]]
        parent_id = shift.get(field)
        parent = shifts.get(parent_id)
        if parent is None or parent["type"] != parent_type:
            raise ValueError(f"{shift_id}: {field}={parent_id!r} must identify a {parent_type} shift")
        if not parent["begin_time"] <= shift["begin_time"] < shift["end_time"] <= parent["end_time"]:
            raise ValueError(f"{shift_id}: time window must be contained in parent shift {parent_id}")
        parents[shift_id] = parent_id

    ancestors = {}
    for shift_id, parent_id in parents.items():
        ancestors[shift_id] = {parent_id}
        if parent_id in parents:
            monthly_id = parents[parent_id]
            if shifts[shift_id].get("monthly_project_id") not in (None, "", monthly_id):
                raise ValueError(f"{shift_id}: monthly parent disagrees with weekly parent {parent_id}")
            ancestors[shift_id].add(monthly_id)

    assignments = defaultdict(list)
    for (doctor_id, shift_id, _), var in X.items():
        assignments[shift_id, doctor_id].append(var)
    for (shift_id, doctor_id), child_vars in assignments.items():
        if shift_id in parents:
            parent_vars = assignments.get((parents[shift_id], doctor_id), ())
            m.addConstr(
                gp.quicksum(child_vars) <= gp.quicksum(parent_vars),
                name=f"PoolInheritance_{shift_id}_{doctor_id}",
            )
    return ancestors


def build_standard_constraints(m, doctors, shifts, shift_req_matches, X):
    """标准约束：需求满足 + 同任务去重 + 时间窗独占"""
    # 约束 1：精确满足每个需求的人数
    for s_id, s in shifts.items():
        for idx, (req_str, num) in enumerate(s['reqs']):
            cands = shift_req_matches[(s_id, idx)]
            if len(cands) < num:
                raise ValueError(
                    f"班次 {s_id} 第 {idx} 项需求 '{req_str}' "
                    f"候选医生数 {len(cands)} 少于需求 {num}"
                )
            m.addConstr(
                gp.quicksum(X[(d_id, s_id, idx)] for d_id in cands) == num,
                name=f"DemandMatch_{s_id}_{idx}"
            )

    # 约束 2：同一医生在同一任务中不能被重复使用
    for s_id, s in shifts.items():
        for d_id in doctors:
            possible = [idx for idx in range(len(s['reqs']))
                        if (d_id, s_id, idx) in X]
            if len(possible) > 1:
                m.addConstr(
                    gp.quicksum(X[(d_id, s_id, idx)] for idx in possible) <= 1,
                    name=f"NoDupDoctor_{s_id}_{d_id}"
                )

    ancestors = add_hierarchical_pool_constraints(m, shifts, X)

    # 约束 3：时间窗独占
    for d_id in doctors:
        assignments = []
        for (d, s_id, idx) in X:
            if d != d_id:
                continue

            # M 层的非主角色通常视为人员池（不占时间窗）
            if shifts[s_id]['type'] == 'M' and not is_primary_role(shifts[s_id], idx):
                # 特判：如果该任务是补充任务（以 _A 结尾），即使是 PP/SP 角色，也强制占用时间窗
                is_supplementary_task = str(shifts[s_id].get('project_id', '')).endswith('_A')
                if not is_supplementary_task:
                    continue

            assignments.append((s_id, idx))
        n = len(assignments)
        for i in range(n):
            for j in range(i + 1, n):
                s1_id, idx1 = assignments[i]
                s2_id, idx2 = assignments[j]
                s1, s2 = shifts[s1_id], shifts[s2_id]
                if max(s1['begin_time'], s2['begin_time']) >= min(s1['end_time'], s2['end_time']):
                    continue
                if s1_id in ancestors.get(s2_id, ()) or s2_id in ancestors.get(s1_id, ()):
                    continue
                m.addConstr(
                    X[(d_id, s1_id, idx1)] + X[(d_id, s2_id, idx2)] <= 1,
                    name=f"TimeExcl_{d_id}_{s1_id}_{idx1}_{s2_id}_{idx2}"
                )


def load_data(config):
    shift_num = config.get('shift_num')
    phy_num = config.get('phy_num')
    nrows_phys = int(phy_num) if (phy_num is not None and phy_num > 0) else None
    nrows_shift = int(shift_num) if (shift_num is not None and shift_num > 0) else None

    print(f"正在加载数据: {config['physician_file']} 和 {config['shift_file']}...")
    df_phys = pd.read_csv(config['physician_file'], nrows=nrows_phys)
    df_shift = pd.read_csv(config['shift_file'], nrows=nrows_shift)
    print(f"  实际读取 physician {len(df_phys)} 行，shift {len(df_shift)} 行")
    return df_phys, df_shift


def parse_physicians(df_phys):
    doctors = {}
    for _, row in df_phys.iterrows():
        d_id = row['id']

        def split_str(s):
            return [x.strip() for x in str(s).split('/')] if pd.notna(s) else []

        free_intervals = []
        if pd.notna(row['free_intervals']):
            for seg in str(row['free_intervals']).split('/'):
                if '-' in seg:
                    s, e = seg.split('-')
                    free_intervals.append((parse_time(s), parse_time(e)))

        holiday_intervals = []
        if pd.notna(row['holiday_intervals']):
            for seg in str(row['holiday_intervals']).split('/'):
                if '-' in seg:
                    s, e = seg.split('-')
                    holiday_intervals.append((parse_time(s), parse_time(e)))

        doctors[d_id] = {
            'id': d_id,
            'identity': split_str(row.get('identity')),
            'role': split_str(row.get('role')),
            'title': split_str(row.get('title')),
            'position': split_str(row.get('position')),
            'department': split_str(row.get('department')),
            'free_intervals': free_intervals,
            'holiday_intervals': holiday_intervals,
            'is_str': is_str_physician(row.get('position')),
        }
    return doctors


def parse_shifts(df_shift):
    shifts = {}
    for _, row in df_shift.iterrows():
        s_id = row['id']
        if s_id in shifts:
            raise ValueError(f"任务实例 ID 重复: {s_id}")
        if pd.isna(row['begin_time']):
            continue
        b = parse_time(row['begin_time'])
        e = parse_time(row['end_time'])

        reqs = []
        skills, nums = [], []
        if pd.notna(row['res_skill']) and pd.notna(row['res_num']):
            skills = str(row['res_skill']).strip().removesuffix(';').split(';')
            nums = str(row['res_num']).strip().removesuffix(';').split(';')
            for s, n in zip(skills, nums):
                if s.strip() == '':
                    continue
                reqs.append((s.strip(), int(n)))

        labels = str(row['res_label']).strip().removesuffix(';').split(';') if pd.notna(row['res_label']) else []
        labels = [l.strip() for l in labels]
        if len(skills) != len(nums) or len(reqs) != len(labels):
            raise ValueError(f"任务 {s_id} 的技能、人数、角色标签项数不一致")

        shifts[s_id] = {
            'id': s_id,
            'type': row['type'],
            'begin_time': b,
            'end_time': e,
            'workload': float(row['workload']),
            'training_efficiency': float(row['training_efficiency']) if pd.notna(
                row['training_efficiency']) else 0.0,
            'reqs': reqs,
            'labels': labels,
            'project_id': str(row['project_id']).strip() if pd.notna(
                row.get('project_id')) else '',
            'weekly_project_id': str(row['weekly_project_id']).strip() if pd.notna(
                row.get('weekly_project_id')) else '',
            'monthly_project_id': str(row['monthly_project_id']).strip() if pd.notna(
                row.get('monthly_project_id')) else '',
        }
    return shifts


def precompute_matches(doctors, shifts):
    print("正在计算医生与任务需求的匹配关系...")
    shift_req_matches = {}
    for s_id, s in shifts.items():
        for idx, (req_str, num) in enumerate(s['reqs']):
            matched = []
            label = s['labels'][idx] if idx < len(s['labels']) else None
            fully_check = (s['type'] == 'M' and label == 'MP') or \
                          (s['type'] == 'W' and label == 'PP') or \
                          (s['type'] == 'D' and label == 'SP')
            for d_id, doc in doctors.items():
                if check_match(doc, req_str) and check_available(doc, s, fully_check):
                    matched.append(d_id)
            if not matched:
                for d_id, doc in doctors.items():
                    if check_match(doc, req_str) and check_available(doc, s, False):
                        matched.append(d_id)
            if not matched:
                skill_matched = [d_id for d_id, doc in doctors.items()
                                 if check_match(doc, req_str)]
                if skill_matched:
                    print(f"⚠️ 警告: 班次 {s_id} 第 {idx} 项需求 '{req_str}' "
                          f"有 {len(skill_matched)} 名医生技能匹配，但时间窗均不可用")
                else:
                    print(f"⚠️ 警告: 班次 {s_id} 第 {idx} 项需求 '{req_str}' "
                          f"没有任何医生满足技能")
            shift_req_matches[(s_id, idx)] = matched
    return shift_req_matches


def generate_schedule_match(m, X, shifts, doctors):
    """生成 schedule_match 表格：行级匹配明细"""
    detail_cols = [
        "physician_id", "shift_id", "level", "role",
        "required_skill", "workload", "training_eff", "str_label",
        "begin_time", "end_time", "date"
    ]
    rows = []
    if m.SolCount > 0:
        for (d_id, s_id, req_idx), var in X.items():
            if var.x > 0.5:
                s = shifts[s_id]
                label = s['labels'][req_idx] if req_idx < len(s['labels']) else ""
                req_str = s['reqs'][req_idx][0]
                rows.append({
                    "physician_id": d_id,
                    "shift_id": s_id,
                    "level": s['type'],
                    "role": label,
                    "required_skill": req_str,
                    "workload": s['workload'],
                    "training_eff": s['training_efficiency'],
                    "str_label": doctors[d_id]['is_str'],
                    "begin_time": s['begin_time'].strftime("%Y%m%d_%H%M%S"),
                    "end_time": s['end_time'].strftime("%Y%m%d_%H%M%S"),
                    "date": s['begin_time'].strftime("%Y%m%d")
                })
    return pd.DataFrame(rows, columns=detail_cols)


def generate_schedule_data(df_match):
    """生成 schedule_data 表格：横向按日期，纵向按人员"""
    if df_match.empty:
        return pd.DataFrame()

    df = df_match.copy()

    # ===== 核心过滤 =====
    # 忽略 M 层中非 MP 的子层身份任务 (即剔除 M 层的 PP 和 SP)
    # 只保留医生实际承担并占用时间窗的任务
    df = df[(df['level'] != 'M') | (df['role'] == 'MP')]

    if df.empty:
        return pd.DataFrame()

    # 格式化单元格内容：(班次ID, 时间段, 层级, 角色)
    def format_cell(row):
        b_time = row['begin_time'].split('_')[1]
        e_time = row['end_time'].split('_')[1]
        time_str = f"{b_time[:2]}:{b_time[2:4]}-{e_time[:2]}:{e_time[2:4]}"

        cell_str = f"{row['shift_id']}({time_str}, {row['level']}"
        if pd.notna(row['role']) and str(row['role']).strip() != "":
            cell_str += f", {row['role']}"
        cell_str += ")"
        return cell_str

    df['cell_content'] = df.apply(format_cell, axis=1)

    # 如果同一人在同一天有多个班次，用换行符拼接
    df_grouped = df.groupby(['physician_id', 'date'])['cell_content'].apply(lambda x: '\n'.join(x)).reset_index()

    # 透视表
    df_data = df_grouped.pivot(index='physician_id', columns='date', values='cell_content').fillna('')

    # 清理表头
    df_data.columns.name = None
    df_data = df_data.reset_index().rename(columns={'physician_id': 'Physician ID'})
    return df_data


def generate_schedule_shift(df_match, shifts):
    """生成 schedule_shift 表格：每行为一个任务的信息及使用的人员汇总"""
    rows = []
    if df_match.empty:
        return pd.DataFrame()

    # 按 shift_id 分组汇总人员
    assigned_dict = df_match.groupby('shift_id')['physician_id'].apply(list).to_dict()

    for s_id, s in shifts.items():
        # 获取该任务的实际分配人员
        assigned_docs = assigned_dict.get(s_id, [])
        assigned_str = ", ".join(assigned_docs) if assigned_docs else "未分配"

        # 格式化需求信息
        reqs_str = "; ".join([f"{req[0]}:{req[1]}人" for req in s['reqs']])

        rows.append({
            "shift_id": s_id,
            "level": s['type'],
            "begin_time": s['begin_time'].strftime("%Y%m%d_%H%M%S"),
            "end_time": s['end_time'].strftime("%Y%m%d_%H%M%S"),
            "requirements": reqs_str,
            "assigned_physicians": assigned_str,
            "assigned_count": len(assigned_docs)
        })

    df_shift = pd.DataFrame(rows)
    # 按照时间排序
    df_shift = df_shift.sort_values(by="begin_time").reset_index(drop=True)
    return df_shift


def special_constraints_suffix(applied):
    return "rules_on" if applied else "rules_off"


def save_all_results(m, X, shifts, doctors, config, case_name):
    """统一保存三类表格"""
    out_dir = config.get("output_dir", RESULT_DIR)
    os.makedirs(out_dir, exist_ok=True)

    # 1. schedule_match
    df_match = generate_schedule_match(m, X, shifts, doctors)
    match_path = os.path.join(out_dir, f"{case_name}_schedule_match.csv")
    df_match.to_csv(match_path, index=False, encoding="utf-8-sig")

    # 2. schedule_data
    df_data = generate_schedule_data(df_match)
    if not df_data.empty:
        data_path = os.path.join(out_dir, f"{case_name}_schedule_date.csv")
        df_data.to_csv(data_path, index=False, encoding="utf-8-sig")

    # 3. schedule_shift
    df_shift = generate_schedule_shift(df_match, shifts)
    if not df_shift.empty:
        shift_path = os.path.join(out_dir, f"{case_name}_schedule_shift.csv")
        df_shift.to_csv(shift_path, index=False, encoding="utf-8-sig")

    # 4. summary
    status_map = {
        GRB.OPTIMAL: "OPTIMAL", GRB.TIME_LIMIT: "TIME_LIMIT",
        GRB.INFEASIBLE: "INFEASIBLE", GRB.INF_OR_UNBD: "INF_OR_UNBD",
    }
    status_str = status_map.get(m.status, str(m.status))
    objective = m.objVal if m.SolCount > 0 else None

    summary = {
        "case": case_name,
        "special_constraints_enabled": m._special_constraints_enabled,
        "time_limit": m.Params.TimeLimit,
        "mip_gap_target": m.Params.MIPGap,
        "seed": m.Params.Seed,
        "threads": m.Params.Threads,
        "shift_rows": len(shifts),
        "status": status_str,
        "objective": objective,
        "objective_bound": m.ObjBound,
        "mip_gap": m.MIPGap if m.SolCount > 0 else None,
        "solver_runtime_seconds": m.Runtime,
        "assigned_count": len(df_match),
    }
    # 使用与负荷目标相同的实职责口径，保留无任务医生的零负荷。
    if m.SolCount > 0:
        loads = {i: 0.0 for i in doctors}
        for (i, j, r), variable in X.items():
            if is_primary_role(shifts[j], r):
                loads[i] += variable.X * shifts[j]["workload"]
        sum_load = sum(loads.values())
        sum_squares = sum(value ** 2 for value in loads.values())
        summary["total_actual_workload"] = sum_load
        summary["jain_index"] = (
            sum_load ** 2 / (len(doctors) * sum_squares) if sum_squares else 1.0
        )
        summary["load_min"] = min(loads.values())
        summary["load_max"] = max(loads.values())
    df_summary = pd.DataFrame([summary])
    return df_summary


def build_formula_model(doctors, shifts, matches, rules, config, *,
                        enable_special_constraints=True):
    print("正在构建 Gurobi 模型（显式公式版）...")
    model = gp.Model("HD_PSP_Formula")
    model.Params.TimeLimit = config["time_limit"]
    model.Params.MIPGap = config["mip_gap"]
    model.Params.Seed = config.get("seed", 0)
    model.Params.Threads = config.get("threads", 0)
    model.Params.OutputFlag = int(config.get("gurobi_verbose", False))
    by_layer = {layer: [] for layer in ("M", "W", "D")}
    for shift_id, shift in shifts.items():
        by_layer[shift["type"]].append(shift_id)

    # \label{二元变量}: A and x/y/z are binary, as is p below.
    # A is indexed by doctor, task and demand slot. x/y/z are the paper's
    # doctor-task indicators. Fixed-zero variables retain the full index set.
    slots = [(j, r) for j, shift in shifts.items() for r in range(len(shift["reqs"]))]
    # 与 C++ occupies_time 对齐，普通职责仅 M/MP、W/PP、D/SP 实际占时。
    # 月层 _A 补充任务的全部槽位仍为实体职责，普通月 PP/SP 和周 SP 是人员池。
    occupied_slots = {
        j: [
            r for r in range(len(shift["reqs"]))
            if is_primary_role(shift, r)
               or (shift["type"] == "M" and shift["project_id"].endswith("_A"))
        ]
        for j, shift in shifts.items()
    }
    # 实体职责必须由初始可用窗完整覆盖，不能继承公共候选预计算中的交集兜底。
    # 人员池仍按初始正交集筛选；任务间实体占用通过下方互斥约束统一表达。
    eligible = {
        (j, r): {
            i for i in ids
            if check_available(doctors[i], shifts[j], r in occupied_slots[j])
        }
        for (j, r), ids in matches.items()
    }
    # 目标统计也采用同一份有效候选，排除完整可用性不符合的人员。
    matches = {key: sorted(ids) for key, ids in eligible.items()}
    A = model.addVars(
        [(i, j, r) for i in doctors for j, r in slots], vtype=GRB.BINARY, name="A"
    )
    X = {}
    for (i, j, r), variable in A.items():
        if i in eligible[j, r]:
            X[i, j, r] = variable
        else:
            # \label{人员指派的前提}: slot eligibility replaces the all-skill bound.
            # \label{F假期无法安排任务}: availability is included in eligible;
            # an independent F-holiday constraint is not implemented.
            model.addConstr(variable == 0, name=f"Eligibility_{i}_{j}_{r}")

    layer_assignment = {}
    for layer, name in zip(by_layer, ("x", "y", "z")):
        layer_assignment.update(
            model.addVars(list(doctors), by_layer[layer], vtype=GRB.BINARY, name=name)
        )
    # \label{任务必须全覆盖以及班次人数完全一致}: exact demand per slot.
    for j, r in slots:
        model.addConstr(A.sum("*", j, r) == shifts[j]["reqs"][r][1],
                        name=f"Coverage_{j}_{r}")
    for (i, j), variable in layer_assignment.items():
        model.addConstr(variable == A.sum(i, j, "*"), name=f"Participation_{i}_{j}")

    # \label{周医生必须在月班次中指派}: y <= x at the actual monthly parent.
    # \label{日医生必须在周班次中指派}: z <= y at the actual weekly parent.
    # The shared inheritance builder validates parent types, timestamps and
    # ancestor consistency. Each aggregate participation variable is one term.
    ancestors = add_hierarchical_pool_constraints(
        model, shifts, {(i, j, 0): var for (i, j), var in layer_assignment.items()}
    )

    # 虚班次入池必须落实为至少一项后代实职责，不限制下层角色。
    # 月层可由周层或日层实职责兑现，周层由日层实职责兑现。
    # 无后代实职责时右侧为零，禁止通过空人员池满足人数需求。
    actual_descendants = defaultdict(list)
    for (i, j, r), variable in X.items():
        if r in occupied_slots[j]:
            for parent_id in ancestors.get(j, ()):
                actual_descendants[i, parent_id].append(variable)
    for (i, j, r), variable in X.items():
        if shifts[j]["type"] in ("M", "W") and r not in occupied_slots[j]:
            model.addConstr(
                variable <= gp.quicksum(actual_descendants[i, j]),
                name=f"PoolUsage_{i}_{j}_{r}",
            )

    # \label{判断两个任务是否分配给了同一个医生}: both inequalities define p.
    # \label{医生作业时间的独占性}: overlapping occupied slots cannot share a doctor.
    # p is the conjunction of the two participation indicators. Separate
    # role-slot inequalities preserve non-occupying pool memberships.
    # 父池继承仅提供人员资格，不恢复已被其他实体职责占用的时间。
    # 父子任务也执行实体槽位互斥，禁止 M/MP 与其 W/PP 或 D/SP 重叠复用。
    for j, k in combinations(shifts, 2):
        first, second = shifts[j], shifts[k]
        overlap = max(first["begin_time"], second["begin_time"]) < min(
            first["end_time"], second["end_time"]
        )
        for i in doctors:
            left, right = layer_assignment[i, j], layer_assignment[i, k]
            both = model.addVar(vtype=GRB.BINARY, name=f"p_{i}_{j}_{k}")
            model.addConstr(2 * both <= left + right)
            model.addConstr(left + right <= 1 + both)
            if overlap and occupied_slots[j] and occupied_slots[k]:
                all_slots_occupy = (
                        len(occupied_slots[j]) == len(first["reqs"])
                        and len(occupied_slots[k]) == len(second["reqs"])
                )
                if all_slots_occupy:
                    model.addConstr(both == 0, name=f"TimeExcl_{i}_{j}_{k}")
                else:
                    model.addConstr(
                        gp.quicksum(A[i, j, r] for r in occupied_slots[j])
                        + gp.quicksum(A[i, k, r] for r in occupied_slots[k]) <= 1,
                        name=f"TimeExcl_{i}_{j}_{k}",
                    )

    model._special_constraints_enabled = enable_special_constraints
    model._special_constraints_applied = False
    # \label{约束分类}: the following source labels map to shared rule handlers.
    # \label{班次锁定与避让}: Mandatory/Avoided fix assignment participation.
    # \label{班次衔接}: Association links corresponding slots in paired shift
    # families. The source max(p) expresses only at least one shared doctor.
    # \label{班次上限}: WorkloadLimit counts assignments by family and period.
    # \label{高级医生的任务次数比低级的要少}: RankBalance compares explicit
    # same-dimension label groups using the direction and measure from CSV.
    # \label{连续值班和分散值班人员必须全部参与}: position assignment selects
    # at most one position per candidate; all participate if positions suffice.
    # \label{连续或分散值班时人员的作业数量差值最大为1}: block/round sizes
    # balance assignments among the selected doctors for single-person slots.
    # \label{连续值班时分组任务的顺序1}: unique CDP positions order blocks.
    # \label{连续值班时分组任务的顺序2}: position order cannot form a cycle.
    # \label{连续值班时间顺序}: sorted shifts are assigned in contiguous blocks.
    # \label{分散值班时分组任务的顺序1}: unique DDP positions order each round.
    # \label{分散值班时分组任务的顺序2}: position order cannot form a cycle.
    # \label{分散值班时间顺序}: each round repeats the same position sequence.
    # \label{班次间隔时间要求_基于p}: ShiftInterval prohibits joint assignment
    # on pairs below the configured gap with direct slot inequalities.
    if enable_special_constraints and rules:
        model.update()
        before = model.NumConstrs
        print(f"加载 {len(rules)} 条规则")
        for report in apply_special_constraints(model, doctors, shifts, X, rules):
            flag = "!!" if report["status"] == "invalid" else "  "
            print(f"{flag}[rule] {report['rule_id']} {report['type']} {report['target']} "
                  f"-> {report['status']}: {report['detail']}")
        model.update()
        model._special_constraints_applied = model.NumConstrs > before

    # \label{Jain公平指数}, \label{总负荷常数}: shared exact Jain term.
    load_cost, total_workload = build_objective_load(
        model, doctors, shifts, X, config
    )
    holiday_cost, holiday_occ, holiday_max = build_objective_holiday(
        doctors, shifts, matches, X, config
    )
    training_cost, current_eff, total_eff_max, _ = build_objective_training(
        model, doctors, shifts, matches, X, config
    )
    # \label{主目标all}: shared objective across all three layers.
    model.setObjective(load_cost + holiday_cost + training_cost, GRB.MINIMIZE)
    model.optimize()
    if config.get("print_log", True):
        breakdown = extract_objective_breakdown(
            model, X, doctors, shifts, config,
            holiday_occ, current_eff, total_eff_max,
            compute_total_holiday_hours(doctors), holiday_max,
            total_workload,
        )
        print_solver_log(model, breakdown)
    return model, X


def run_single_case(name, base_config):
    suffix = "" if name == "full" else f"_{name}"
    # 两端共用正式算例目录，避免迁移后继续读取其他目录的旧输入。
    input_dir = Path(__file__).resolve().parents[1] / "python_code" / "example_data"

    config = {
        **base_config,
        "output_dir": base_config.get("output_dir", RESULT_DIR),
        "physician_file": input_dir / f"physician{suffix}.csv",
        "shift_file": input_dir / f"shift{suffix}.csv",
        "rules_file": input_dir / f"rules{suffix}.csv",
    }
    rules_file = config["rules_file"]
    print(f"  规则文件: {rules_file if rules_file.exists() else '无'}")
    physician_rows, shift_rows = load_data(config)
    doctors = parse_physicians(physician_rows)
    shifts = parse_shifts(shift_rows)
    matches = precompute_matches(doctors, shifts)
    rules = load_rules(config)
    model, X = build_formula_model(doctors, shifts, matches, rules, config)
    with model:
        return save_all_results(model, X, shifts, doctors, config, name)


def plot_schedule_gantt(data_size, *, result_dir=None, enable_special_constraints=False,
                        output_dir=None, show=False):
    """按规模读取公式版排程，输出人员使用甘特图，返回 PNG 文件路径。

    data_size 可传 50、"50"、"N50" 或 "full"。默认读取 result_f，
    自定义结果目录可通过 result_dir 指定。所有登记均展示，虚职责用斜线区分。
    函数只读取已有结果，不触发求解，不修改排程。show=True 时额外显示窗口。
    """

    # 统一规模与规则后缀，严格读取对应文件，避免自动选中另一批排程。
    name = str(data_size).strip()
    if name.lower() == 'full':
        name = 'full'
    else:
        number = name.upper().removeprefix('N')
        if not number.isdigit() or int(number) <= 0:
            raise ValueError('data_size 必须为正整数、N50 形式或 full')
        name = f'N{int(number)}'
    directory = Path(result_dir) if result_dir is not None else RESULT_DIR
    suffix = special_constraints_suffix(enable_special_constraints)
    source = directory / f'{name}_schedule_match_{suffix}.csv'
    if not source.is_file():
        raise FileNotFoundError(f'未找到排程结果 {source}，请先求解或指定 result_dir')
    rows = pd.read_csv(source, dtype=str, keep_default_na=False, encoding='utf-8-sig')
    required = {'physician_id', 'shift_id', 'level', 'role', 'begin_time', 'end_time'}
    if not required.issubset(rows.columns):
        raise ValueError(f'排程结果缺少列 {sorted(required - set(rows.columns))}')
    if rows.empty:
        raise ValueError(f'排程结果为空 {source}')
    if rows[list(required)].eq('').any().any():
        raise ValueError('排程结果存在空人员、任务、层级、角色或时间')
    if not rows.level.isin(['M', 'W', 'D']).all() or not rows.role.isin(['MP', 'PP', 'SP']).all():
        raise ValueError('排程结果存在非法层级或角色')
    for field in ('begin_time', 'end_time'):
        rows[field] = pd.to_datetime(rows[field], format='%Y%m%d_%H%M%S', errors='raise')
    if not rows.end_time.gt(rows.begin_time).all():
        raise ValueError('排程结果存在非正时长任务')

    # 每位已使用医生占一行，同层重叠任务分成小条带，跨层采用不同宽度与深度。
    physicians = sorted(rows.physician_id.unique(), key=str.casefold)
    positions = {doctor: index for index, doctor in enumerate(physicians)}
    colors = {'M': '#C7DFF0', 'W': '#629BC4', 'D': '#173F6B'}
    heights = {'M': .86, 'W': .56, 'D': .28}
    primary = {'M': 'MP', 'W': 'PP', 'D': 'SP'}
    fig, ax = plt.subplots(figsize=(18, max(5, .30 * len(physicians) + 2.2)))
    try:
        for level in ('M', 'W', 'D'):
            for doctor, group in rows[rows.level.eq(level)].groupby('physician_id', sort=False):
                endings, bars = [], []
                for row in group.sort_values(['begin_time', 'end_time', 'shift_id']).to_dict('records'):
                    start = mdates.date2num(row['begin_time'].to_pydatetime())
                    end = mdates.date2num(row['end_time'].to_pydatetime())
                    lane = next((i for i, finish in enumerate(endings) if finish <= start), len(endings))
                    if lane == len(endings):
                        endings.append(end)
                    else:
                        endings[lane] = end
                    bars.append((row, start, end, lane))
                lane_height = heights[level] / len(endings)
                for row, start, end, lane in bars:
                    bottom = positions[doctor] - heights[level] / 2 + lane * lane_height
                    # 普通 M/PP、M/SP、W/SP 仅登记池成员，_A 补充任务全部实体占时。
                    project = row['shift_id'].rsplit('_', 1)[0]
                    occupied = row['role'] == primary[level] or (level == 'M' and project.endswith('_A'))
                    ax.broken_barh([(start, end - start)], (bottom, lane_height * .92),
                                   facecolors=colors[level], edgecolors='#50677D', linewidth=.35,
                                   hatch=None if occupied else '///',
                                   zorder={'M': 2, 'W': 3, 'D': 4}[level])

        # 自动选择时间刻度，保留真实跨夜时段，并在人员行间绘制淡网格。
        locator = mdates.AutoDateLocator(minticks=5, maxticks=16)
        ax.xaxis.set_major_locator(locator)
        ax.xaxis.set_major_formatter(mdates.ConciseDateFormatter(locator))
        ax.set_yticks(range(len(physicians)), labels=physicians, fontsize=8)
        ax.set_ylim(len(physicians) - .4, -.6)
        ax.set_xlim(mdates.date2num(rows.begin_time.min().to_pydatetime()) - .03,
                    mdates.date2num(rows.end_time.max().to_pydatetime()) + .03)
        ax.set_xlabel('Time')
        ax.set_ylabel('Physician ID')
        ax.set_title(f'Physician assignments | {name} | {suffix}')
        ax.grid(axis='x', color='#D8DDE3', linewidth=.5, zorder=0)
        for y in range(len(physicians)):
            ax.axhline(y + .5, color='#EEF1F4', linewidth=.5, zorder=0)
        ax.legend(handles=[Patch(facecolor=colors[level], edgecolor='#50677D', label=label)
                           for level, label in [('M', 'Monthly'), ('W', 'Weekly'), ('D', 'Daily')]]
                          + [Patch(facecolor='white', edgecolor='#50677D', hatch='///',
                                   label='Pool membership (non-occupying)')],
                  loc='lower left', bbox_to_anchor=(0, 1.02), ncol=4, frameon=False)
        fig.tight_layout()

        # 与 CSV 使用相同规模、规则后缀。保存后释放画布，批量绘图不积累内存。
        target = f"./pic/{name}_schedule_gantt_{suffix}.png"
        fig.savefig(target, dpi=180, bbox_inches='tight')
        if show:
            plt.show()
    finally:
        plt.close(fig)
    print(f'甘特图已保存 {target}')
    return target


def main(cases=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("cases", nargs="*")
    parser.add_argument("--no-rules", action="store_true")
    parser.add_argument("--time-limit", type=float, default=1800)
    parser.add_argument("--mip-gap", type=float, default=0.9)
    parser.add_argument("--seed", type=int, default=0)
    parser.add_argument("--threads", type=int, default=0)
    parser.add_argument("--output-dir", type=Path)
    args = parser.parse_args()
    root = Path(__file__).resolve().parent
    config = {
        "input_dir": root.parent / "python_code" / "example_data",
        "output_dir": RESULT_DIR,
        "time_limit": args.time_limit,
        "mip_gap": args.mip_gap,
        "seed": args.seed,
        "threads": args.threads,
        "w_month": 0.8,
        "w_holiday": 0.1,
        "w_training": 0.1,
    }
    # 默认执行正式目录中本轮已更新的规模，其他规模须先重新生成输入。
    summaries = pd.DataFrame()
    for name in cases:
        print(f"\n=== 运行算例: {name} ===")
        summary = run_single_case(name, config)
        summaries = pd.concat([summaries, summary])

    summaries.to_csv(f"{config['output_dir']}/summary.csv", index=False, encoding="utf-8-sig")

    return


if __name__ == "__main__":
    # main(["N50","N100","N200"])
    main(["N50"])
    # 单独绘图
    # plot_schedule_gantt(100)
