"""检查排班结果的人员时间重叠及月层特殊约束。

主入口依次调用 time_window_check、special_constraints_check。
默认检查 solver_code/result 下的匹配结果，规则及基础数据来自 example_data。
返回码为 0 全部通过、1 发现违规、2 输入错误，所有错误直接输出到控制台。
"""

import argparse
import csv
import math
import sys
from collections import Counter, defaultdict
from dataclasses import dataclass
from datetime import datetime
from pathlib import Path


@dataclass(frozen=True)
class Assignment:
    """一条医生与班次需求的匹配记录，保留 CSV 行号便于定位。"""

    physician_id: str
    shift_id: str
    level: str
    role: str
    required_skill: str
    begin: datetime
    end: datetime
    line_number: int


def read_assignments(path, time_format, real_roles, required_columns, include_virtual=False):
    """读取并校验输入，按指定口径筛选时间占用记录。"""
    assignments = []
    skipped = 0
    with Path(path).open("r", encoding="utf-8-sig", newline="") as stream:
        reader = csv.DictReader(stream)
        missing = required_columns - set(reader.fieldnames or [])
        if missing:
            raise ValueError("缺少必要列：" + ", ".join(sorted(missing)))

        for row in reader:
            line_number = reader.line_num
            if None in row:
                raise ValueError(f"第 {line_number} 行列数超出表头，请检查 CSV 引号")
            values = {key: (row.get(key) or "").strip() for key in required_columns}
            if any(not value for value in values.values()):
                raise ValueError(f"第 {line_number} 行存在空的必要字段")
            if values["level"] not in {"M", "W", "D"} or values["role"] not in {"MP", "PP", "SP"}:
                raise ValueError(f"第 {line_number} 行存在未知层级或职责")
            try:
                begin = datetime.strptime(values["begin_time"], time_format)
                end = datetime.strptime(values["end_time"], time_format)
            except ValueError as error:
                raise ValueError(f"第 {line_number} 行时间格式错误，应为 YYYYMMDD_HHMMSS") from error
            if end <= begin:
                raise ValueError(f"第 {line_number} 行结束时间必须晚于开始时间")

            if not include_virtual and (values["level"], values["role"]) not in real_roles:
                skipped += 1
                continue
            assignments.append(Assignment(
                values["physician_id"], values["shift_id"], values["level"], values["role"],
                (row.get("required_skill") or "").strip(), begin, end, line_number,
            ))
    return assignments, skipped


def find_conflicts(assignments):
    """按人员扫描所有仍在执行的班次，枚举每一对正时长交集。"""
    by_physician = defaultdict(list)
    for assignment in assignments:
        by_physician[assignment.physician_id].append(assignment)

    for physician_id in sorted(by_physician):
        ordered = sorted(by_physician[physician_id], key=lambda item: (item.begin, item.end, item.line_number))
        active = []
        for current in ordered:
            # 半开区间 [begin, end)，首尾相接无冲突；保留所有嵌套和跨日交集。
            active = [previous for previous in active if previous.end > current.begin]
            for previous in active:
                yield previous, current, current.begin, min(previous.end, current.end)
            active.append(current)


def time_window_check(default_input, time_format, real_roles, required_columns, argv=None):
    """命令行入口，仅在控制台输出检查结果。"""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("input_file", nargs="?", type=Path, default=default_input,
                        help="schedule_match.csv 路径，默认由主入口传入求解结果路径")
    parser.add_argument("--include-virtual", action="store_true", help="包含虚班次，报告全部记录的时间重叠")
    args = parser.parse_args(argv)
    try:
        assignments, skipped = read_assignments(
            args.input_file, time_format, real_roles, required_columns, args.include_virtual
        )
    except (OSError, UnicodeError, csv.Error, ValueError) as error:
        print(f"输入错误：{error}", file=sys.stderr)
        return 2

    print(f"\n输入文件：{args.input_file.resolve()}")
    scope = "全部匹配记录" if args.include_virtual else "实班次 M/MP、W/PP、D/SP"
    print(f"检查范围：{scope}，检查 {len(assignments)} 条，跳过 {skipped} 条虚班次记录")
    conflict_count = 0
    physicians = set()
    for first, second, begin, end in find_conflicts(assignments):
        conflict_count += 1
        physicians.add(first.physician_id)
        print(f"\n冲突 {conflict_count}：人员 {first.physician_id}")
        for item in (first, second):
            print(f"  班次 {item.shift_id} [{item.level}/{item.role}] "
                  f"技能 {item.required_skill}，CSV 第 {item.line_number} 行，"
                  f"{item.begin.strftime(time_format)} 至 {item.end.strftime(time_format)}")
        print(f"  重叠时段：{begin.strftime(time_format)} 至 {end.strftime(time_format)}")

    if conflict_count:
        print(f"\n共发现 {len(physicians)} 名人员、{conflict_count} 对时间重叠记录。")
        return 1
    if not assignments:
        print("没有可检查的记录。")
    else:
        print("未发现人员时间窗重叠。")
    return 0


