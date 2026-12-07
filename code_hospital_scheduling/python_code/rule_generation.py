"""依据实验设定生成规则；参考可行解保证指定、避让不破坏联合可行性。"""
from collections import Counter, defaultdict
from pathlib import Path
import math
import sys
import pandas as pd

def validate_rules(rules, shift_rows, physician_rows, reference_assignments):
    """独立核对 CSV 对象及参考排班，拒绝未引用本批对象、空序列或违规解。"""
    sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'solver_code'))
    import solver_formula as s
    doctors, shifts = s.parse_physicians(physician_rows), s.parse_shifts(shift_rows)
    selected = set(map(tuple, reference_assignments))
    by_slot = defaultdict(set)
    for doctor, task, slot in selected:
        by_slot[task, slot].add(doctor)
    issues = []
    if rules.drop(columns=['rule_id']).duplicated().any():
        issues.append('重复规则')
    if rules['period'].fillna('').ne('').any():
        issues.append('整周期规则不应限定月份或周')
    if rules.rule_id.duplicated().any():
        issues.append('规则 ID 重复')
    for sid, shift in shifts.items():
        for i, (skill, num) in enumerate(shift['reqs']):
            ds = by_slot[sid, i]
            if len(ds) != num or any(not s.check_match(doctors[d], skill) for d in ds):
                issues.append(f'需求/技能不满足: {sid}/{i}')
    counts = Counter(rules.rule_type)
    if counts['Association'] != 2:
        issues.append('衔接规则必须恰为两条')
    required = {'Mandatory', 'Avoided', 'Association', 'ShiftInterval', 'WorkloadLimit', 'RankBalance', 'DutyPattern'}
    if set(counts) != required:
        issues.append('特殊规则类别不完整')
    for r in rules.fillna('').to_dict('records'):
        ids = s._resolve_rule_shift_ids(shifts, r)
        if r['rule_type'] == 'Association' and not ids:
            continue  # 周期首端仅有后继或该族不在截取范围内。
        if not ids or any(shifts[sid]['type'] != 'M' for sid in ids):
            issues.append(f"任务/周期不存在: {r['rule_id']}")
            continue
        kind = r['rule_type']
        def assigned(d, sid, slot=None):
            return any(d in by_slot[sid, i] for i, label in enumerate(shifts[sid]['labels'])
                       if (slot is None or slot == i) and (not r['slot_role'] or label == r['slot_role']))
        if kind in ['Mandatory', 'Avoided']:
            d = r['target_tag_or_physician']
            if d not in doctors or any(assigned(d, sid) != (kind == 'Mandatory') for sid in ids):
                issues.append(f"指定/避让不满足: {r['rule_id']}")
            elif any(not any(s.check_match(doctors[d], skill) and s.check_available(doctors[d], shifts[sid], False)
                             for i, (skill, _) in enumerate(shifts[sid]['reqs'])
                             if not r['slot_role'] or shifts[sid]['labels'][i] == r['slot_role']) for sid in ids):
                issues.append(f"指定/避让对象不是合法候选: {r['rule_id']}")
        elif kind == 'WorkloadLimit':
            ds = s._resolve_doctors(doctors, r['target_tag_or_physician'])
            if not ds or any(sum(assigned(d, sid) for sid in ids) > int(r['value_param']) for d in ds):
                issues.append(f"数量上限不满足: {r['rule_id']}")
        elif kind == 'RankBalance':
            left, right = r['value_param'].split('>=')
            dim_a, a = left.strip().split(':'); dim_b, b = right.strip().split(':')
            aa, bb = s._resolve_doctors_in_dim(doctors, a, dim_a), s._resolve_doctors_in_dim(doctors, b, dim_b)
            def eligible(d):
                return any(s.check_match(doctors[d], skill) and s.check_available(doctors[d], shifts[sid], False)
                           for sid in ids for i, (skill, _) in enumerate(shifts[sid]['reqs'])
                             if not r['slot_role'] or shifts[sid]['labels'][i] == r['slot_role'])
            aa, bb = [d for d in aa if eligible(d)], [d for d in bb if eligible(d)]
            if dim_a != dim_b or not aa or not bb or any(sum(assigned(x, sid) for sid in ids) < sum(assigned(y, sid) for sid in ids) for x in aa for y in bb):
                issues.append(f"人数偏序不满足: {r['rule_id']}")
        elif kind == 'Association':
            successors = [sid for sid in s._resolve_shift_ids(shifts, r['associate_shift']) if shifts[sid]['type'] == 'M']
            for sid in ids:
                legal = sorted([aid for aid in successors if shifts[aid]['begin_time'] >= shifts[sid]['end_time']], key=lambda aid: shifts[aid]['begin_time'])
                if not legal:
                    continue  # 已单独登记的周期边界，不伪造后继。
                aid = legal[0]
                for i in range(len(shifts[sid]['reqs'])):
                    if {d for d in doctors if assigned(d, sid, i)} != {d for d in doctors if assigned(d, aid, i)}:
                        issues.append(f'衔接槽位人员不一致: {sid}/{aid}/{i}')
        elif kind == 'ShiftInterval':
            for d in s._resolve_doctors(doctors, r['target_tag_or_physician']):
                tasks = sorted([shifts[sid] for sid in ids if assigned(d, sid)], key=lambda v: v['begin_time'])
                if any((b['begin_time'] - a['end_time']).total_seconds() < float(r['value_param']) * 3600 for a, b in zip(tasks, tasks[1:])):
                    issues.append(f"间隔不满足: {r['rule_id']}/{d}")
        elif kind == 'DutyPattern':
            ordered = sorted(ids, key=lambda sid: shifts[sid]['begin_time'])
            if len(ordered) < 2:
                issues.append(f"值班模式没有重复序列: {r['rule_id']}")
            for i, label in enumerate(shifts[ordered[0]]['labels']):
                if label != r['slot_role']:
                    continue
                sequence = [tuple(sorted(d for d in doctors if assigned(d, sid, i))) for sid in ordered]
                skill = shifts[ordered[0]]['reqs'][i][0]
                # 与候选计算相同，先检查完整时段，空池时退回部分时段。
                candidates = set()
                for sid in ordered:
                    local = {d for d in doctors if s.check_match(doctors[d], skill)
                             and s.check_available(doctors[d], shifts[sid], True)}
                    if not local:
                        local = {d for d in doctors if s.check_match(doctors[d], skill)
                                 and s.check_available(doctors[d], shifts[sid], False)}
                    candidates.update(local)
                positions = min(len(candidates), len(ordered))
                sizes = Counter(sequence)
                if not positions or len(sizes) != positions or any(len(v) != 1 for v in sequence):
                    issues.append(f"模式参与人数不满足: {r['rule_id']}/{i}")
                    continue
                low, remainder = divmod(len(ordered), positions)
                expected = [low + 1] * remainder + [low] * (positions - remainder)
                if sorted(sizes.values()) != sorted(expected):
                    issues.append(f"模式次数不均衡: {r['rule_id']}/{i}")
                if r['value_param'] == 'CDP':
                    blocks = [v for j, v in enumerate(sequence) if not j or v != sequence[j-1]]
                    if len(blocks) != len(set(blocks)):
                        issues.append(f"CDP 非连续块: {r['rule_id']}/{i}")
                else:
                    period = len(set(sequence))
                    if any(v != sequence[j % period] for j, v in enumerate(sequence)):
                        issues.append(f"DDP 非轮转: {r['rule_id']}/{i}")
    if issues:
        raise ValueError('; '.join(issues[:20]))
    return dict(checked_rules=len(rules), checked_tasks=len(shifts), violations=0)


