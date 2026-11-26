import pandas as pd
from datetime import datetime, timedelta


def validate_shift_data(df):
    """
    校验 shift 数据的层级一致性：
    1. 下层任务的 res_skill/res_num 必须被上层任务的声明覆盖且数量一致
    2. 下层任务的 cycle_day 必须是上层任务 cycle_day 的子集
    3. 下层任务的时间段必须落在上层任务的时间段内
    返回 (errors, warnings)。
    """
    errors = []
    warnings = []

    # 允许末尾分号，但技能、人数和职责必须逐项对应。
    for _, row in df.iterrows():
        fields = {}
        for field in ("res_skill", "res_num", "res_label"):
            value = row.get(field)
            items = [] if pd.isna(value) else str(value).replace("；", ";").strip().rstrip(";").split(";")
            fields[field] = items
        if len({len(items) for items in fields.values()}) != 1 or any(
            not str(item).strip() for items in fields.values() for item in items
        ) or not fields["res_skill"]:
            errors.append(f"[{row.get('type')} {row['id']}] 技能、人数、角色标签项数不一致或存在空项")

    # 按层级分桶，id 在同层内应唯一
    m_rows, w_rows, d_rows = {}, {}, {}
    for _, row in df.iterrows():
        t = row.get("type")
        rid = str(row["id"])
        if t == "M":
            target = m_rows
        elif t == "W":
            target = w_rows
        elif t == "D":
            target = d_rows
        else:
            continue
        if rid in target:
            errors.append(f"[{t} {rid}] 同层 id 重复")
        target[rid] = row

    # --- 工具：将任务转换为 {skill: num}，同技能累加 ---
    def skill_dict(row):
        skills = str(row.get("res_skill", "")).split(";")
        nums = str(row.get("res_num", "")).split(";")
        result = {}
        for s, n in zip(skills, nums):
            s = s.strip()
            if s == "":
                continue
            try:
                result[s] = result.get(s, 0) + int(n)
            except ValueError:
                errors.append(f"[{row.get('type')} {row['id']}] res_num '{n}' 非整数")
        return result

    # --- 检查 1：res_skill/res_num 层级一致性 ---
    def aggregate_children(children, upper_field):
        agg = {}
        for rid, row in children.items():
            upper = row.get(upper_field)
            if pd.isna(upper) or str(upper).strip() == "":
                continue
            upper = str(upper).strip()
            agg.setdefault(upper, {})
            for s, n in skill_dict(row).items():
                agg[upper][s] = agg[upper].get(s, 0) + n
        return agg

    def compare_layers(upper_rows, lower_agg, up_name, low_name):
        for uid, agg in lower_agg.items():
            if uid not in upper_rows:
                errors.append(
                    f"[{up_name} {uid}] 被下层 {low_name} 引用但不存在"
                )
                continue
            up_skill = skill_dict(upper_rows[uid])
            for s, lt in agg.items():
                if s not in up_skill:
                    errors.append(
                        f"[{up_name} {uid}] 技能 '{s}' 下层 {low_name} 需要 {lt} 人，"
                        f"上层未声明"
                    )
                elif up_skill[s] != lt:
                    errors.append(
                        f"[{up_name} {uid}] 技能 '{s}' 下层 {low_name} 汇总 {lt} 人，"
                        f"上层声明 {up_skill[s]} 人"
                    )
            for s, n in up_skill.items():
                if s not in agg:
                    warnings.append(
                        f"[{up_name} {uid}] 技能 '{s}' 数量 {n} 仅上层声明，"
                        f"下层无对应（视为 {up_name} 自身需求）"
                    )

    compare_layers(w_rows, aggregate_children(d_rows, "upper_shift"), "W", "D")
    compare_layers(m_rows, aggregate_children(w_rows, "upper_shift"), "M", "W")

    # --- 检查 2：cycle_day 子集关系 ---
    def parse_cd(s):
        if pd.isna(s) or str(s).strip() == "":
            return None
        try:
            return set(int(x) for x in str(s).split(";") if x.strip())
        except ValueError:
            return None

    for wid, w_row in w_rows.items():
        w_cd = parse_cd(w_row.get("cycle_day"))
        if w_cd is None:
            warnings.append(f"[W {wid}] cycle_day 为空或非法")
            continue
        mid = w_row.get("upper_shift")
        if pd.isna(mid) or str(mid).strip() == "":
            errors.append(f"[W {wid}] upper_shift 为空")
            continue
        mid = str(mid).strip()
        if mid not in m_rows:
            errors.append(f"[W {wid}] 上层 M '{mid}' 不存在")
            continue
        m_cd = parse_cd(m_rows[mid].get("cycle_day"))
        if m_cd is None:
            warnings.append(f"[M {mid}] cycle_day 为空或非法，跳过 W {wid} 的子集检查")
            continue
        if not w_cd.issubset(m_cd):
            errors.append(
                f"[W {wid}] cycle_day {sorted(w_cd)} 不是上层 M {mid} "
                f"cycle_day {sorted(m_cd)} 的子集，多出 {sorted(w_cd - m_cd)}"
            )

    # --- 检查 3：时间段包含关系 ---
    def tsec(s):
        s = str(s).strip()
        if s.startswith("_"):
            s = s[1:]
        if len(s) < 6:
            return None
        try:
            return int(s[0:2]) * 3600 + int(s[2:4]) * 60 + int(s[4:6])
        except ValueError:
            return None

    def covered(lb, le, ub, ue):
        b1, e1 = tsec(lb), tsec(le)
        b2, e2 = tsec(ub), tsec(ue)
        if None in (b1, e1, b2, e2):
            return True
        if e1 < b1:
            e1 += 86400
        if e2 < b2:
            e2 += 86400
        return b2 <= b1 and e1 <= e2

    for wid, w_row in w_rows.items():
        mid = w_row.get("upper_shift")
        if pd.isna(mid) or str(mid).strip() == "":
            continue
        mid = str(mid).strip()
        if mid not in m_rows:
            continue
        if not covered(
            w_row.get("begin_time"), w_row.get("end_time"),
            m_rows[mid].get("begin_time"), m_rows[mid].get("end_time")
        ):
            errors.append(
                f"[W {wid}] 时间段 {w_row.get('begin_time')}-{w_row.get('end_time')} "
                f"超出上层 M {mid} 的 "
                f"{m_rows[mid].get('begin_time')}-{m_rows[mid].get('end_time')}"
            )

    for did, d_row in d_rows.items():
        wid = d_row.get("upper_shift")
        if pd.isna(wid) or str(wid).strip() == "":
            errors.append(f"[D {did}] upper_shift 为空")
            continue
        wid = str(wid).strip()
        if wid not in w_rows:
            errors.append(f"[D {did}] 上层 W '{wid}' 不存在")
            continue
        if not covered(
            d_row.get("begin_time"), d_row.get("end_time"),
            w_rows[wid].get("begin_time"), w_rows[wid].get("end_time")
        ):
            errors.append(
                f"[D {did}] 时间段 {d_row.get('begin_time')}-{d_row.get('end_time')} "
                f"超出上层 W {wid} 的 "
                f"{w_rows[wid].get('begin_time')}-{w_rows[wid].get('end_time')}"
            )

    return errors, warnings


