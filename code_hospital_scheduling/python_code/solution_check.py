"""检查 schedule_match.csv 中同一人员的班次时间重叠。

默认仅检查 M/MP、W/PP、D/SP 实班次；--include-virtual 检查所有记录。
本脚本检查时间交集，不校验人员可用时间或重建 solver 的父子班次豁免。
返回码为 0 无重叠、1 存在重叠、2 输入错误。
"""

import argparse
import csv
import sys
from collections import defaultdict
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


def main(default_input, time_format, real_roles, required_columns, argv=None):
    """命令行入口，仅在控制台输出检查结果。"""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("input_file", nargs="?", type=Path, default=default_input,
                        help="schedule_match.csv 路径，默认读取 cpp_code/output/schedule_match.csv")
    parser.add_argument("--include-virtual", action="store_true", help="包含虚班次，报告全部记录的时间重叠")
    args = parser.parse_args(argv)
    try:
        assignments, skipped = read_assignments(
            args.input_file, time_format, real_roles, required_columns, args.include_virtual
        )
    except (OSError, UnicodeError, csv.Error, ValueError) as error:
        print(f"输入错误：{error}", file=sys.stderr)
        return 2

    print(f"输入文件：{args.input_file.resolve()}")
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


if __name__ == "__main__":
    time_format = "%Y%m%d_%H%M%S"
    real_roles = {("M", "MP"), ("W", "PP"), ("D", "SP")}
    required_columns = {
        "physician_id", "shift_id", "level", "role", "begin_time", "end_time"
    }
    default_input = Path(__file__).resolve().parents[1] / "cpp_code/output/schedule_match.csv"
    # default_input = "C:/AA_academia/A_hk_hospital/code_hospital_scheduling/solver_code/result/N100_schedule_match.csv"
    sys.exit(main(default_input, time_format, real_roles, required_columns))