def generate_rules(shift_rows, physician_rows, *, config):
    """整个输入范围为一个周期；配置由调用入口传入，生成失败不写文件。"""
    import gurobipy as gp
    sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'solver_code'))
    import solver_formula as s
    if shift_rows.id.duplicated().any() or physician_rows.id.duplicated().any():
        raise ValueError('同批数据存在重复 ID')
    doctors, shifts = s.parse_physicians(physician_rows), s.parse_shifts(shift_rows)
    monthly = {sid: v for sid, v in shifts.items() if v['type'] == 'M'}
    if not monthly:
        raise ValueError('没有月层班次')
    ratios = config['ratios']
    kinds = {'Mandatory', 'Avoided', 'ShiftInterval', 'WorkloadLimit', 'RankBalance', 'DutyPattern'}
    if set(ratios) != kinds or any(not math.isfinite(v) or not 0 < v <= 1 for v in ratios.values()):
        raise ValueError('必须配置全部六项比例，且比例在 (0, 1] 内')
    targets = {kind: max(1, math.floor(ratio * len(monthly) + .5)) for kind, ratio in ratios.items()}
    # 两种模式共享总量，小规模各保留一条；总量为奇数时 DDP 多一条。
    targets['DutyPattern'] = max(2, targets['DutyPattern'])
    targets['CDP'] = targets['DutyPattern'] // 2
    targets['DDP'] = targets['DutyPattern'] - targets['CDP']
    if tuple(map(tuple, config['association_pairs'])) != (('COORD', 'COORD_A'), ('NC', 'NC_A')):
        raise ValueError('衔接固定为 COORD→COORD_A 与 NC→NC_A')
    if config['time_limit'] <= 0 or config['interval_hours'] <= 0 or config['workload_slack'] < 0:
        raise ValueError('求解时间和间隔必须为正，次数余量不得为负')
    matches = s.precompute_matches(doctors, shifts)
    families = defaultdict(list)
    for sid in sorted(monthly, key=lambda sid: (monthly[sid]['begin_time'], sid)):
        families[monthly[sid]['project_id']].append(sid)
    mp_slots = {sid: [i for i, label in enumerate(v['labels']) if label == 'MP']
                for sid, v in monthly.items()}
    eligible = {name: sorted({d for sid in ids for i in mp_slots[sid] for d in matches[sid, i]})
                for name, ids in families.items()}
    rules, details, counter = [], [], Counter()

    def row(kind, target, doctor='', associate='', value='', role='MP', measure=''):
        """构造整周期规则，period 留空。"""
        return dict(rule_id=f'{kind}_{counter[kind] + 1:03d}', rule_type=kind,
                    target_shift=target, target_tag_or_physician=doctor,
                    associate_shift=associate, value_param=str(value), is_enforced=1,
                    period='', slot_role=role, rank_measure=measure, target_layer='M')

    def accept(rule):
        """登记已确认规则，确保编号连续。"""
        rules.append(rule)
        counter[rule['rule_type']] += 1

    # 固定衔接保留全部对应槽位；周期边界沿用现有报告方式。
    for before, after in config['association_pairs']:
        used, pairs, missing = set(), [], []
        for sid in families.get(before, []):
            legal = [aid for aid in families.get(after, []) if shifts[aid]['begin_time'] >= shifts[sid]['end_time']]
            if not legal:
                missing.append(sid)
                continue
            aid = legal[0]
            if aid in used or shifts[sid]['reqs'] != shifts[aid]['reqs'] or shifts[sid]['labels'] != shifts[aid]['labels']:
                raise ValueError(f'衔接非一一配对或槽位不一致: {sid}/{aid}')
            for i, (_, num) in enumerate(shifts[sid]['reqs']):
                if len(set(matches[sid, i]) & set(matches[aid, i])) < num:
                    raise ValueError(f'衔接共同候选不足: {sid}/{aid}/{i}')
            used.add(aid)
            pairs.append([sid, aid])
        # 周期边界可以没有完整配对，两条班次族规则始终保留。
        accept(row('Association', before, associate=after, role=''))
        details.append(dict(target=before, pairs=pairs, missing_successor=missing,
                            unmatched_successors=sorted(set(families.get(after, [])) - used)))

    # 模式按完整班次族生成，两种模式不重复使用同一序列。
    pattern_names = [name for name, ids in families.items() if len(ids) >= 2
                     and mp_slots[ids[0]] and all(mp_slots[sid] == mp_slots[ids[0]] for sid in ids)
                     and all(shifts[sid]['reqs'][i][1] == 1 for sid in ids for i in mp_slots[sid])]
    if len(pattern_names) < targets['CDP'] + targets['DDP']:
        raise ValueError(f"模式序列不足: CDP/DDP 共需 {targets['CDP'] + targets['DDP']}，仅有 {len(pattern_names)}")
    model = gp.Model('RulesFeasibility')
    model.Params.OutputFlag = 0
    model.Params.TimeLimit = config['time_limit']
    model.Params.Seed = config['seed']
    model.Params.Threads = config['threads']
    try:
        X = s.build_decision_variables(model, shifts, matches)
        s.build_standard_constraints(model, doctors, shifts, matches, X)
        model.update()
        reports = s.apply_special_constraints(model, doctors, shifts, X, rules)
        if any(r['status'] != 'applied' for r in reports):
            raise ValueError(f'衔接未应用: {reports}')
        model.setObjective(0)
        model.optimize()
        if not model.SolCount:
            raise ValueError(f'衔接与基础约束未取得可行解，状态 {model.Status}')
        # 联合选择模式及班次族，避免先选 CDP 耗尽 DDP 的可行序列。
        selectors, candidate_rows = {}, {}
        for pattern in ('CDP', 'DDP'):
            priorities = config['pattern_priority'][pattern]
            names = sorted(pattern_names, key=lambda n: (priorities.index(n) if n in priorities else len(priorities), n))
            for name in names:
                candidate = row('DutyPattern', name, value=pattern)
                candidate['rule_id'] = f'Candidate_{pattern}_{name}'
                start = model.NumConstrs
                candidate_report = s.apply_special_constraints(model, doctors, shifts, X, [candidate])
                model.update()
                if any(r['status'] != 'applied' for r in candidate_report):
                    raise ValueError(f'模式候选未应用: {candidate_report}')
                constraints = model.getConstrs()[start:]
                selected = model.addVar(vtype=gp.GRB.BINARY, name=f'Select_{pattern}_{name}')
                # 仅在该班次族选择此模式时启用其全部线性约束。
                for constraint in constraints:
                    model.addGenConstrIndicator(selected, 1, model.getRow(constraint),
                                                constraint.Sense, constraint.RHS)
                model.remove(constraints)
                model.update()
                selectors[pattern, name] = selected
                candidate_rows[pattern, name] = candidate
        for pattern in ('CDP', 'DDP'):
            model.addConstr(gp.quicksum(selectors[pattern, name] for name in pattern_names) == targets[pattern])
        for name in pattern_names:
            model.addConstr(selectors['CDP', name] + selectors['DDP', name] <= 1)
        model.optimize()
        if not model.SolCount:
            raise ValueError(f"模式联合选择未取得可行解: CDP={targets['CDP']}，DDP={targets['DDP']}，状态 {model.Status}；状态 3 表示不可行，超时不代表无解")
        for key, selected in selectors.items():
            value = int(selected.X > .5)
            selected.LB = value
            selected.UB = value
            if value:
                candidate = candidate_rows[key]
                candidate['rule_id'] = f"DutyPattern_{counter['DutyPattern'] + 1:03d}"
                accept(candidate)
                reports.append(dict(rule_id=candidate['rule_id'], status='applied', type='DutyPattern'))

        witness = {key for key, var in X.items() if var.X > .5}
        chosen = {sid: {d for d, task, i in witness if task == sid and i in mp_slots[sid]} for sid in monthly}
        loads = {name: {d: sum(d in chosen[sid] for sid in ids) for d in eligible[name]} for name, ids in families.items()}
        extra = []

        # 日期轮询并平衡医生使用次数，避免所有指定/避让集中在前几日。
        buckets = defaultdict(list)
        for sid in monthly:
            if mp_slots[sid]:
                buckets[shifts[sid]['begin_time'].date()].append(sid)
        days = sorted(buckets)
        count = max(targets['Mandatory'], targets['Avoided'])
        positions = list(dict.fromkeys(round(i * (len(days) - 1) / max(1, count - 1)) for i in range(count)))
        positions += [i for i in range(len(days)) if i not in positions]
        ordered_buckets = []
        for j, position in enumerate(positions):
            ids = sorted(buckets[days[position]])
            offset = j % len(ids)
            ordered_buckets.append(ids[offset:] + ids[:offset])
        buckets = ordered_buckets
        order = [ids[i] for i in range(max(map(len, buckets))) for ids in buckets if i < len(ids)]
        for kind in ('Mandatory', 'Avoided'):
            usage = Counter()
            for sid in order:
                if counter[kind] == targets[kind]:
                    break
                candidates = chosen[sid]
                if kind == 'Avoided':
                    candidates = {d for i in mp_slots[sid] for d in matches[sid, i]} - chosen[sid]
                if candidates:
                    d = min(candidates, key=lambda d: (usage[d], d))
                    r = row(kind, sid, doctor=d)
                    accept(r)
                    extra.append(r)
                    usage[d] += 1

        # 每个医生与班次族最多生成一条规则，阈值以参考解为依据。
        interval_candidates, workload_candidates = [], []
        for name, ids in sorted(families.items()):
            if len(ids) < 2:
                continue
            for d in eligible[name]:
                assigned = [sid for sid in ids if d in chosen[sid]]
                if len(assigned) >= 2:
                    gap = min((shifts[b]['begin_time'] - shifts[a]['end_time']).total_seconds() / 3600
                              for a, b in zip(assigned, assigned[1:]))
                    threshold = min(config['interval_hours'], math.floor(gap))
                    # 必须排除至少一对静态可选组合，避免生成无作用的间隔规则。
                    available = [sid for sid in ids if any(d in matches[sid, i] for i in mp_slots[sid])]
                    if threshold > 0 and any(0 <= (shifts[b]['begin_time'] - shifts[a]['end_time']).total_seconds() / 3600 < threshold
                                            for a, b in zip(available, available[1:])):
                        interval_candidates.append((name, d, threshold))
                limit = loads[name][d] + config['workload_slack']
                possible = sum(any(d in matches[sid, i] for i in mp_slots[sid]) for sid in ids)
                if 0 < loads[name][d] and limit < possible:
                    workload_candidates.append((name, d, limit))
        for kind, candidates in [('ShiftInterval', interval_candidates), ('WorkloadLimit', workload_candidates)]:
            for name, d, value in candidates[:targets[kind]]:
                r = row(kind, name, doctor=d, value=value)
                accept(r)
                extra.append(r)

        # 同一维度内比较互不重合的有效标签组，排除全零及自比较。
        for name in sorted(families):
            for dim in config['rank_dimensions']:
                tags = sorted({tag for d in eligible[name] for tag in doctors[d][dim]})
                for a in tags:
                    aa = set(s._resolve_doctors_in_dim(doctors, a, dim)) & set(eligible[name])
                    for b in tags:
                        bb = set(s._resolve_doctors_in_dim(doctors, b, dim)) & set(eligible[name])
                        if counter['RankBalance'] >= targets['RankBalance']:
                            break
                        if not aa or not bb or aa & bb:
                            continue
                        if min(loads[name][d] for d in aa) >= max(loads[name][d] for d in bb) and max(loads[name][d] for d in aa) > 0:
                            r = row('RankBalance', name, value=f'{dim}:{a} >= {dim}:{b}', measure='count')
                            accept(r)
                            extra.append(r)
        for kind in ('Mandatory', 'Avoided', 'ShiftInterval', 'WorkloadLimit', 'RankBalance'):
            if counter[kind] != targets[kind]:
                raise ValueError(f'{kind} 有效规则不足: 目标 {targets[kind]}，取得 {counter[kind]}')
        extra_report = s.apply_special_constraints(model, doctors, shifts, X, extra)
        if any(r['status'] != 'applied' for r in extra_report):
            raise ValueError(f'新增规则未应用: {extra_report}')
        model.optimize()
        if not model.SolCount:
            raise ValueError(f'全部规则未取得联合可行解，状态 {model.Status}；超时不代表无解')
        actual = dict(counter)
        actual.update({pattern: sum(r['rule_type'] == 'DutyPattern' and r['value_param'] == pattern for r in rules)
                       for pattern in ('CDP', 'DDP')})
        validation = dict(monthly_tasks=len(monthly), targets=targets, counts=dict(counter),
                          actual_ratios={kind: actual[kind] / len(monthly) for kind in ratios},
                          association_details=details, rule_reports=reports + extra_report,
                          solver_status=model.Status, max_violation=model.MaxVio,
                          reference_assignments=[list(key) for key, var in X.items() if var.X > .5])
        return pd.DataFrame(rules), validation
    finally:
        model.dispose()


