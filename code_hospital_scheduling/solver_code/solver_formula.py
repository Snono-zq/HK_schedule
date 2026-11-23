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
* The three objective weights and component builders are shared with
  solver_main.py. Jain fairness uses primary-role workload across all layers.
"""

import argparse
from itertools import combinations
from pathlib import Path

import gurobipy as gp
from gurobipy import GRB
import pandas as pd

import solver_main as common

RESULT_DIR = Path(__file__).resolve().parent / "result_f"


def build_formula_model(doctors, shifts, matches, rules, config, *,
                        enable_special_constraints=True):
    print("正在构建 Gurobi 模型（显式公式版）...")
    model = gp.Model("HD_PSP_Formula")
    model.Params.TimeLimit = config["time_limit"]
    model.Params.MIPGap = config["mip_gap"]
    model.Params.OutputFlag = int(config.get("gurobi_verbose", False))
    by_layer = {layer: [] for layer in ("M", "W", "D")}
    for shift_id, shift in shifts.items():
        by_layer[shift["type"]].append(shift_id)

    # \label{二元变量}: A and x/y/z are binary, as is p below.
    # A is indexed by doctor, task and demand slot. x/y/z are the paper's
    # doctor-task indicators. Fixed-zero variables retain the full index set.
    slots = [(j, r) for j, shift in shifts.items() for r in range(len(shift["reqs"]))]
    eligible = {key: set(ids) for key, ids in matches.items()}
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
    ancestors = common.add_hierarchical_pool_constraints(
        model, shifts, {(i, j, 0): var for (i, j), var in layer_assignment.items()}
    )

    # \label{判断两个任务是否分配给了同一个医生}: both inequalities define p.
    # \label{医生作业时间的独占性}: overlapping occupied slots cannot share a doctor.
    # p is the conjunction of the two participation indicators. Separate
    # role-slot inequalities preserve the monthly pool occupancy semantics.
    occupied_slots = {
        j: [
            r for r in range(len(shift["reqs"]))
            if shift["type"] != "M" or common.is_primary_role(shift, r)
            or shift["project_id"].endswith("_A")
        ]
        for j, shift in shifts.items()
    }
    for j, k in combinations(shifts, 2):
        first, second = shifts[j], shifts[k]
        overlap = max(first["begin_time"], second["begin_time"]) < min(
            first["end_time"], second["end_time"]
        )
        nested = j in ancestors.get(k, ()) or k in ancestors.get(j, ())
        for i in doctors:
            left, right = layer_assignment[i, j], layer_assignment[i, k]
            both = model.addVar(vtype=GRB.BINARY, name=f"p_{i}_{j}_{k}")
            model.addConstr(2 * both <= left + right)
            model.addConstr(left + right <= 1 + both)
            if overlap and not nested and occupied_slots[j] and occupied_slots[k]:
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
        for report in common.apply_special_constraints(model, doctors, shifts, X, rules):
            flag = "!!" if report["status"] == "invalid" else "  "
            print(f"{flag}[rule] {report['rule_id']} {report['type']} {report['target']} "
                  f"-> {report['status']}: {report['detail']}")
        model.update()
        model._special_constraints_applied = model.NumConstrs > before

    # \label{Jain公平指数}, \label{总负荷常数}: shared exact Jain term.
    load_cost, total_workload = common.build_objective_load(
        model, doctors, shifts, X, config
    )
    holiday_cost, holiday_occ, holiday_max = common.build_objective_holiday(
        doctors, shifts, matches, X, config
    )
    training_cost, current_eff, total_eff_max, _ = common.build_objective_training(
        model, doctors, shifts, matches, X, config
    )
    # \label{主目标all}: shared objective across all three layers.
    model.setObjective(load_cost + holiday_cost + training_cost, GRB.MINIMIZE)
    model.optimize()
    if config.get("print_log", True):
        breakdown = common.extract_objective_breakdown(
            model, X, doctors, shifts, config,
            holiday_occ, current_eff, total_eff_max,
            common.compute_total_holiday_hours(doctors), holiday_max,
            total_workload,
        )
        common.print_solver_log(model, breakdown)
    return model, X


def run_single_case(name, base_config, *, enable_special_constraints=True):
    suffix = "" if name == "full" else f"_{name}"
    # input_dir = Path(base_config.get("input_dir", Path(__file__).resolve().parent / "input"))
    input_dir = Path("C:/AA_academia/A_hk_hospital/code_hospital_scheduling/python_code/example_data")

    config = {
        "output_dir": RESULT_DIR,
        **base_config,
        "physician_file": input_dir / f"physician{suffix}.csv",
        "shift_file": input_dir / f"shift{suffix}.csv",
        "rules_file": input_dir / f"rules{suffix}.csv",
    }
    rules_file = config["rules_file"]
    print(f"  规则文件: {rules_file if rules_file.exists() else '无'}")
    physician_rows, shift_rows = common.load_data(config)
    doctors = common.parse_physicians(physician_rows)
    shifts = common.parse_shifts(shift_rows)
    matches = common.precompute_matches(doctors, shifts)
    rules = common.load_rules(config) if enable_special_constraints else []
    model, X = build_formula_model(
        doctors, shifts, matches, rules, config,
        enable_special_constraints=enable_special_constraints,
    )
    with model:
        return common.save_all_results(model, X, shifts, doctors, config, name)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("cases", nargs="*")
    parser.add_argument("--no-rules", action="store_true")
    parser.add_argument("--time-limit", type=float, default=100)
    args = parser.parse_args()
    root = Path(__file__).resolve().parent
    config = {
        "input_dir": root / "input",
        "output_dir": RESULT_DIR,
        "time_limit": args.time_limit,
        "mip_gap": 0.5,
        "w_month": 0.8,
        "w_holiday": 0.1,
        "w_training": 0.1,
    }
    # cases = args.cases or ["N50", "N100", "N200", "N500", "N1000", "N2000"]
    # cases = ["N50", "N100", "N200", "N500", "N1000", "N2000"]
    cases = ["N50", "N100", "N200"]
    # cases = ["N100"]
    enable_special_constraints = False
    # enable_special_constraints = True
    summaries = []
    for name in cases:
        print(f"\n=== 运行算例: {name} ===")
        summary = run_single_case(
            name, config, enable_special_constraints=enable_special_constraints
        )
        summaries.append(summary)
    all_cases = pd.concat(summaries, ignore_index=True)
    for applied, group in all_cases.groupby("special_constraints_applied"):
        suffix = common.special_constraints_suffix(applied)
        group.to_csv(
            config["output_dir"] / f"all_cases_summary_{suffix}.csv",
            index=False, encoding="utf-8-sig",
        )


if __name__ == "__main__":
    main()