def format_shift_columns(df: pd.DataFrame) -> pd.DataFrame:
    """将人数和角色列输出为带尾部分号的字符串，兼容原有无尾分号格式。"""
    result = df.copy()
    for column in ("res_num", "res_label"):
        values = []
        for index, value in result[column].items():
            if pd.isna(value):
                raise ValueError(f"行 {index} 的 {column} 为空")
            items = str(value).replace("；", ";").strip().rstrip(";").split(";")
            items = [item.strip() for item in items]
            if not all(items):
                raise ValueError(f"行 {index} 的 {column} 存在空项")
            if column == "res_num":
                numbers = [float(item) for item in items]
                if any(not number.is_integer() or number <= 0 for number in numbers):
                    raise ValueError(f"行 {index} 的 res_num 必须是正整数")
                items = [str(int(number)) for number in numbers]
            values.append(";".join(items) + ";")
        result[column] = pd.Series(values, index=result.index, dtype=object)
    return result


def align_supplementary_tasks(retained, expanded=None, *, enabled=True,
                              synchronize_requirements=True):
    """展开后配对普通任务及其 _A 补任务，删除孤立补任务并同步三列需求。

    返回处理后的副本和 {补任务实例 ID: 原任务实例 ID}。配对以完整展开数据
    为依据，使用同层、同任务族、结束后最近的补任务，允许跨日且禁止重复配对。
    不为周期外任务补造原任务。关闭时原样返回副本，调用方输入不会被修改。
    """
    result = retained.copy(deep=True)
    if not enabled or result.empty:
        return result, {}
    reference = expanded if expanded is not None else retained
    if reference.id.duplicated().any() or result.id.duplicated().any():
        raise ValueError('补任务配对要求任务实例 ID 全局唯一')
    if not set(result.id).issubset(set(reference.id)):
        raise ValueError('待处理任务不属于完整展开数据')

    # 先在完整时间序列上确定配对，截断后不能把补任务改配给其他日期的原任务。
    pairs = {}
    records = reference.to_dict('records')
    supplemental = [row for row in records if str(row['project_id']).endswith('_A')]
    families = {(row['type'], row['project_id']) for row in supplemental}
    for level, family in sorted(families):
        originals = sorted((r for r in records if r['type'] == level and r['project_id'] == family[:-2]),
                           key=lambda r: (r['begin_time'], r['id']))
        additions = sorted((r for r in supplemental if r['type'] == level and r['project_id'] == family),
                           key=lambda r: (r['begin_time'], r['id']))
        for original in originals:
            candidates = [r for r in additions if r['begin_time'] >= original['end_time']]
            if not candidates:
                continue  # 周期末没有后继时保留原任务，不伪造周期外补任务。
            successor = candidates[0]['id']
            if successor in pairs:
                raise ValueError(f'补任务被重复配对 {successor}')
            pairs[successor] = original['id']

    # 删除未配对或原任务已被样本截断的补任务，保留普通任务自身。
    present = set(result.id)
    active = {aid: oid for aid, oid in pairs.items() if aid in present and oid in present}
    removed = set(result.loc[result.project_id.astype(str).str.endswith('_A'), 'id']) - set(active)
    for field in ('monthly_project_id', 'weekly_project_id'):
        if field in result and result.loc[~result.id.isin(removed), field].isin(removed).any():
            raise ValueError('孤立补任务被下层任务引用，不能直接删除')
    # 补任务只附属于原任务，不允许自行拥有下层结构。
    for field in ('monthly_project_id', 'weekly_project_id'):
        if field in result:
            levels = ['W', 'D'] if field == 'monthly_project_id' else ['D']
            children = result.loc[result.type.isin(levels) & result[field].isin(active)]
            if not children.empty:
                raise ValueError(f"补任务不应包含下层任务 {children.id.tolist()}")
    result = result.loc[~result.id.isin(removed)].copy()

    # 需求由原任务决定，补任务保留自身 ID、时段、负荷及层级引用。
    if synchronize_requirements:
        indices = dict(zip(result.id, result.index))
        fields = ['res_skill', 'res_num', 'res_label']
        for aid, oid in active.items():
            result.loc[indices[aid], fields] = result.loc[indices[oid], fields].to_numpy()
    return result.reset_index(drop=True), active


