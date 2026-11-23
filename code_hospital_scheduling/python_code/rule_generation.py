"""依据实验设定生成规则；参考可行解保证指定、避让不破坏联合可行性。"""
from collections import Counter, defaultdict
from pathlib import Path
import json
import math
import hashlib
import sys
import pandas as pd

COLUMNS = ['rule_id', 'rule_type', 'target_shift', 'target_tag_or_physician',
           'associate_shift', 'value_param', 'is_enforced', 'period', 'slot_role', 'rank_measure']


def validate_rules(rules, shift_rows, physician_rows, reference_assignments):
    """独立核对 CSV 对象及参考排班，拒绝未引用本批对象、空序列或违规解。"""
    sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'solver_code'))
    import solver_main as s
    doctors, shifts = s.parse_physicians(physician_rows), s.parse_shifts(shift_rows)
    selected = set(map(tuple, reference_assignments))
    by_slot = defaultdict(set)
    by_task = defaultdict(set)
    for doctor, task, slot in selected:
        by_slot[task, slot].add(doctor)
        by_task[task].add(doctor)
    issues = []
    if rules.rule_id.duplicated().any():
        issues.append('规则 ID 重复')
    for sid, shift in shifts.items():
        for i, (skill, num) in enumerate(shift['reqs']):
            ds = by_slot[sid, i]
            if len(ds) != num or any(not s.check_match(doctors[d], skill) for d in ds):
                issues.append(f'需求/技能不满足: {sid}/{i}')
    counts = Counter(rules.rule_type)
    required = {'Mandatory', 'Avoided', 'Association', 'ShiftInterval', 'WorkloadLimit', 'RankBalance', 'DutyPattern'}
    if set(counts) != required:
        issues.append('特殊规则类别不完整')
    for r in rules.fillna('').to_dict('records'):
        ids = s._resolve_rule_shift_ids(shifts, r)
        if not ids:
            issues.append(f"任务/周期不存在: {r['rule_id']}")
            continue
        kind = r['rule_type']
        def assigned(d, sid, slot=None):
            return d in (by_task[sid] if slot is None else by_slot[sid, slot])
        if kind in ['Mandatory', 'Avoided']:
            d = r['target_tag_or_physician']
            if d not in doctors or any(assigned(d, sid) != (kind == 'Mandatory') for sid in ids):
                issues.append(f"指定/避让不满足: {r['rule_id']}")
            elif any(not any(s.check_match(doctors[d], skill) and s.check_available(doctors[d], shifts[sid], False)
                             for skill, _ in shifts[sid]['reqs']) for sid in ids):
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
                           for sid in ids for skill, _ in shifts[sid]['reqs'])
            aa, bb = [d for d in aa if eligible(d)], [d for d in bb if eligible(d)]
            if dim_a != dim_b or not aa or not bb or any(sum(assigned(x, sid) for sid in ids) < sum(assigned(y, sid) for sid in ids) for x in aa for y in bb):
                issues.append(f"人数偏序不满足: {r['rule_id']}")
        elif kind == 'Association':
            successors = s._resolve_shift_ids(shifts, r['associate_shift'])
            for sid in ids:
                legal = sorted([aid for aid in successors if shifts[aid]['begin_time'] >= shifts[sid]['end_time']], key=lambda aid: shifts[aid]['begin_time'])
                if not legal:
                    continue  # 已单独登记的周期边界，不伪造后继。
                aid = legal[0]
                for i in range(len(shifts[sid]['reqs'])):
                    if {d for d in doctors if assigned(d, sid, i)} != {d for d in doctors if assigned(d, aid, i)}:
                        issues.append(f'衔接槽位人员不一致: {sid}/{aid}/{i}')
        elif kind == 'ShiftInterval':
            for d in doctors:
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


