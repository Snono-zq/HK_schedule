//
// Created by cf_lab on 2026/4/9.
//

#include "SaveOutput.h"

void SaveOutput::main_save_output(BranchBound& bb, PreProcessing& processing, DataReader& reader) {
    std::cout << "[Info] Start Model: SaveOutput" << std::endl;
    // 输出排班表
    monthly_schedule_output(bb, processing, reader);
    std::cout << "[Info] Finish Model: SaveOutput" << std::endl;
    // 输出算法性能统计
    algorithm_performance(bb);
    save_algorithm_performance_csv(bb);
}

void SaveOutput::monthly_schedule_output(BranchBound& bb, PreProcessing& processing, DataReader& reader) {
    auto& node = bb.bb_solution.best_solution;
    std::map<std::string, std::map<std::string, std::vector<std::string>>> doctor_date_shifts;

    for (const auto& [job_id, job_decision] : node.job_map) {
        // 未分配的任务跳过
        if (job_decision.status == 0) {
            continue;
        }
        const auto& info = processing.data_set.jobs.at(job_id);
        std::vector<std::string> members = {job_id};
        if (info.is_combined) {
            members = info.member_job_ids;
        }
        for (const auto& member : members) {
            const auto* original = &info;
            if (info.is_combined) {
                original = &processing.data_set.original_jobs.at(member);
            }
            for (const auto& res_id : job_decision.assigned_res_vec) {
                doctor_date_shifts[res_id][original->date_time_str].push_back(original->id);
            }
        }
    }

    std::string output_path = save_file_path + "monthly_schedule.csv";
    std::ofstream out(output_path, std::ios::out);
    if (!out.is_open()) {
        std::cout << "[Error] Failed to open file: " << output_path << std::endl;
    }
    else {
        std::cout << "[Info] File opened successfully: " << output_path << std::endl;
        std::ofstream out(output_path, std::ios::out);
        out << "\xEF\xBB\xBF"; // 写入 UTF-8 BOM（excel打开以utf8显示，不会出现乱码）
        // 表头：医生姓名 + 所有日期列
        out << "Physician ID";
        for (auto date : processing.data_set.scheduling_horizon) {
            out << "," << date;
        }
        out << "\n";

        // 数据行
        for (const auto& [doctor, date_map] : doctor_date_shifts) {
            out << doctor;
            for (auto date : processing.data_set.scheduling_horizon) {
                out << ",";
                auto it = date_map.find(date);
                if (it != date_map.end()) {
                    // 多个班次用 ';' 连接
                    const auto& shifts = it->second;
                    for (size_t i = 0; i < shifts.size(); ++i) {
                        if (i > 0) {
                            out << ";";
                        }
                        out << shifts[i];
                    }
                }
            }
            out << "\n";
        }
        out.close();
        std::cout << "[Info] File saved successfully: " << output_path << std::endl;
    }
}

void SaveOutput::algorithm_performance(BranchBound& bb) {
    auto& solution = bb.bb_solution;

    solution.optimality_gap_percent = (solution.upper_bound - solution.lower_bound) / solution.upper_bound * 100.0;
    std::cout << "\n";
    std::cout << "========================================\n";
    std::cout << "   Branch-and-Bound Performance Stats\n";
    std::cout << "========================================\n";
    std::cout << "Total Time:             " << solution.total_time_seconds << " s\n";
    std::cout << "Search Tree Nodes:      " << solution.total_nodes << "\n";
    std::cout << "Pruned by Bound:        " << solution.pruned_by_bound << "\n";
    std::cout << std::format("Pruned by Infeasibility:{}({},{})", solution.pruned_by_infeasibility, solution.pruned_by_infeasibility_week,
                             solution.pruned_by_infeasibility_day) << "\n";
    std::cout << "Feasible Solutions:     " << solution.solution_count << "\n";
    std::cout << "Solution Updates:       " << solution.solution_update_time << "\n";

    std::cout << std::format("Final Upper Bound:      {:.2f}", solution.upper_bound);
    std::cout << "(";
    for (auto itm : solution.partial_upper_bound) {
        std::cout << std::format("{:.2f};", itm);
    }
    std::cout << ")" << std::endl;

    std::cout << std::format("Final Lower Bound:      {:.2f}", solution.lower_bound);
    std::cout << "(";
    for (auto itm : solution.partial_lower_bound) {
        std::cout << std::format("{:.2f};", itm);
    }
    std::cout << ")" << std::endl;

    std::cout << std::format("Optimality Gap:         {:.2f}%", solution.optimality_gap_percent) << "\n";
    std::cout << "Benders Cuts Generated: " << solution.benders_cuts_generated << "\n";
    std::cout << "Subproblem Calls:       " << solution.benders_subproblem_calls << "\n";
    std::cout << "Support Cuts Generated: " << solution.cuts_support_generated << "\n";
    std::cout << "No-good Cuts Generated: " << solution.cuts_no_good_generated << "\n";
    std::cout << "Cut Duplicates:         " << solution.cuts_duplicates << "\n";
    std::cout << "Cut Checks:             " << solution.cuts_checks << "\n";
    std::cout << "Branches Pruned by Cuts:" << solution.cuts_pruned_branches << "\n";
    std::cout << "Certified Failures:     " << solution.cuts_certified_failures << "\n";
    std::cout << "Unproved Failures:      " << solution.cuts_unproved_failures << "\n";
    for (const auto& cut : solution.logic_cuts) {
        std::cout << "[cut] type=" << cut.cut_type << " target=" << cut.target_job_id
                  << " hits=" << cut.hits << " conditions=" << cut.forbidden_assignments.size() << " jobs=";
        for (const auto& id : cut.target_job_ids) {
            std::cout << id << ';';
        }
        std::cout << "\n";
    }
    std::cout << "========================================\n";
}