def rebuild_retained_requirements(retained, expanded, *, enabled=True, association_pairs=(),
                                  process_supplements=True):
    """按保留的直接子任务自底向上回算虚需求，返回新数据与逐任务核对表。

    关闭时不修改任何单元格。普通实体职责保留，_A 需求跟随原任务同步裁剪。
    expanded 是同一日期范围内未经样本截断的展开结果，用于识别结构保留量。
    """
    from collections import Counter, defaultdict

    result = retained.copy(deep=True)
    if not enabled:
        return result, pd.DataFrame()
    if result.id.duplicated().any() or expanded.id.duplicated().any():
        raise ValueError("需求回算要求任务实例 ID 全局唯一")
    full = expanded.set_index("id", drop=False)
    if not set(result.id).issubset(set(full.index)):
        raise ValueError("保留任务不属于原始展开数据")
    # 原任务不再因衔接而免于裁剪，补任务稍后继承其裁剪后的需求。
    links = {}
    if process_supplements:
        result, links = align_supplementary_tasks(
            result, expanded, synchronize_requirements=False,
        )
    protected = set()
    if not process_supplements:
        protected = {name for pair in association_pairs for name in pair}
    primary = {"M": "MP", "W": "PP", "D": "SP"}

    def slots(row):
        # 同步解析三列，禁止 zip 静默截断或零人数槽位。
        fields = []
        for name in ("res_skill", "res_num", "res_label"):
            value = row[name]
            items = str(value).replace("；", ";").strip().rstrip(";").split(";")
            fields.append([item.strip() for item in items])
        if len({len(items) for items in fields}) != 1 or any(not v for items in fields for v in items):
            raise ValueError(f"{row['id']} 的技能、人数、角色项数不一致或含空项")
        answer = []
        for skill, num, role in zip(*fields):
            number = float(num)
            if not number.is_integer() or number <= 0 or role not in {"MP", "PP", "SP"}:
                raise ValueError(f"{row['id']} 的人数或角色非法")
            answer.append((skill, int(number), role))
        return answer

    def key(skill):
        return tuple(sorted(part.strip() for part in skill.split("/")))

    def is_protected(row):
        return str(row['project_id']).endswith('_A') or (row['type'] == 'M' and row['project_id'] in protected)

    # 使用实例父 ID 建树并检查闭包、层级和时段，禁止按任务族误配不同日期。
    by_id = {row['id']: row for row in result.to_dict('records')}
    children = defaultdict(list)
    for sid, row in by_id.items():
        slots(row)
        if row['type'] not in primary:
            raise ValueError(f"{sid} 的任务层级非法")
        if row['type'] == 'M':
            continue
        field = 'monthly_project_id' if row['type'] == 'W' else 'weekly_project_id'
        parent_id = row[field]
        parent = by_id.get(parent_id)
        expected = 'M' if row['type'] == 'W' else 'W'
        if parent is None or parent['type'] != expected:
            raise ValueError(f"{sid} 缺少合法父任务 {parent_id}")
        if not parent['begin_time'] <= row['begin_time'] < row['end_time'] <= parent['end_time']:
            raise ValueError(f"{sid} 的时间段未嵌套于父任务 {parent_id}")
        if row['type'] == 'D' and row['monthly_project_id'] != parent['monthly_project_id']:
            raise ValueError(f"{sid} 的月层祖先不一致")
        children[parent_id].append(sid)

    # 子任务的总需求已经包含其下层需求，只汇总直接子任务，避免重复计算。
    rebuilt = {sid: slots(row) for sid, row in by_id.items()}
    for level in ('W', 'M'):
        for sid, row in by_id.items():
            if row['type'] != level:
                continue
            needs = Counter()
            for child in children[sid]:
                for skill, num, role in rebuilt[child]:
                    needs[key(skill)] += num
            virtual = Counter()
            for skill, num, role in slots(row):
                if role != primary[level]:
                    virtual[key(skill)] += num
            missing = {skill: n for skill, n in needs.items() if n > virtual[skill]}
            if missing:
                raise ValueError(f"{sid} 原虚需求不足以覆盖保留的子任务 {missing}")
            if is_protected(row):
                continue
            updated = []
            remaining = needs.copy()
            for skill, num, role in slots(row):
                if role == primary[level]:
                    updated.append((skill, num, role))
                else:
                    count = min(num, remaining[key(skill)])
                    if count:
                        updated.append((skill, count, role))
                        remaining[key(skill)] -= count
            if not updated:
                raise ValueError(f"{sid} 回算后没有实体职责，禁止写出空任务")
            rebuilt[sid] = updated

    # 原任务回算完成后，补任务才继承需求，禁止用补任务反向保护原任务。
    if process_supplements:
        for aid, oid in links.items():
            rebuilt[aid] = list(rebuilt[oid])
    else:
        # 显式关闭补任务处理时保留旧版校验逻辑，便于回退对照。
        for before, after in association_pairs:
            used = set()
            left = sorted((r for r in by_id.values() if r['project_id'] == before), key=lambda r: (r['begin_time'], r['id']))
            right = sorted((r for r in by_id.values() if r['project_id'] == after), key=lambda r: (r['begin_time'], r['id']))
            for row in left:
                legal = [r for r in right if r['begin_time'] >= row['end_time']]
                if not legal:
                    continue
                successor = legal[0]['id']
                if successor in used or rebuilt[row['id']] != rebuilt[successor]:
                    raise ValueError(f"衔接槽位定义不一致 {row['id']}/{successor}")
                used.add(successor)

    # 核对表同时记录结构完整程度及三列的前后值，不改变任务行数和其他字段。
    audit = []
    for index, row in result.iterrows():
        sid = row['id']
        old = slots(row)
        new = rebuilt[sid]
        record = {'id': sid, 'type': row['type'], 'protected': is_protected(row), 'changed': old != new,
                  'old_total': sum(n for _, n, _ in old), 'new_total': sum(n for _, n, _ in new),
                  'supplement_of': links.get(sid, '')}
        for field, position in (('res_skill', 0), ('res_num', 1), ('res_label', 2)):
            value = ';'.join(str(slot[position]) for slot in new)
            if field in ('res_num', 'res_label'):
                value += ';'
            record['old_' + field] = row[field]
            record['new_' + field] = value
            result.at[index, field] = value
        if row['type'] == 'M':
            expected_ids, kept_ids = set(), set()
            for level, field in (('W', 'monthly_project_id'), ('D', 'monthly_project_id')):
                expected = set(expanded.loc[(expanded.type == level) & (expanded[field] == sid), 'id'])
                kept = set(retained.loc[(retained.type == level) & (retained[field] == sid), 'id'])
                record['full_' + level] = len(expected)
                record['retained_' + level] = len(kept)
                expected_ids.update(expected)
                kept_ids.update(kept)
            if not expected_ids:
                record['structure'] = 'no_descendants_in_full_expansion'
            elif kept_ids == expected_ids:
                record['structure'] = 'complete'
            elif not kept_ids:
                record['structure'] = 'removed_all'
            else:
                record['structure'] = 'partial'
            record['retained_fraction'] = len(kept_ids) / len(expected_ids) if expected_ids else None
        audit.append(record)
    return format_shift_columns(result), pd.DataFrame(audit)


