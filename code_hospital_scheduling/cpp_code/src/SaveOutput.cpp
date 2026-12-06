//
// Created by cf_lab on 2026/4/9.
//

#include "SaveOutput.h"

void SaveOutput::main_save_output(BranchBound& bb, PreProcessing& processing, DataReader& reader) {
    std::cout << "[Info] Start Model: SaveOutput" << std::endl;
    // 输出排班表
    schedule_date_output(bb, processing, reader);
    schedule_shift_output(bb, processing, reader);
    schedule_match_output(bb, processing, reader);
    std::cout << "[Info] Finish Model: SaveOutput" << std::endl;
    // 输出算法性能统计
    algorithm_performance(bb);
    save_algorithm_performance_csv(bb, reader);
}

void SaveOutput::schedule_date_output(BranchBound& bb, PreProcessing& processing, DataReader& reader) {
    auto& node = bb.bb_solution.best_solution;
    std::map<std::string, std::map<std::string, std::vector<std::string>>> doctor_date_shifts;

    for (const auto& [job_id, job_decision] : node.job_map) {
        // 未分配的任务跳过
        if (job_decision.status == 0) {
            continue;
        }
        auto date = processing.data_set.jobs[job_id].date_time_str;
        for (auto res_id : job_decision.assigned_res_vec) {
            doctor_date_shifts[res_id][date].push_back(job_id);
        }
    }

    std::string output_path = std::format("{}N{}_schedule_date.csv",save_file_path, reader.data_set.global_parameter_dict["example_size"]);
    std::ofstream out(output_path, std::ios::out);
    if (!out.is_open()) {
        std::cout << "[Error] Failed to open file: " << output_path << std::endl;
    }
    else {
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
                    bool first = true;
                    for (const auto& shift : shifts) {
                        if (!first) {
                            out << ";";
                        }
                        out << shift;
                        first = false;
                    }
                }
            }
            out << "\n";
        }
        out.close();
        std::cout << "[Info] File saved successfully: " << output_path << std::endl;
    }
}