def special_constraints_check(result_file, rules_file, shift_file, physician_file,
                              time_format, real_roles, required_columns, tag_dimensions):
    """独立读取结果及同批输入，逐条校验特殊约束；返回 0 通过、1 违规、2 输入错误。"""
    errors = 0
    input_errors = 0

    def report(message, rule_id='输入', invalid=False):
        """立即打印定位信息，不将错误写入文件。"""
        nonlocal errors, input_errors
        errors += 1
        if invalid:
            input_errors += 1
        print(f'[特殊约束错误][{rule_id}] {message}')

    def read_table(path, columns):
        """按表头读取 CSV，拒绝列错位及缺少必要字段。"""
        with Path(path).open('r', encoding='utf-8-sig', newline='') as stream:
            reader = csv.DictReader(stream)
            missing = set(columns) - set(reader.fieldnames or [])
            if missing:
                raise ValueError(f'{path} 缺少列 {sorted(missing)}')
            rows = []
            for row in reader:
                if None in row or any(value is None for value in row.values()):
                    raise ValueError(f'{path} 第 {reader.line_num} 行列数错误')
                rows.append({key: value.strip() for key, value in row.items()})
            return rows

    def indexed(rows, label):
        """建立对象索引，禁止空 ID 或重复 ID。"""
        result = {}
        for row in rows:
            if not row['id'] or row['id'] in result:
                raise ValueError(f'{label} ID 为空或重复 {row["id"]}')
            result[row['id']] = row
        return result

    print(f'\n特殊约束检查：{Path(result_file).resolve()}\n规则文件：{Path(rules_file).resolve()}')
    try:
        assignments, _ = read_assignments(result_file, time_format, real_roles,
                                          required_columns | {'required_skill'}, include_virtual=True)
        rules = read_table(rules_file, {'rule_id', 'rule_type', 'target_shift',
                                        'target_tag_or_physician', 'associate_shift', 'value_param', 'is_enforced'})
        shifts = indexed(read_table(shift_file, {'id', 'type', 'project_id', 'begin_time',
                                                 'end_time', 'res_skill', 'res_num', 'res_label', 'workload'}), '班次')
        doctors = indexed(read_table(physician_file, {'id', 'free_intervals', *tag_dimensions}), '医生')
        for sid, shift in shifts.items():
            shift['begin'] = datetime.strptime(shift['begin_time'], time_format)
            shift['end'] = datetime.strptime(shift['end_time'], time_format)
            if shift['end'] <= shift['begin']:
                raise ValueError(f'班次 {sid} 时间窗无效')
            skills = [v.strip() for v in shift['res_skill'].rstrip(';').split(';')]
            roles = [v.strip() for v in shift['res_label'].rstrip(';').split(';')]
            nums = [int(v) for v in shift['res_num'].rstrip(';').split(';')]
            if not len(skills) == len(roles) == len(nums) or any(n <= 0 for n in nums):
                raise ValueError(f'班次 {sid} 槽位字段不一致')
            shift['slots'] = list(zip(skills, roles, nums))
            if len({(skill, role) for skill, role, _ in shift['slots']}) != len(skills):
                raise ValueError(f'班次 {sid} 存在同技能同职责的重复槽位，结果 CSV 无法区分')
            shift['workload'] = float(shift['workload'])
            if not math.isfinite(shift['workload']):
                raise ValueError(f'班次 {sid} 工作量无效')
        for doctor in doctors.values():
            for dim in tag_dimensions:
                doctor[dim] = [v.strip() for v in doctor[dim].split('/') if v.strip()]
            intervals = []
            for text in doctor['free_intervals'].split('/'):
                if text:
                    begin, end = text.split('-')
                    intervals.append((datetime.strptime(begin, time_format), datetime.strptime(end, time_format)))
            doctor['intervals'] = intervals
    except (OSError, UnicodeError, csv.Error, ValueError) as error:
        report(str(error), invalid=True)
        return 2

    # 结果必须能映射到输入槽位；用完整班次表识别未排班实例，避免遗漏被误判为通过。
    by_slot = defaultdict(set)
    seen = set()
    for assignment in assignments:
        sid, d = assignment.shift_id, assignment.physician_id
        if sid not in shifts or d not in doctors:
            report(f'结果第 {assignment.line_number} 行未知对象 {sid}/{d}', invalid=True)
            continue
        shift = shifts[sid]
        slots = [i for i, (skill, role, _) in enumerate(shift['slots'])
                 if skill == assignment.required_skill and role == assignment.role]
        if len(slots) != 1 or assignment.level != shift['type'] or (assignment.begin, assignment.end) != (
                shift['begin'], shift['end']):
            report(f'结果第 {assignment.line_number} 行与班次表不一致 {sid}/{d}', invalid=True)
            continue
        key = (sid, d)
        if key in seen:
            report(f'结果第 {assignment.line_number} 行同一班次重复指派医生 {sid}/{d}', invalid=True)
        seen.add(key)
        by_slot[sid, slots[0]].add(d)
    for sid, shift in shifts.items():
        if shift['type'] == 'M':
            for i, (_, role, required) in enumerate(shift['slots']):
                if len(by_slot[sid, i]) != required:
                    report(f'月班次 {sid} 槽位 {i}/{role} 应有 {required} 人，实际 {len(by_slot[sid, i])} 人')

    def resolve(target, rule):
        """按原始班次族解析月层实例，空 period 表示整个输入排程周期。"""
        ids = [target] if target in shifts else [sid for sid, v in shifts.items() if v['project_id'] == target]
        ids = [sid for sid in ids if shifts[sid]['type'] == 'M']
        period = rule.get('period', '')
        if period:
            ids = [sid for sid in ids if
                   period in (shifts[sid]['begin'].strftime('%Y-%m'), shifts[sid]['begin'].strftime('%G-W%V'))]
        return sorted(ids, key=lambda sid: (shifts[sid]['begin'], sid))

    def normalize(text):
        """保持标签比较与求解器的大小写、空格及连字符处理一致。"""
        return text.replace('-', '_').replace(' ', '_').lower()

    def group(target):
        """解析医生 ID、带维度标签或无维度标签。"""
        if target in doctors:
            return {target}
        if ':' in target:
            dim, tag = target.split(':', 1)
            if dim not in tag_dimensions:
                raise ValueError(f'未知标签维度 {dim}')
            return {d for d, doc in doctors.items() if any(normalize(v) == normalize(tag) for v in doc[dim])}
        return {d for d, doc in doctors.items() if any(target in doc[dim] for dim in tag_dimensions)}

    def slots_for(sid, rule):
        """选择规则对应职责，空职责表示包含全部槽位。"""
        return [i for i, (_, role, _) in enumerate(shifts[sid]['slots'])
                if not rule.get('slot_role') or role == rule['slot_role']]

    def assigned(d, sid, rule):
        """返回对应职责的实际分配次数，不把同层其他职责计入。"""
        return sum(d in by_slot[sid, i] for i in slots_for(sid, rule))

    candidates_cache = {}

    def candidates(sid, i):
        """重建静态候选集，完整可用优先、空池退回时间交集，与求解器一致。"""
        if (sid, i) not in candidates_cache:
            shift = shifts[sid]
            skill, role, _ = shift['slots'][i]
            qualified = set(doctors)
            for part in skill.split('/'):
                if ':' in part:
                    dim, tag = part.split(':', 1)
                    qualified &= {d for d, doc in doctors.items() if tag in doc.get(dim, [])}
            complete = {d for d in qualified if
                        any(a <= shift['begin'] and shift['end'] <= b for a, b in doctors[d]['intervals'])}
            partial = {d for d in qualified if
                       any(max(a, shift['begin']) < min(b, shift['end']) for a, b in doctors[d]['intervals'])}
            candidates_cache[sid, i] = complete if (shift['type'], role) in real_roles and complete else partial
        return candidates_cache[sid, i]

    enabled = 0
    rule_ids = set()
    for rule in rules:
        rid = rule['rule_id']
        try:
            flag = int(rule['is_enforced'])
            if flag not in (0, 1):
                raise ValueError('is_enforced 必须是 0 或 1')
            if not flag:
                continue
            enabled += 1
            before = errors
            if not rid or rid in rule_ids:
                raise ValueError('规则 ID 为空或重复')
            rule_ids.add(rid)
            if rule.get('target_layer', '') not in ('', 'M'):
                raise ValueError('特殊约束必须面向月班次')
            if rule.get('slot_role', '') not in ('', 'MP', 'PP', 'SP'):
                raise ValueError('未知槽位职责')
            kind = rule['rule_type']
            ids = resolve(rule['target_shift'], rule)
            if not ids and kind != 'Association':
                raise ValueError(f"未找到目标月班次 {rule['target_shift']}")
            if ids and not any(slots_for(sid, rule) for sid in ids):
                raise ValueError('目标班次没有对应职责槽位')
            if kind in ('Mandatory', 'Avoided', 'WorkloadLimit', 'ShiftInterval'):
                ds = group(rule['target_tag_or_physician'])
                if kind == 'ShiftInterval' and not rule['target_tag_or_physician']:
                    ds = set(doctors)
                if not ds:
                    raise ValueError(f"未找到医生或标签 {rule['target_tag_or_physician']}")
            if kind in ('Mandatory', 'Avoided'):
                for d in sorted(ds):
                    for sid in ids:
                        count = assigned(d, sid, rule)
                        if (kind == 'Mandatory' and count == 0) or (kind == 'Avoided' and count > 0):
                            report(f'{kind} 医生 {d}，班次 {sid}，实际分配 {count} 次', rid)
            elif kind == 'WorkloadLimit':
                limit = int(rule['value_param'])
                if limit < 0:
                    raise ValueError('次数上限不能为负')
                for d in sorted(ds):
                    count = sum(assigned(d, sid, rule) for sid in ids)
                    if count > limit:
                        report(f'医生 {d}，班次族 {rule["target_shift"]}，实际 {count} 次 > 上限 {limit}', rid)
            elif kind == 'ShiftInterval':
                minimum = float(rule['value_param'])
                if not math.isfinite(minimum) or minimum <= 0:
                    raise ValueError('间隔必须为有限正数')
                for d in sorted(ds):
                    tasks = [sid for sid in ids if assigned(d, sid, rule)]
                    for j, a in enumerate(tasks):
                        for b in tasks[j + 1:]:
                            gap = (shifts[b]['begin'] - shifts[a]['end']).total_seconds() / 3600
                            if gap < minimum:
                                report(f'医生 {d}，{a} → {b}，间隔 {gap:g} 小时 < {minimum:g} 小时', rid)
            elif kind == 'Association':
                successors = resolve(rule['associate_shift'], rule)
                used, tail = set(), []
                for sid in ids:
                    legal = [aid for aid in successors if shifts[aid]['begin'] >= shifts[sid]['end']]
                    if not legal:
                        tail.append(sid)
                        continue
                    aid = legal[0]
                    if aid in used or shifts[sid]['slots'] != shifts[aid]['slots']:
                        raise ValueError(f'衔接非一一配对或槽位不一致 {sid}/{aid}')
                    used.add(aid)
                    for i in slots_for(sid, rule):
                        if by_slot[sid, i] != by_slot[aid, i]:
                            report(
                                f'衔接 {sid} → {aid}，槽位 {i}，前置人员 {sorted(by_slot[sid, i])}，后继人员 {sorted(by_slot[aid, i])}',
                                rid)
                head = sorted(set(successors) - used)
                if tail or head or not ids:
                    print(f'[边界跳过][{rid}] 尾端无后继 {tail}，首端无前置 {head}；规则保留')
            elif kind == 'RankBalance':
                expression = rule['value_param']
                op = '>=' if '>=' in expression else '>'
                left, right = [part.strip() for part in expression.split(op)]
                if ':' not in left or ':' not in right or left.split(':')[0] != right.split(':')[0]:
                    raise ValueError('偏序必须比较同一维度的两个标签')
                active = set().union(*(candidates(sid, i) for sid in ids for i in slots_for(sid, rule)))
                aa, bb = group(left) & active, group(right) & active
                if not aa or not bb:
                    raise ValueError('偏序两侧必须均有合格医生，包含实际零次人员')
                measure = rule.get('rank_measure', '')
                if measure not in ('', 'count', 'workload'):
                    raise ValueError('未知偏序统计口径')
                loads = {d: sum(
                    assigned(d, sid, rule) * (1 if measure == 'count' else shifts[sid]['workload']) for sid in ids) for
                         d in aa | bb}
                for a in sorted(aa):
                    for b in sorted(bb):
                        if loads[a] < loads[b] or (op == '>' and loads[a] == loads[b]):
                            report(f'偏序 {left} {op} {right}，{a}={loads[a]:g}，{b}={loads[b]:g}', rid)
            elif kind == 'DutyPattern':
                pattern = rule['value_param'].upper()
                if pattern not in ('CDP', 'DDP') or len(ids) < 2:
                    raise ValueError('未知值班模式或重复班次数不足两个')
                indexes = slots_for(ids[0], rule)
                for sid in ids:
                    if slots_for(sid, rule) != indexes or any(
                            shifts[sid]['slots'][i] != shifts[ids[0]]['slots'][i] for i in indexes):
                        raise ValueError('同一值班序列的槽位定义不一致')
                for i in indexes:
                    if shifts[ids[0]]['slots'][i][2] != 1:
                        raise ValueError('当前 CDP/DDP 模型仅支持单人槽位')
                    pool = set().union(*(candidates(sid, i) for sid in ids))
                    positions = min(len(pool), len(ids))
                    sequence = [tuple(sorted(by_slot[sid, i])) for sid in ids]
                    if not positions or any(
                            len(ds) != 1 or not set(ds) <= candidates(sid, i) for sid, ds in zip(ids, sequence)):
                        report(f'{pattern} 槽位 {i} 存在空缺、超员或无资格人员，序列 {sequence}', rid)
                        continue
                    low, extra = divmod(len(ids), positions)
                    sizes = [low + 1] * extra + [low] * (positions - extra)
                    if len(set(sequence)) != positions:
                        report(f'{pattern} 槽位 {i} 应使用 {positions} 人，实际 {len(set(sequence))} 人', rid)
                    if pattern == 'CDP':
                        blocks = []
                        for ds in sequence:
                            if blocks and blocks[-1][0] == ds:
                                blocks[-1][1] += 1
                            else:
                                blocks.append([ds, 1])
                        if len({ds for ds, _ in blocks}) != len(blocks) or [size for _, size in blocks] != sizes:
                            report(f'CDP 槽位 {i} 连续块或均衡次数不满足，预期块长 {sizes}，实际 {blocks}', rid)
                    elif any(ds != sequence[j % positions] for j, ds in enumerate(sequence)):
                        report(f'DDP 槽位 {i} 未按固定顺序轮转，班次 {ids}，人员 {sequence}', rid)
            else:
                raise ValueError(f'未知规则类别 {kind}')
            if errors == before:
                print(f'[通过][{rid}] {kind} {rule["target_shift"]}')
        except (ValueError, KeyError, IndexError) as error:
            report(str(error), rid, invalid=True)
    print(f'特殊约束检查完成：启用 {enabled} 条规则，发现 {errors} 个错误。')
    if input_errors:
        return 2
    if errors:
        return 1
    return 0