def shift_decomposition(file_path: str, start_date: str, end_date: str, *,
                        process_supplements=True) -> pd.DataFrame:
    # 读取原始数据
    df = pd.read_excel(file_path)

    # 不同层级可以使用同一班次类别名，展开后的实例 ID 必须全局唯一。
    levels_by_id = df.groupby("id")["type"].nunique()
    shared_ids = set(levels_by_id[levels_by_id > 1].index.astype(str))

    def instance_id(template_id, level, date):
        template_id = str(template_id)
        prefix = f"{template_id}__{level}" if template_id in shared_ids and level != "M" else template_id
        return f"{prefix}_{date.strftime('%Y%m%d')}"

    # 【简化】：输入固定为 _HHMMSS 格式，直接切片跳过下划线并插入冒号
    for col in ['begin_time', 'end_time']:
        df[col] = df[col].astype(str).str[1:3] + ':' + df[col].astype(str).str[3:5] + ':' + df[col].astype(str).str[5:7]
    # 日期范围
    start = datetime.strptime(start_date, "%Y-%m-%d")
    end = datetime.strptime(end_date, "%Y-%m-%d")

    # 【新增】：计算排班开始日期所在周的周一（用于计算自然周）
    start_monday = start - timedelta(days=start.weekday())

    # 生成日期范围内每一天及其所属星期几
    all_days = []
    current = start
    while current <= end:
        all_days.append((current, current.isoweekday()))
        current += timedelta(days=1)

    # 构建 W 班次的 cycle_day 映射，供 D 班次使用
    w_cycle_day_map = {}
    for _, row in df.iterrows():
        if row.get("type") == "W":
            w_id = str(row["id"])
            cycle_day = str(row.get("cycle_day", ""))
            if not pd.isna(cycle_day) and cycle_day.strip() != "":
                w_cycle_day_map[w_id] = cycle_day

    # 构建周任务 -> 月任务 的映射
    w_to_m = {}
    for _, row in df.iterrows():
        if row.get("type") == "W":
            w_id = str(row["id"])
            m_id = str(row.get("upper_shift", ""))
            if m_id and not pd.isna(m_id):
                w_to_m[w_id] = m_id

    expanded_rows = []

    for _, row in df.iterrows():
        row_type = row.get("type")

        # 处理日计划任务（type == "D"）
        if row_type == "D":
            upper_shift = row.get("upper_shift")
            if pd.isna(upper_shift) or str(upper_shift).strip() == "":
                continue
            upper_shift = str(upper_shift)
            if upper_shift not in w_cycle_day_map:
                continue

            cycle_day = w_cycle_day_map[upper_shift]
            target_weekdays = set(int(d) for d in cycle_day.split(";") if d.strip())
            matched_dates = [d for d, wd in all_days if wd in target_weekdays]

            for d in matched_dates:
                new_row = row.to_dict()
                original_id = str(new_row["id"])
                new_row["id"] = instance_id(original_id, "D", d)

                # 【修改点】：计算自然周数字（以周一为基准）
                d_monday = d - timedelta(days=d.weekday())
                week_num = (d_monday - start_monday).days // 7 + 1
                new_row["week_id"] = week_num

                date_str = d.strftime('%Y-%m-%d')
                st = pd.to_datetime(f"{date_str} {new_row['begin_time']}")
                et = pd.to_datetime(f"{date_str} {new_row['end_time']}")
                if et < st:
                    et += timedelta(days=1)
                if et > end:
                    continue
                new_row["begin_time"] = st.strftime('%Y%m%d_%H%M%S')
                new_row["end_time"] = et.strftime('%Y%m%d_%H%M%S')
                new_row["project_id"] = original_id

                if upper_shift in w_to_m:
                    month_id = w_to_m[upper_shift]
                    new_row["monthly_project_id"] = instance_id(month_id, "M", d)
                else:
                    new_row["monthly_project_id"] = ""

                new_row["weekly_project_id"] = instance_id(upper_shift, "W", d)

                new_row.pop("cycle_day", None)
                expanded_rows.append(new_row)
            continue

        # 处理月计划（M）和周计划（W）任务
        cycle_day = str(row.get("cycle_day", ""))
        if pd.isna(cycle_day) or cycle_day.strip() == "":
            continue

        target_weekdays = set(int(d) for d in cycle_day.split(";") if d.strip())
        matched_dates = [d for d, wd in all_days if wd in target_weekdays]

        for d in matched_dates:
            new_row = row.to_dict()
            original_id = str(new_row["id"])
            new_row["id"] = instance_id(original_id, row_type, d)

            d_monday = d - timedelta(days=d.weekday())
            week_num = (d_monday - start_monday).days // 7 + 1
            new_row["week_id"] = week_num

            date_str = d.strftime('%Y-%m-%d')
            st = pd.to_datetime(f"{date_str} {new_row['begin_time']}")
            et = pd.to_datetime(f"{date_str} {new_row['end_time']}")
            if et < st:
                et += timedelta(days=1)
            if et > end:
                continue
            new_row["begin_time"] = st.strftime('%Y%m%d_%H%M%S')
            new_row["end_time"] = et.strftime('%Y%m%d_%H%M%S')
            new_row["project_id"] = original_id

            if row_type == "M":
                new_row["monthly_project_id"] = new_row["id"]
                new_row["weekly_project_id"] = ""
            elif row_type == "W":
                month_id = str(new_row.get("upper_shift", ""))
                if month_id and not pd.isna(month_id):
                    new_row["monthly_project_id"] = instance_id(month_id, "M", d)
                else:
                    new_row["monthly_project_id"] = new_row["id"]
                new_row["weekly_project_id"] = new_row["id"]

            new_row.pop("cycle_day", None)
            expanded_rows.append(new_row)

    result_df = pd.DataFrame(expanded_rows)
    if not result_df.empty and result_df["id"].duplicated().any():
        raise ValueError("展开后的任务实例 ID 重复，请检查班次模板命名")
    if "cycle_day" in result_df.columns:
        result_df.drop(columns=["cycle_day"], inplace=True)

    # 排序：日期 → 层级（M→W→D）→ 开始时间
    if "begin_time" in result_df.columns and not result_df.empty:
        type_order = {"M": 0, "W": 1, "D": 2}
        result_df = result_df.assign(
            _date_key=result_df["begin_time"].astype(str).str[:8],
            _type_key=result_df["type"].map(type_order).fillna(99).astype(int),
        )
        result_df = result_df.sort_values(
            by=["_date_key", "_type_key", "begin_time"],
            kind="mergesort",
        ).reset_index(drop=True)
        result_df = result_df.drop(columns=["_date_key", "_type_key"])

    # 补任务须在普通任务全部展开后配对；先清除周期边界孤立补任务，再交给抽样。
    # 此处不改需求，需求同步在样本截断及普通任务的虚需求回算之后执行。
    result_df, _ = align_supplementary_tasks(
        result_df, enabled=process_supplements, synchronize_requirements=False,
    )
    return format_shift_columns(result_df)