// 每个原班次输出一行，包含虚任务登记人员，与 generate_schedule_shift 的统计口径一致。
void SaveOutput::schedule_shift_output(const BranchBound& bb, const PreProcessing& processing, const DataReader& reader) {
    const auto& node = bb.bb_solution.best_solution;
    const auto& data = processing.data_set;

    // solver 在匹配明细为空时不生成文件，避免把无解输出为全部未分配。
    bool has_assignment = false;
    for (const auto& [task_id, decision] : node.job_map) {
        if (!decision.assigned_res_vec.empty()) {
            has_assignment = true;
            break;
        }
    }
    if (!has_assignment) {
        std::cout << "[Info] No assignments; skip schedule_shift.csv" << std::endl;
        return;
    }

    // original_jobs 未保存起止时间，直接使用输入班次表，并按开始时间升序输出。
    const auto table = reader.data_set.csv_files_dict.find("shift");
    if (table == reader.data_set.csv_files_dict.end()) {
        std::cerr << "[Error] Shift table not found; cannot output schedule_shift.csv" << std::endl;
        return;
    }
    auto shifts = table->second;
    std::stable_sort(shifts.begin(), shifts.end(), [](const auto& left, const auto& right) {
        const bool earlier = left.at("begin_time") < right.at("begin_time");
        return earlier;
    });

    // CSV 字段按需加引号，字段内双引号转义为两个双引号。
    auto csv_escape = [](const std::string& value) {
        if (value.find_first_of(",\"\r\n") == std::string::npos) {
            return value;
        }
        std::string escaped = "\"";
        for (const char ch : value) {
            if (ch == '"') {
                escaped += "\"\"";
            }
            else {
                escaped += ch;
            }
        }
        escaped += '"';
        return escaped;
    };

    // 使用现有输出目录，保持与 solver 一致的 UTF-8 BOM 和列顺序。
    // const std::string output_path = save_file_path + "schedule_shift.csv";
    std::string output_path = std::format("{}N{}_schedule_shift.csv",save_file_path, reader.data_set.global_parameter_dict.at("example_size"));
    std::ofstream out(output_path, std::ios::out);
    if (!out.is_open()) {
        std::cerr << "[Error] Failed to open file: " << output_path << std::endl;
        return;
    }
    out << "\xEF\xBB\xBF";
    out << "shift_id,level,begin_time,end_time,requirements,assigned_physicians,assigned_count\n";

    // 按输入需求顺序汇总拆分任务，每项内部按医生输入顺序排列，保留重复指派记录。
    for (const auto& shift : shifts) {
        const auto& shift_id = shift.at("id");
        const auto& original = data.original_jobs.at(shift_id);
        std::string requirements;
        std::string assigned;
        size_t assigned_count = 0;
        for (const auto& task_id : original.job_class) {
            const auto& task = data.jobs.at(task_id);
            if (!requirements.empty()) {
                requirements += "; ";
            }
            requirements += task.skill_label + ":" + std::to_string(task.resource_num) + "人";

            const auto decision = node.job_map.find(task_id);
            if (decision == node.job_map.end()) {
                continue;
            }
            auto doctors = decision->second.assigned_res_vec;
            std::stable_sort(doctors.begin(), doctors.end(), [&data](const auto& left, const auto& right) {
                const bool earlier = data.resources.at(left).index < data.resources.at(right).index;
                return earlier;
            });
            for (const auto& doctor : doctors) {
                if (assigned_count > 0) {
                    assigned += ", ";
                }
                assigned += doctor;
                ++assigned_count;
            }
        }
        if (assigned_count == 0) {
            assigned = "未分配";
        }
        out << csv_escape(shift_id) << ',' << csv_escape(shift.at("type")) << ','
            << csv_escape(shift.at("begin_time")) << ',' << csv_escape(shift.at("end_time")) << ','
            << csv_escape(requirements) << ',' << csv_escape(assigned) << ',' << assigned_count << '\n';
    }
    out.close();
    if (!out) {
        std::cerr << "[Error] Failed to write file: " << output_path << std::endl;
        return;
    }
    std::cout << "[Info] File saved successfully: " << output_path << std::endl;
}