if __name__ == '__main__':
    example_size = ["100"]
    mode = 0
    time_format = '%Y%m%d_%H%M%S'
    real_roles = {('M', 'MP'), ('W', 'PP'), ('D', 'SP')}
    required_columns = {'physician_id', 'shift_id', 'level', 'role', 'begin_time', 'end_time'}
    tag_dimensions = ('identity', 'role', 'title', 'position', 'department')

    exit_code = 0
    for i in example_size:
        if mode == 1:
            # 求解器结果
            result_file = f"C:/AA_academia/A_hk_hospital/code_hospital_scheduling/solver_code/result/N{i}_schedule_match.csv"
        else:
            # 算法结果
            result_file = f"C:/AA_academia/A_hk_hospital/code_hospital_scheduling/cpp_code/output/N{i}_schedule_match.csv"
        rules_file = f"./example_data/rules_N{i}.csv"
        shift_file = f"./example_data/shift_N{i}.csv"
        physician_file = f"./example_data/physician_N{i}.csv"
        time_args = [str(result_file)]
        time_status = time_window_check(result_file, time_format, real_roles, required_columns, argv=time_args)
        special_status = special_constraints_check(result_file, rules_file, shift_file, physician_file,
                                                   time_format, real_roles, required_columns, tag_dimensions)
        exit_code = max(exit_code, time_status, special_status)
    sys.exit(exit_code)