def physician_update(file_path, start_date, end_date, include_f_leave=True):
    df = pd.read_excel(file_path)

    start_dt = datetime.strptime(start_date, "%Y-%m-%d")
    end_dt = datetime.strptime(end_date, "%Y-%m-%d")

    WORK_START = "080000"
    WORK_END = "180000"

    r_holidays = []
    current = start_dt
    while current <= end_dt:
        if current.isoweekday() in [6, 7]:
            r_holidays.append(current)
        current += timedelta(days=1)

    holiday_intervals_list = []
    if r_holidays:
        seg_start = r_holidays[0]
        prev_day = r_holidays[0]
        for day in r_holidays[1:]:
            if (day - prev_day).days == 1:
                prev_day = day
            else:
                holiday_intervals_list.append(
                    f"{seg_start.strftime('%Y%m%d')}_{WORK_START}-{prev_day.strftime('%Y%m%d')}_{WORK_END}"
                )
                seg_start = day
                prev_day = day
        holiday_intervals_list.append(
            f"{seg_start.strftime('%Y%m%d')}_{WORK_START}-{prev_day.strftime('%Y%m%d')}_{WORK_END}"
        )

    holiday_intervals_str = "/".join(holiday_intervals_list)

    free_intervals_col = []

    for idx, row in df.iterrows():
        total_start_str = f"{start_dt.strftime('%Y%m%d')}_{WORK_START}"
        total_end_str = f"{end_dt.strftime('%Y%m%d')}_{WORK_END}"

        if not include_f_leave:
            free_intervals_col.append(f"{total_start_str}-{total_end_str}")
        else:
            f_leave_start = start_dt + timedelta(days=(idx % 15) + 2)
            if f_leave_start + timedelta(days=3) > end_dt:
                f_leave_start = start_dt + timedelta(days=2)

            f_leave_end = f_leave_start + timedelta(days=1)

            if f_leave_start <= start_dt and f_leave_end >= end_dt:
                free_intervals_col.append("")
            elif f_leave_start <= start_dt:
                next_start = f_leave_end
                free_intervals_col.append(f"{next_start.strftime('%Y%m%d')}_{WORK_START}-{total_end_str}")
            elif f_leave_end >= end_dt:
                prev_end = f_leave_start - timedelta(days=1)
                free_intervals_col.append(f"{total_start_str}-{prev_end.strftime('%Y%m%d')}_{WORK_END}")
            else:
                prev_end = f_leave_start - timedelta(days=1)
                next_start = f_leave_end
                seg1 = f"{total_start_str}-{prev_end.strftime('%Y%m%d')}_{WORK_END}"
                seg2 = f"{next_start.strftime('%Y%m%d')}_{WORK_START}-{total_end_str}"
                free_intervals_col.append(f"{seg1}/{seg2}")

    df["free_intervals"] = free_intervals_col
    df["holiday_intervals"] = holiday_intervals_str

    return df