// 每条已选医生与拆分需求的匹配输出一行，实虚任务均保留，无指派时仅输出表头。
void SaveOutput::schedule_match_output(const BranchBound& bb, const PreProcessing& processing, const DataReader& reader) {
    const auto& node = bb.bb_solution.best_solution;
    const auto& data = processing.data_set;

    // solver 按原始 position 整体判定 STR，不使用汇总所有标签的 STR_vec。
    std::map<std::string, std::string> str_labels;
    const auto physicians = reader.data_set.csv_files_dict.find("physician");
    if (physicians != reader.data_set.csv_files_dict.end()) {
        for (const auto& row : physicians->second) {
            std::string label = "False";
            const auto position = row.find("position");
            if (position != row.end()) {
                const auto first = position->second.find_first_not_of(" \t\r\n\f\v");
                if (first != std::string::npos) {
                    const auto last = position->second.find_last_not_of(" \t\r\n\f\v");
                    if (position->second.substr(first, last - first + 1) == "Resident_(Standardized_Training)") {
                        label = "True";
                    }
                }
            }
            str_labels[row.at("id")] = label;
        }
    }

    // 任务 index 保留原班次及需求输入顺序，避免 map 的字典序改变 solver 的明细顺序。
    std::vector<const PreProcessing::Job*> tasks;
    for (const auto& [task_id, decision] : node.job_map) {
        if (decision.assigned_res_vec.empty()) {
            continue;
        }
        tasks.push_back(&data.jobs.at(task_id));
        for (const auto& doctor : decision.assigned_res_vec) {
            if (!str_labels.contains(doctor)) {
                std::cerr << "[Error] Physician input missing: " << doctor << std::endl;
                return;
            }
        }
    }
    std::ranges::sort(tasks, {}, &PreProcessing::Job::index);

    // CSV 转义保护医生编号和完整技能标签中的逗号、引号及换行。
    auto csv_escape = [](const std::string& value) {
        if (value.find_first_of(",\"\r\n") == std::string::npos) {
            return value;
        }
        std::string escaped = "\"";
        for (const char ch : value) {
            if (ch == '"') {
                escaped += "\"\"";
            }
            else {
                escaped += ch;
            }
        }
        escaped += '"';
        return escaped;
    };
    // 使用最短可往返浮点表示，整数值保留 .0，与 solver 的浮点列一致。
    auto float_string = [](double value) {
        std::string result = std::format("{}", value);
        if (result.find_first_of(".eE") == std::string::npos &&
            result.find_first_of("0123456789") != std::string::npos) {
            result += ".0";
        }
        return result;
    };

    // 初始可行解不会增加 solution_count，因此以 best_solution 的实际指派为输出依据。
    // const std::string output_path = save_file_path + "schedule_match.csv";
    std::string output_path = std::format("{}N{}_schedule_match.csv",save_file_path, reader.data_set.global_parameter_dict.at("example_size"));
    std::ofstream out(output_path, std::ios::out);
    if (!out.is_open()) {
        std::cerr << "[Error] Failed to open file: " << output_path << std::endl;
        return;
    }
    out << "\xEF\xBB\xBF";
    out << "physician_id,shift_id,level,role,required_skill,workload,training_eff,str_label,begin_time,end_time,date\n";
    for (const auto* task : tasks) {
        auto doctors = node.job_map.at(task->id).assigned_res_vec;
        std::ranges::sort(doctors, {}, [&data](const std::string& doctor) {
            return data.resources.at(doctor).index;
        });
        for (const auto& doctor : doctors) {
            out << csv_escape(doctor) << ',' << csv_escape(task->project_id) << ','
                << csv_escape(task->layer_type) << ',' << csv_escape(task->resource_label) << ','
                << csv_escape(task->skill_label) << ',' << float_string(task->workload) << ','
                << float_string(task->training_efficiency) << ',' << str_labels.at(doctor) << ','
                << csv_escape(task->begin_time_str) << ',' << csv_escape(task->end_time_str) << ','
                << csv_escape(task->date_time_str) << '\n';
        }
    }
    out.close();
    if (!out) {
        std::cerr << "[Error] Failed to write file: " << output_path << std::endl;
        return;
    }
    std::cout << "[Info] File saved successfully: " << output_path << std::endl;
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
    std::cout << std::format("Pruned by Infeasibility:{}", solution.pruned_by_infeasibility) << "\n";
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
    std::cout << "Subproblem Calls:       " << solution.subproblem_calls << "\n";
    std::cout << "========================================\n";
}

void SaveOutput::save_algorithm_performance_csv(const BranchBound& bb, const DataReader& reader) {
    const auto& solution = bb.bb_solution;

    std::string output_path = std::format("{}N{}_alg_summary.csv",save_file_path, reader.data_set.global_parameter_dict.at("example_size"));

    std::ofstream ofs(output_path, std::ios::out);
    if (!ofs.is_open()) {
        std::cerr << "[Error] Failed to open file: " << output_path << "\n";
        return;
    }

    // 辅助：把 double 转为固定精度字符串；对整型传入时 fixed/setprecision 不生效
    auto to_str = [](auto v) {
        std::ostringstream oss;
        oss << std::fixed << std::setprecision(6) << v;
        return oss.str();
    };

    // 辅助：把 vector<double> 序列化为 "a;b;c"
    auto join_doubles = [](const std::vector<double>& v) {
        std::ostringstream oss;
        bool first = true;
        for (const auto value : v) {
            if (!first) {
                oss << ';';
            }
            oss << std::fixed << std::setprecision(4) << value;
            first = false;
        }
        return oss.str();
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
            if (c == '"') out += "\"\"";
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
        {"feasible_solutions", to_str(solution.solution_count)},
        {"solution_updates", to_str(solution.solution_update_time)},
        {"benders_subproblem_calls", to_str(solution.subproblem_calls)},
    };

    for (const auto& [metric, value] : rows) {
        ofs << csv_escape(metric) << ','
            << csv_escape(value) << '\n';
    }

    ofs.flush();
    ofs.close();
}