def write_rules(shift_rows, physician_rows, output_dir, suffix, *, config):
    """所有规则通过联合及独立校验后才覆盖对应算例的正式 CSV。"""
    rules, report = generate_rules(shift_rows, physician_rows, config=config)
    report['independent_check'] = validate_rules(rules, shift_rows, physician_rows, report['reference_assignments'])
    directory = Path(output_dir)
    directory.mkdir(parents=True, exist_ok=True)
    rules.to_csv(directory / f'rules{suffix}.csv', index=False, encoding='utf-8-sig')
    return rules, report


if __name__ == '__main__':
    import argparse

    parser = argparse.ArgumentParser(description='从 example_data 的同批数据生成整周期月层规则')
    parser.add_argument('--cases', nargs='+', default=['N50', 'N100', 'N200', 'N500', 'N1000', 'N2000'])
    parser.add_argument('--time-limit', type=float, default=120)
    parser.add_argument('--seed', type=int, default=1)
    parser.add_argument('--threads', type=int, default=4)
    parser.add_argument('--interval-hours', type=float, default=24)
    parser.add_argument('--workload-slack', type=int, default=0)
    for kind, default in [('Mandatory', .02), ('Avoided', .02), ('ShiftInterval', .01),
                          ('WorkloadLimit', .01), ('RankBalance', .01), ('DutyPattern', .01)]:
        parser.add_argument(f'--{kind.lower()}-ratio', type=float, default=default)
    args = parser.parse_args()
    config = dict(
        ratios={kind: getattr(args, f'{kind.lower()}_ratio') for kind in
                ['Mandatory', 'Avoided', 'ShiftInterval', 'WorkloadLimit', 'RankBalance', 'DutyPattern']},
        association_pairs=(('COORD', 'COORD_A'), ('NC', 'NC_A')),
        time_limit=args.time_limit, seed=args.seed, threads=args.threads,
        interval_hours=args.interval_hours, workload_slack=args.workload_slack,
        rank_dimensions=('role', 'identity', 'title', 'position', 'department'),
        pattern_priority={'CDP': ['ACP_ON'], 'DDP': ['LS2', 'CON_HK_ON']},
    )
    directory = Path(__file__).resolve().parent / 'example_data'
    failures = []
    for case in args.cases:
        if case not in ['N50', 'N100', 'N200', 'N500', 'N1000', 'N2000']:
            parser.error(f'未知算例 {case}')
        print(f'生成 {case}', flush=True)
        try:
            rules, report = write_rules(pd.read_csv(directory / f'shift_{case}.csv'),
                                        pd.read_csv(directory / f'physician_{case}.csv'),
                                        directory, f'_{case}', config=config)
            print(f"{case}: 月班次={report['monthly_tasks']}，目标={report['targets']}，实际={report['counts']}，校验通过", flush=True)
            for detail in report['association_details']:
                if detail['missing_successor'] or detail['unmatched_successors']:
                    print(f"正常周期边界 {detail['target']}: 尾端无后继 {len(detail['missing_successor'])}，首端无前置 {len(detail['unmatched_successors'])}，仅约束有效配对", flush=True)
        except ValueError as error:
            failures.append(case)
            print(f'{case}: 未更新规则文件，{error}', flush=True)
    if failures:
        raise SystemExit(f'生成失败的算例: {failures}')