def generate_rules(shift_rows, physician_rows, *, time_limit=120):
    """显式传入同批数据，不读取旧规则。校验失败时抛出异常。"""
    import gurobipy as gp
    sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'solver_code'))
    import solver_main as s
    if shift_rows.id.duplicated().any() or physician_rows.id.duplicated().any():
        raise ValueError('同批数据存在重复 ID')
    doctors, shifts = s.parse_physicians(physician_rows), s.parse_shifts(shift_rows)
    matches = s.precompute_matches(doctors, shifts)
    rules, details, counter = [], [], Counter()

    def add(kind, target, doctor='', associate='', value='', period='', role='', measure=''):
        counter[kind] += 1
        row = dict(zip(COLUMNS, [f'{kind}_{counter[kind]:03d}', kind, target, doctor,
                                associate, value, 1, period, role, measure]))
        rules.append(row)
        return row

    def family(name):
        return sorted([sid for sid, v in shifts.items() if v['project_id'] == name],
                      key=lambda sid: (shifts[sid]['begin_time'], sid))

    def windows(name, fmt):
        result = {}
        for sid in family(name):
            result.setdefault(shifts[sid]['begin_time'].strftime(fmt), []).append(sid)
        return result

    add('ShiftInterval', 'NC', value='24')
    for before, after in [('COORD', 'COORD_A'), ('NC', 'NC_A')]:
        used, pairs, missing = set(), [], []
        for sid in family(before):
            legal = [aid for aid in family(after) if shifts[aid]['begin_time'] >= shifts[sid]['end_time']]
            if not legal:
                missing.append(sid)
                continue
            aid = legal[0]
            a, b = shifts[sid], shifts[aid]
            if aid in used or a['reqs'] != b['reqs'] or a['labels'] != b['labels']:
                raise ValueError(f'衔接非一一配对或槽位定义不一致: {sid}, {aid}')
            for i, (_, num) in enumerate(a['reqs']):
                if len(set(matches[sid, i]) & set(matches[aid, i])) < num:
                    raise ValueError(f'衔接共同候选不足: {sid}, {aid}')
            used.add(aid)
            pairs.append([sid, aid])
        if not pairs:
            raise ValueError(f'不存在有效衔接对: {before}, {after}')
        add('Association', before, associate=after)
        details.append(dict(type='Association', target=before, pairs=pairs,
                            missing_successor=missing, unmatched_successors=sorted(set(family(after)) - used)))
    upper_windows = [(week, ids) for week, ids in windows('LS2_W', '%G-W%V').items() if len(ids) >= 2]
    if upper_windows:
        for week, ids in upper_windows:
            add('WorkloadLimit', 'LS2_W', doctor='Third_line', value='1', period=week)
    else:
        eligible = {d for sid in family('ACP_ON') for i in range(len(shifts[sid]['reqs'])) for d in matches[sid, i]}
        if not eligible:
            raise ValueError('无可用的数量上限基线任务')
        doctor = 'Wangbojie' if 'Wangbojie' in eligible else sorted(eligible)[0]
        for month in windows('ACP_ON', '%Y-%m'):
            add('WorkloadLimit', 'ACP_ON', doctor=doctor, value='1', period=month)
    # LS1 小窗口不足以让所有 Team_Leader 逐人与 Deputy 比较，采用
    # 同维度且两侧均有候选的 S4_ON 基线，仍按全部角色的实际次数统计。
    for month in windows('S4_ON', '%Y-%m'):
        add('RankBalance', 'S4_ON', value='role:Third_line >= role:Fifth_line',
            period=month, measure='count')
    for pattern, names in [('CDP', ['ACP_ON']), ('DDP', ['LS2', 'CON_HK_ON'])]:
        valid = []
        for name in names:
            valid = [(name, month) for month, ids in windows(name, '%Y-%m').items() if len(ids) >= 2]
            if valid:
                break
        if not valid:
            raise ValueError(f'没有支持 {pattern} 的重复序列')
        for name, month in valid:
            add('DutyPattern', name, value=pattern, period=month, role='MP')
    for kind, sid, doctor in [('Mandatory', 'LS1_20260402', 'ChanShuFat'),
                              ('Avoided', 'LS2_20260401', 'Liangxiyun')]:
        if sid not in shifts or not any(doctor in matches[sid, i] for i in range(len(shifts[sid]['reqs']))):
            raise ValueError(f'基线种子与本批数据不匹配: {sid}, {doctor}')
        add(kind, sid, doctor=doctor)

    model = gp.Model('RulesFeasibility')
    model.Params.OutputFlag = 0
    model.Params.TimeLimit = time_limit
    model.Params.Seed = 1
    try:
        X = s.build_decision_variables(model, shifts, matches)
        s.build_standard_constraints(model, doctors, shifts, matches, X)
        model.update()
        report = s.apply_special_constraints(model, doctors, shifts, X, rules)
        if any(r['status'] != 'applied' for r in report):
            raise ValueError(f'规则未应用: {report}')
        model.setObjective(0)
        model.optimize()
        if not model.SolCount:
            if model.Status == gp.GRB.INFEASIBLE:
                model.computeIIS()
                print('规则冲突集:', [c.ConstrName for c in model.getConstrs() if c.IISConstr], flush=True)
            raise ValueError(f'未获联合可行参考解，求解状态 {model.Status}；超时不代表无解')
        witness = {key for key, v in X.items() if v.X > .5}
        monthly = [sid for sid, shift in shifts.items() if shift['type'] == 'M']
        k = max(1, math.floor(.02 * len(monthly) + .5))
        days = sorted({shifts[sid]['begin_time'].date() for sid in monthly})
        if k > 1:
            spread = sorted({round(i * (len(days) - 1) / (k - 1)) for i in range(k)})
            days = [days[i] for i in spread] + [day for i, day in enumerate(days) if i not in spread]
        buckets = []
        for j, day in enumerate(days):
            bucket = sorted([sid for sid in monthly if shifts[sid]['begin_time'].date() == day])
            offset = j % len(bucket)
            buckets.append(bucket[offset:] + bucket[:offset])
        order = [b[i] for i in range(max(map(len, buckets))) for b in buckets if i < len(b)]
        extra = []
        for kind in ['Mandatory', 'Avoided']:
            used = {r['target_shift'] for r in rules if r['rule_type'] == kind}
            doctor_usage = Counter(r['target_tag_or_physician'] for r in rules if r['rule_type'] == kind)
            for sid in order:
                if len(used) >= k:
                    break
                if sid in used:
                    continue
                chosen = {d for d, task, i in witness if task == sid}
                if kind == 'Mandatory':
                    candidates = sorted(chosen)
                else:
                    candidates = sorted({d for i in range(len(shifts[sid]['reqs'])) for d in matches[sid, i]} - chosen)
                    candidates = [d for d in candidates if all(len(matches[sid, i]) - (d in matches[sid, i]) >= num
                                  for i, (_, num) in enumerate(shifts[sid]['reqs']))]
                if candidates:
                    doctor = min(candidates, key=lambda d: (doctor_usage[d], d))
                    extra.append(add(kind, sid, doctor=doctor))
                    doctor_usage[doctor] += 1
                    used.add(sid)
            if len(used) != k:
                raise ValueError(f'{kind} 合格规则不足 {k}')
        extra_report = s.apply_special_constraints(model, doctors, shifts, X, extra)
        if any(r['status'] != 'applied' for r in extra_report):
            raise ValueError(f'新增规则未应用: {extra_report}')
        model.optimize()
        if not model.SolCount:
            raise ValueError('新增指定与避让后未取得联合可行解')
        validation = dict(tasks=len(shifts), monthly_tasks=len(monthly), doctors=len(doctors),
                          count_each=k, ratio_each=k / len(monthly), counts=dict(counter),
                          rule_reports=report + extra_report, association_details=details,
                          solver_status=model.Status, solution_count=model.SolCount,
                          max_violation=model.MaxVio, runtime=model.Runtime,
                          reference_assignments=[list(key) for key, v in X.items() if v.X > .5])
        return pd.DataFrame(rules, columns=COLUMNS), validation
    finally:
        model.dispose()


def write_rules(shift_rows, physician_rows, output_dir, suffix, *, time_limit=120):
    """全部校验成功后才覆盖 rules，并保存机器可读验证记录。"""
    rules, report = generate_rules(shift_rows, physician_rows, time_limit=time_limit)
    report['independent_check'] = validate_rules(rules, shift_rows, physician_rows, report['reference_assignments'])
    report['input_fingerprints'] = {name: hashlib.sha256(frame.to_csv(index=False).encode('utf-8')).hexdigest()
                                    for name, frame in [('shift', shift_rows), ('physician', physician_rows)]}
    directory = Path(output_dir)
    directory.mkdir(parents=True, exist_ok=True)
    rules.to_csv(directory / f'rules{suffix}.csv', index=False, encoding='utf-8-sig')
    (directory / f'rules_validation{suffix}.json').write_text(
        json.dumps(report, ensure_ascii=False, indent=2), encoding='utf-8')
    return rules, report