void SaveOutput::save_algorithm_performance_csv(const BranchBound& bb) {
    const auto& solution = bb.bb_solution;

    std::string output_path = save_file_path + "alg_summary.csv";

    std::ofstream ofs(output_path, std::ios::out);
    if (!ofs.is_open()) {
        std::cerr << "[Error] Failed to open file: " << output_path << "\n";
        return;
    }

    // 辅助：把 double 转为固定精度字符串；对整型传入时 fixed/setprecision 不生效
    auto to_str = [](auto v) {
        std::ostringstream oss;
        oss << std::fixed << std::setprecision(6) << v;
        const auto return_value = oss.str();
        return return_value;
    };

    // 辅助：把 vector<double> 序列化为 "a;b;c"
    auto join_doubles = [](const std::vector<double>& v) {
        std::ostringstream oss;
        for (size_t i = 0; i < v.size(); ++i) {
            if (i > 0) {
                oss << ';';
            }
            oss << std::fixed << std::setprecision(4) << v[i];
        }
        const auto return_value = oss.str();
        return return_value;
    };

    // 辅助：CSV 字段转义，仅在含逗号、引号或换行时加引号
    auto csv_escape = [](const std::string& s) {
        if (s.find(',') == std::string::npos &&
            s.find('"') == std::string::npos &&
            s.find('\n') == std::string::npos) {
            return s;
        }
        std::string out = "\"";
        for (char c : s) {
            if (c == '"') {
                out += "\"\"";
            }
            else out += c;
        }
        out += "\"";
        return out;
    };


    ofs << "\xEF\xBB\xBF"; // UTF-8 BOM
    ofs << "metric,value\n";


    // 纵向排布：每项统计占一行
    const std::vector<std::pair<std::string, std::string>> rows = {
        {"status", "ALGORITHM"},
        {"objective", to_str(solution.upper_bound)},
        {"gap_percent", to_str(solution.optimality_gap_percent)},
        {"upper_bound", to_str(solution.upper_bound)},
        {"lower_bound", to_str(solution.lower_bound)},
        {"partial_upper_bound", join_doubles(solution.partial_upper_bound)},
        {"partial_lower_bound", join_doubles(solution.partial_lower_bound)},
        {"total_time_seconds", to_str(solution.total_time_seconds)},
        {"total_nodes", to_str(solution.total_nodes)},
        {"pruned_by_bound", to_str(solution.pruned_by_bound)},
        {"pruned_by_infeasibility", to_str(solution.pruned_by_infeasibility)},
        {"pruned_by_infeasibility_week", to_str(solution.pruned_by_infeasibility_week)},
        {"pruned_by_infeasibility_day", to_str(solution.pruned_by_infeasibility_day)},
        {"feasible_solutions", to_str(solution.solution_count)},
        {"solution_updates", to_str(solution.solution_update_time)},
        {"benders_cuts_generated", to_str(solution.benders_cuts_generated)},
        {"benders_subproblem_calls", to_str(solution.benders_subproblem_calls)},
        {"cuts_support_generated", to_str(solution.cuts_support_generated)},
        {"cuts_no_good_generated", to_str(solution.cuts_no_good_generated)},
        {"cuts_duplicates", to_str(solution.cuts_duplicates)},
        {"cuts_checks", to_str(solution.cuts_checks)},
        {"cuts_pruned_branches", to_str(solution.cuts_pruned_branches)},
        {"cuts_certified_failures", to_str(solution.cuts_certified_failures)},
        {"cuts_unproved_failures", to_str(solution.cuts_unproved_failures)},
    };

    for (const auto& [metric, value] : rows) {
        ofs << csv_escape(metric) << ','
            << csv_escape(value) << '\n';
    }

    // 保留逐割信息，便于核对生成的割是否真正命中及其冲突条件规模。
    for (size_t index = 0; index < solution.logic_cuts.size(); ++index) {
        const auto& cut = solution.logic_cuts[index];
        const auto prefix = "cut_" + std::to_string(index + 1) + "_";
        ofs << prefix << "type," << cut.cut_type << '\n';
        ofs << prefix << "target," << csv_escape(cut.target_job_id) << '\n';
        ofs << prefix << "hits," << cut.hits << '\n';
        ofs << prefix << "conditions," << cut.forbidden_assignments.size() << '\n';
        std::string skill_text;
        for (const auto& tag : cut.target_skill) {
            if (!skill_text.empty()) {
                skill_text += ';';
            }
            skill_text += tag;
        }
        ofs << prefix << "skill," << csv_escape(skill_text) << '\n';
        // 联合割保留全部目标任务，便于区分单槽位不足与多槽位竞争。
        std::string target_text;
        for (const auto& id : cut.target_job_ids) {
            if (!target_text.empty()) {
                target_text += ';';
            }
            target_text += id;
        }
        ofs << prefix << "jobs," << csv_escape(target_text) << '\n';
    }
    ofs.flush();
    ofs.close();
}
