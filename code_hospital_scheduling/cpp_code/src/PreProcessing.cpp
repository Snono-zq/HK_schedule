#include "PreProcessing.h"
#include <stdexcept>
#include <cerrno>
#include <climits>
#include <cstdlib>

void PreProcessing::main_preprocessing(DataReader& reader) {
    std::cout << std::format("[Info] Start Model: Pre_processing") << std::endl;
    // 基本预处理，将数据表格做初步转换，填入任务和资源类对应的属性
    JobPreprocessing::job_preprocessing(reader, data_set);
    ResourcePreprocessing::resource_preprocessing(reader, data_set);

    // 高级预处理
    // 进行值域缩减，静态筛选出匹配的资源池（第一次筛选）
    AdvancedPreprocessing::job_resource_analysis(data_set);
    RuleAnalysis::avoided_analysis(reader, data_set);
    // 合并已启用 Association 规则对应的月任务实例。
    // 必须在避让之后执行，使组合候选池继承两个成员的避让结果；
    // 必须在任务分类和目标统计之前执行，避免原成员被重复搜索或重复计量。
    // 原任务快照和成员映射供首成员下级继承及结果输出还原使用。
    RuleAnalysis::association_analysis(reader, data_set);
    // 按照多个标准分别统计任务，并分类
    AdvancedPreprocessing::job_analysis(data_set);
    // 资源分类
    AdvancedPreprocessing::resource_analysis(data_set);

    AdvancedPreprocessing::holiday_analysis(data_set);
    std::cout << std::format("[Info] Finish Model: Pre_processing\n") << std::endl;
}

void PreProcessing::JobPreprocessing::job_preprocessing(DataReader& reader, DataSet& data_set) {
    std::string table_name = "shift";
    if (!reader.data_set.csv_files_dict.contains(table_name)) {
        std::cout << std::format("[Info] File not found: {} ", table_name) << std::endl;
        return;
    }

    std::cout << std::format("[Info] File found: {}", table_name) << std::endl;
    auto data_read = reader.data_set.csv_files_dict[table_name];
    int index = 1;
    int index_row = 0;
    // int max_job_num = std::stoi(reader.data_set.global_parameter_dict["max_job_num"]);
    int max_job_num = CommonUtils::string_to_int(reader.data_set.global_parameter_dict["max_job_num"], "max_job_num");
    bool split_multi_skill = (reader.data_set.global_parameter_dict["domain_reduction_1_on"] == "1");

    // 1. 解析技能字符串 (例如 "role:A; role:B" -> ["A", "B"])
    auto parse_skills = [](const std::string& label) {
        std::vector<std::string> skills = {};
        if (label.find('/') != std::string::npos) {
            auto label_vec = CommonUtils::string_split(label, '/');
            for (auto& single_label : label_vec) {
                auto sub_skill = CommonUtils::string_split(single_label, ':');
                if (sub_skill.size() > 1) {
                    skills.emplace_back(sub_skill[1]);
                }
            }
        }
        else {
            auto sub_skill = CommonUtils::string_split(label, ':');
            if (sub_skill.size() > 1) {
                skills.emplace_back(sub_skill[1]);
            }
        }
        return skills;
    };

    // 2. 给任务赋值公共基础属性
    auto set_basic_info = [](Job& job, const auto& row) {
        job.original_id = row.at("id");
        job.project_id = row.at("project_id");
        job.monthly_project_id = row.at("monthly_project_id");
        job.weekly_project_id = row.at("weekly_project_id");
        job.type = row.at("type");
        job.duty_model = row.at("duty_model");
        job.begin_time_str = row.at("begin_time");
        job.begin_time_int = CommonUtils::string_to_timestamp(job.begin_time_str);
        job.end_time_str = row.at("end_time");
        job.end_time_int = CommonUtils::string_to_timestamp(job.end_time_str);
        job.duration = job.end_time_int - job.begin_time_int;
        job.date_time_str = CommonUtils::string_split(job.begin_time_str, '_')[0];
        job.workload = std::stod(row.at("workload"));
        job.training_efficiency = std::stod(row.at("training_efficiency"));
        job.upper_job = row.at("upper_shift");
        job.week_id = row.at("week_id");
    };

    // ==== 主循环逻辑 ====
    for (auto& row : data_read) {
        if (split_multi_skill) {
            auto skill_items = CommonUtils::string_split(row.at("res_skill"), ';');
            auto num_items = CommonUtils::string_split(row.at("res_num"), ';');
            auto label_items = CommonUtils::string_split(row.at("res_label"), ';');

            if (skill_items.size() != num_items.size() || skill_items.size() != label_items.size()) {
                throw std::runtime_error(std::format(
                    "Shift '{}': res_skill has {} items, res_num has {}, res_label has {}",
                    row.at("id"), skill_items.size(), num_items.size(), label_items.size()));
            }

            for (size_t idx = 0; idx < skill_items.size(); ++idx) {
                auto label = skill_items[idx];
                Job single_job;

                // 唯一标识
                single_job.id = std::format("{}_{}", row.at("id"), label);
                single_job.label = label;
                single_job.index = index;

                // 解析技能与需求数
                auto skills = parse_skills(label);
                // single_job.resource_skill_map[skills] = std::stoi(num_items[idx]);
                single_job.resource_skill_map[skills] = CommonUtils::string_to_int(num_items[idx], "res_num");
                single_job.resource_skill_label[skills] = label_items[idx];
                single_job.skill_scarcity = static_cast<double>(skills.size());

                // 设置基础属性
                set_basic_info(single_job, row);

                // 存储
                data_set.jobs[single_job.id] = single_job;
                index++;
            }
        }
        else {
            Job single_job;

            // 唯一标识
            single_job.id = row.at("id");
            single_job.index = index;

            // 解析技能与需求数（多技能合并版）
            auto skill_items = CommonUtils::string_split(row.at("res_skill"), ';');
            auto num_items = CommonUtils::string_split(row.at("res_num"), ';');
            auto label_items = CommonUtils::string_split(row.at("res_label"), ';');

            if (skill_items.size() != num_items.size() || skill_items.size() != label_items.size()) {
                throw std::runtime_error(std::format(
                    "Shift '{}': res_skill has {} items, res_num has {}, res_label has {}",
                    row.at("id"), skill_items.size(), num_items.size(), label_items.size()));
            }

            for (size_t idx = 0; idx < skill_items.size(); ++idx) {
                auto skills = parse_skills(skill_items[idx]);
                // single_job.resource_skill_map[skills] = std::stoi(num_items[idx]);
                single_job.resource_skill_map[skills] = CommonUtils::string_to_int(num_items[idx], "res_num");
                single_job.resource_skill_label[skills] = label_items[idx];
            }

            // 设置基础属性
            set_basic_info(single_job, row);

            // 存储
            data_set.jobs[single_job.id] = single_job;
            index++;
        }

        index_row++;
        if (max_job_num > 0) {
        if (max_job_num > 0 && index >= max_job_num) {
                break;
            }
        }
    }
    std::cout << std::format("[Info] File load successfully: {}, loaded row number: {}, item number: {}", table_name, index_row, index - 1) << std::endl;
}

void PreProcessing::ResourcePreprocessing::resource_preprocessing(DataReader& reader, DataSet& data_set) {
    std::string table_name = "physician";
    if (!reader.data_set.csv_files_dict.contains(table_name)) {
        std::cout << std::format("[Info] File not found: {}", table_name) << std::endl;
        return;
    }
    std::cout << std::format("[Info] File found: {}", table_name) << std::endl;
    auto data_read = reader.data_set.csv_files_dict[table_name];
    int index = 1;
    for (auto& row : data_read) {
        // 处理每一行
        Resource single_resource;
        single_resource.id = row["id"];
        single_resource.index = index;
        // 医生的标签
        single_resource.identity = CommonUtils::string_split(row["identity"], '/');
        single_resource.role = CommonUtils::string_split(row["role"], '/');
        single_resource.title = CommonUtils::string_split(row["title"], '/');
        single_resource.position = CommonUtils::string_split(row["position"], '/');
        single_resource.department = CommonUtils::string_split(row["department"], '/');
        single_resource.all_tags.insert(single_resource.all_tags.end(), single_resource.identity.begin(), single_resource.identity.end());
        single_resource.all_tags.insert(single_resource.all_tags.end(), single_resource.role.begin(), single_resource.role.end());
        single_resource.all_tags.insert(single_resource.all_tags.end(), single_resource.title.begin(), single_resource.title.end());
        single_resource.all_tags.insert(single_resource.all_tags.end(), single_resource.position.begin(), single_resource.position.end());
        single_resource.all_tags.insert(single_resource.all_tags.end(), single_resource.department.begin(), single_resource.department.end());
        // 同一标签跨属性重复时仍只代表一名医生，统一在初始化时去重。
        std::sort(single_resource.all_tags.begin(), single_resource.all_tags.end());
        single_resource.all_tags.erase(
            std::unique(single_resource.all_tags.begin(), single_resource.all_tags.end()),
            single_resource.all_tags.end());
        // 处理可用时间窗
        auto segments = CommonUtils::string_split(row["free_intervals"], '/');
        for (auto& seg : segments) {
            // 2. 按 '-' 分割起始时间和结束时间
            auto times = CommonUtils::string_split(seg, '-');
            int begin_ts = CommonUtils::string_to_timestamp(times[0]);
            int end_ts = CommonUtils::string_to_timestamp(times[1]);
            single_resource.intervals.push_back({begin_ts, end_ts});
            auto days = CommonUtils::get_days_in_interval(times[0], times[1]);
            single_resource.interval_date.insert(single_resource.interval_date.end(), days.begin(), days.end());
        }
        auto holiday_segments = CommonUtils::string_split(row["holiday_intervals"], '/');
        for (auto& seg : holiday_segments) {
            // 2. 按 '-' 分割起始时间和结束时间
            auto times = CommonUtils::string_split(seg, '-');
            int begin_ts = CommonUtils::string_to_timestamp(times[0]);
            int end_ts = CommonUtils::string_to_timestamp(times[1]);
            single_resource.holiday_intervals.push_back({begin_ts, end_ts});
            auto days = CommonUtils::get_days_in_interval(times[0], times[1]);
            single_resource.holiday_intervals_date.insert(single_resource.holiday_intervals_date.end(), days.begin(), days.end());
        }
        data_set.resources[single_resource.id] = single_resource;
        index++;
    }
    std::cout << std::format("[Info] File load successfully: {}, item number: {}", table_name, index - 1) << std::endl;
}

void PreProcessing::ProjectPreprocessing::project_preprocessing(DataReader& reader, DataSet& data_set) {
    std::string table_name = "project";
    if (reader.data_set.csv_files_dict.contains(table_name)) {
        std::cout << std::format("{} found", table_name) << std::endl;
        auto data_read = reader.data_set.csv_files_dict[table_name];
        int index = 1;
        for (auto& row : data_read) {
            // 处理每一行
        }
        std::cout << std::format("{} load complete", table_name) << std::endl;
    }
    else {
        std::cout << std::format("{} not found", table_name) << std::endl;
    }
}

void PreProcessing::AdvancedPreprocessing::job_resource_analysis(DataSet& data_set) {
    // 1. 统计所有医生的技能分布数量
    for (auto& [k_res, v_res] : data_set.resources) {
        // 合并该医生的所有标签并去重
        for (auto& tag : v_res.all_tags) {
            data_set.skill_holder_count[tag]++;
        }
    }

    for (auto& [k_job,v_job] : data_set.jobs) {
        for (auto& [k_job_skill,v_job_skill] : v_job.resource_skill_map) {
            for (auto& [k_res, v_res] : data_set.resources) {
                auto if_match = match_check(k_job_skill, v_res);
                if (if_match) {
                    v_job.resource_pool[k_job_skill].emplace_back(k_res);
                }
            }
            // 更新最小、最大的资源池数量
            int current_size = static_cast<int>(v_job.resource_pool[k_job_skill].size());

            v_job.min_res_pool_size = std::min(v_job.min_res_pool_size, current_size);
            v_job.max_res_pool_size = std::max(v_job.max_res_pool_size, current_size);
        }

        // 计算技能稀缺度：基于技能持有者总数
        double scarcity_num = 999.0;
        for (auto& [k_skill_vec, need_num] : v_job.resource_skill_map) {
            for (auto& skill : k_skill_vec) {
                scarcity_num = std::min<double>(scarcity_num, data_set.skill_holder_count[skill]);
            }
        }
        v_job.skill_scarcity -= scarcity_num / 100;
    }
}

void PreProcessing::RuleAnalysis::avoided_analysis(
    const DataReader& reader, DataSet& data_set) {
    const auto avoided_rules = reader.data_set.rules_dict.find("Avoided");
    if (avoided_rules == reader.data_set.rules_dict.end()) {
        return;
    }
    for (const auto& rule : avoided_rules->second) {
        if (rule.at("is_enforced") != "1") {
            continue;
        }
        const auto& rule_id = rule.at("rule_id");
        const auto& target = rule.at("target_shift");
        const auto& physician = rule.at("target_tag_or_physician");
        if (!data_set.resources.contains(physician)) {
            std::cout << std::format("[rule] {} skipped: physician '{}' not found", rule_id, physician) << std::endl;
            continue;
        }
        // An original instance ID matches every skill subtask produced by DR1.
        const bool instance_target = std::ranges::any_of(data_set.jobs, [&](const auto& entry) {
            const auto return_value = entry.second.original_id == target || entry.second.id == target;
            return return_value;
        });
        size_t matched = 0;
        size_t removed = 0;
        for (auto& [job_id, job] : data_set.jobs) {
            bool matches = false;
            if (instance_target) {
                matches = job.original_id == target || job.id == target;
            }
            else {
                matches = !target.empty() && job.project_id == target;
            }
            if (!matches) {
                continue;
            }
            ++matched;
            for (auto& [skill, pool] : job.resource_pool) {
                removed += std::erase(pool, physician);
            }
        }
        std::string status = "skipped";
        if (matched > 0) {
            status = "applied";
        }
        std::cout << std::format("[rule] {} {}: target '{}', {} jobs, {} candidates removed",
            rule_id, status, target, matched, removed) << std::endl;
    }

    // Subsequent rankings must see the filtered pools, including empty pools.
    for (auto& [job_id, job] : data_set.jobs) {
        job.min_res_pool_size = 0;
        if (!job.resource_pool.empty()) {
            job.min_res_pool_size = static_cast<int>(job.resource_pool.begin()->second.size());
        }
        job.max_res_pool_size = 0;
        for (const auto& [skill, pool] : job.resource_pool) {
            const int size = static_cast<int>(pool.size());
            job.min_res_pool_size = std::min(job.min_res_pool_size, size);
            job.max_res_pool_size = std::max(job.max_res_pool_size, size);
        }
    }
}

void PreProcessing::AdvancedPreprocessing::job_analysis(DataSet& data_set) {
    auto& jobs = data_set.jobs;
    // 输出日期覆盖所有原成员，包括跨周组合的后继日期。
    std::set<std::string> dates;
    for (const auto& [id, job] : data_set.original_jobs) {
        dates.insert(job.date_time_str);
    }
    if (!dates.empty()) {
        data_set.scheduling_horizon.assign(dates.begin(), dates.end());
    }
    double total_training_efficiency = 0.0;
    // 第一遍：按类型和日期归类，并构建 job_dict 的月、周层级
    for (auto& [k_job, v_job] : jobs) {
        data_set.job_week[v_job.week_id][v_job.type].emplace_back(k_job);
        auto date = v_job.date_time_str;
        if (v_job.type == "M") {
            data_set.monthly_job_date[date].push_back(k_job);
            data_set.monthly_job.push_back(k_job);
            data_set.job_dict[date][k_job];
            for (auto& [res_skill,res_label] : v_job.resource_skill_label) {
                if (res_label == "MP") {
                    data_set.total_workload += v_job.workload * v_job.resource_skill_map[res_skill];
                }
            }
        }
        else if (v_job.type == "W") {
            data_set.weekly_job_date[date].push_back(k_job);
            data_set.weekly_job.push_back(k_job);
            std::string month_id;
            for (auto& [k_job1, v_job1] : jobs) {
                if (v_job1.type == "M" && v_job1.original_id == v_job.monthly_project_id) {
                    month_id = v_job1.id;
                    break;
                }
            }
            if (!month_id.empty()) {
                data_set.job_dict[date][month_id][k_job];
            }
            for (auto& [res_skill,res_label] : v_job.resource_skill_label) {
                if (res_label == "PP") {
                    data_set.total_workload += v_job.workload * v_job.resource_skill_map[res_skill];
                }
            }
        }
        else if (v_job.type == "D") {
            data_set.daily_job_date[date].push_back(k_job);
            data_set.daily_job.push_back(k_job);
            for (auto& [res_skill,res_label] : v_job.resource_skill_label) {
                if (res_label == "SP") {
                    data_set.total_workload += v_job.workload * v_job.resource_skill_map[res_skill];
                }
            }
            total_training_efficiency += v_job.training_efficiency;
        }
    }

    data_set.total_training_efficiency = total_training_efficiency;
    // 第二遍：处理日任务，插入到对应的周任务下
    for (auto& [k_job, v_job] : jobs) {
        if (v_job.type != "D") {
            continue;
        }
        auto date = v_job.date_time_str;

        std::string week_project_id;
        std::string month_project_id;

        for (auto& [k_job1, v_job1] : jobs) {
            if (v_job1.type == "W" && v_job1.original_id == v_job.weekly_project_id) {
                week_project_id = v_job1.id;
                for (auto& [k_job2, v_job2] : jobs) {
                    if (v_job2.type == "M" && v_job2.original_id == v_job1.monthly_project_id) {
                        month_project_id = v_job2.id;
                        break;
                    }
                }
                break;
            }
        }
        data_set.job_dict[date][month_project_id][week_project_id].push_back(k_job);
    }

    // 单独排月任务
    // 按照负荷量从大到小排序，从大到小用 >，从小到大用 <
    data_set.monthly_job_sorted_by_workload = data_set.monthly_job;
    std::ranges::sort(data_set.monthly_job_sorted_by_workload, [&](const std::string& k1, const std::string& k2) {
        const auto return_value = jobs[k1].workload > jobs[k2].workload;
        return return_value;
    });
    // 按照总稀缺性从大到小排序
    data_set.monthly_job_sorted_by_scarcity = data_set.monthly_job;
    std::ranges::sort(data_set.monthly_job_sorted_by_scarcity, [&](const std::string& k1, const std::string& k2) {
        const auto return_value = jobs[k1].skill_scarcity > jobs[k2].skill_scarcity;
        return return_value;
    });
    // 按照可用资源数量从小到大排序
    data_set.monthly_job_sorted_by_pool = data_set.monthly_job;
    std::ranges::sort(data_set.monthly_job_sorted_by_pool, [&](const std::string& k1, const std::string& k2) {
        const auto return_value = jobs[k1].min_res_pool_size < jobs[k2].min_res_pool_size;
        return return_value;
    });
    // 按照综合指标排序
    data_set.monthly_job_comprehensive_ranking = data_set.monthly_job;
    std::ranges::sort(data_set.monthly_job_comprehensive_ranking, [&](const std::string& a, const std::string& b) {
        // 1. 开始date升序
        if (jobs[a].date_time_str != jobs[b].date_time_str) {
            const auto return_value = jobs[a].date_time_str < jobs[b].date_time_str;
            return return_value;
        }
        // 2. 技能稀缺度降序（越稀缺越先排）
        if (jobs[a].skill_scarcity != jobs[b].skill_scarcity) {
            const auto return_value = jobs[a].skill_scarcity > jobs[b].skill_scarcity;
            return return_value;
        }
        // 3. 任务索引升序
        const auto return_value = jobs[a].index < jobs[b].index;
        return return_value;
    });

    // 单独排周任务
    data_set.weekly_job_sorted_by_workload = data_set.weekly_job;
    std::ranges::sort(data_set.weekly_job_sorted_by_workload, [&](const std::string& k1, const std::string& k2) {
        const auto return_value = jobs[k1].workload > jobs[k2].workload;
        return return_value;
    });
    data_set.weekly_job_sorted_by_scarcity = data_set.weekly_job;
    std::ranges::sort(data_set.weekly_job_sorted_by_scarcity, [&](const std::string& k1, const std::string& k2) {
        const auto return_value = jobs[k1].skill_scarcity > jobs[k2].skill_scarcity;
        return return_value;
    });

    // 单独排日任务
    data_set.daily_job_sorted_by_training = data_set.daily_job;
    std::ranges::sort(data_set.daily_job_sorted_by_training, [&](const std::string& k1, const std::string& k2) {
        const auto return_value = jobs[k1].training_efficiency > jobs[k2].training_efficiency;
        return return_value;
    });
    data_set.daily_job_sorted_by_workload = data_set.daily_job;
    std::ranges::sort(data_set.daily_job_sorted_by_workload, [&](const std::string& k1, const std::string& k2) {
        const auto return_value = jobs[k1].workload > jobs[k2].workload;
        return return_value;
    });
    data_set.daily_job_sorted_by_scarcity = data_set.daily_job;
    std::ranges::sort(data_set.daily_job_sorted_by_scarcity, [&](const std::string& k1, const std::string& k2) {
        const auto return_value = jobs[k1].skill_scarcity > jobs[k2].skill_scarcity;
        return return_value;
    });
}

void PreProcessing::AdvancedPreprocessing::resource_analysis(DataSet& data_set) {
    for (auto& [k_res, v_res] : data_set.resources) {
        // 1. 按照技能标签分类：如果医生具备某标签，则将其加入该标签的医生列表中
        for (auto& tag : v_res.all_tags) {
            data_set.resource_skill_structure[tag].push_back(k_res);
        }

        // 2. 按照日期分类：基于时间戳分类每天可用的医生
        // 使用 set 去重，避免因时间窗重叠导致同一医生在同一天被重复添加
        std::set<std::string> unique_dates(v_res.interval_date.begin(), v_res.interval_date.end());
        for (auto& date : unique_dates) {
            data_set.resource_date_structure[date].push_back(k_res);
        }

        // 3. 按照假期分类：基于时间戳分类每天休假的医生
        std::set<std::string> unique_holiday_dates(v_res.holiday_intervals_date.begin(), v_res.holiday_intervals_date.end());
        for (auto& date : unique_holiday_dates) {
            data_set.resource_holiday_date_structure[date].push_back(k_res);
        }
    }

    // 以医生最稀有标签的持有人数作为 scarcity，人数越少，医生越稀有。
    // 此值是静态供给数量，不是稀缺程度的正向分数，也不包含剩余任务或动态时间窗。
    for (auto& [k_res, v_res] : data_set.resources) {
        int min_count = std::numeric_limits<int>::max(); // 初始化为一个极大值
        for (auto& tag : v_res.all_tags) {
            // 获取拥有该标签的总资源数量
            int count = static_cast<int>(data_set.resource_skill_structure[tag].size());
            if (count < min_count) {
                min_count = count;
            }
        }
        // 缓存最小持有人数，供分支评分、松弛估计和周日贪婪排序复用。
        v_res.scarcity = min_count;
    }

    data_set.STR_vec = data_set.resource_skill_structure["Resident_(Standardized_Training)"];
}

void PreProcessing::AdvancedPreprocessing::holiday_analysis(DataSet& data_set) {
    double total = 0.0;

    for (auto& [job_id, job] : data_set.jobs) {
        for (auto& [skills, pool] : job.resource_pool) {
            // 分母与实际占用采用同一判定，普通月层 PP/SP 和周层 SP 不产生占用。
            if (!CommonUtils::occupies_time(job, job.resource_skill_label.at(skills))) {
                continue;
            }
            // 该槽位的需求人数
            auto num_it = job.resource_skill_map.find(skills);
            if (num_it == job.resource_skill_map.end()) {
                continue;
            }
            int need_num = num_it->second;
            if (need_num <= 0) {
                continue;
            }

            // 计算每个候选医生与该任务时段的假期重叠总时长（小时）
            std::vector<double> overlaps;
            overlaps.reserve(pool.size());
            for (const auto& res_id : pool) {
                auto res_it = data_set.resources.find(res_id);
                if (res_it == data_set.resources.end()) {
                    continue;
                }
                double res_total_hours = 0.0;
                for (const auto& h_int : res_it->second.holiday_intervals) {
                    if (h_int.size() < 2) {
                        continue;
                    }
                    int ov_begin = std::max(job.begin_time_int, h_int[0]);
                    int ov_end = std::min(job.end_time_int, h_int[1]);
                    if (ov_begin < ov_end) {
                        // 时间戳单位为秒，转换为小时
                        res_total_hours += static_cast<double>(ov_end - ov_begin) / 3600.0;
                    }
                }
                overlaps.push_back(res_total_hours);
            }

            if (overlaps.empty()) {
                continue;
            }

            // 取前 need_num 个最大值之和，作为该槽位的严格上界
            std::sort(overlaps.begin(), overlaps.end(), std::greater<double>());
            int take = std::min(need_num, static_cast<int>(overlaps.size()));
            for (int i = 0; i < take; ++i) {
                total += overlaps[i];
            }
        }
    }

    data_set.total_achievable_holiday_hours = total;
    std::cout << std::format(
        "[Info] Total achievable holiday hours: {:.4f}", total
    ) << std::endl;
}

bool PreProcessing::AdvancedPreprocessing::match_check(const std::vector<std::string>& skills_vec, Resource& res) {
    for (const auto& skills_str : skills_vec) {
        bool covered = false;
        for (const auto& tag : res.all_tags) {
            if (skills_str == tag) {
                covered = true;
                break;
            }
        }
        if (!covered) {
            return false; // 有一个技能未被覆盖
        }
    }
    return true;
}

std::vector<std::string> PreProcessing::CommonUtils::string_split(const std::string& str, char split) {
    std::vector<std::string> res = {};
    if (!str.empty()) {
        std::string strs = str;
        if (strs.back() != split) {
            strs += split;
        }
        size_t pos = strs.find(split);
        while (pos != strs.npos) {
            std::string temp = strs.substr(0, pos);
            res.push_back(temp);
            strs = strs.substr(pos + 1, strs.size());
            pos = strs.find(split);
        }
    }
    return res;
}

int PreProcessing::CommonUtils::string_to_int(const std::string& str, const std::string& column_name) {
    // strtol 无需异常处理，并保留配置值末尾带注释时的数字前缀解析方式。
    errno = 0;
    char* end = nullptr;
    const long value = std::strtol(str.c_str(), &end, 10);
    if (end == str.c_str() || errno == ERANGE || value < INT_MIN || value > INT_MAX) {
        std::cerr << std::format("[Error] Fail to trans str to int: {}", column_name) << std::endl;
        std::exit(1);
    }
    const auto return_value = static_cast<int>(value);
    return return_value;
}

int PreProcessing::CommonUtils::string_to_timestamp(const std::string& str, std::string standard_time) {
    tm tm = {};
    int year = 0, month = 0, day = 0, hour = 0, minute = 0, second = 0;
    // if (str.find("-") != std::string::npos) {
    //     sscanf(str.c_str(), "%d-%d-%d %d:%d:%d", &year, &month, &day, &hour, &minute, &second);
    // }
    // if (str.find("/") != std::string::npos) {
    //     sscanf(str.c_str(), "%d/%d/%d %d:%d:%d", &year, &month, &day, &hour, &minute, &second);
    // }
    if (str.find("_") != std::string::npos) {
        sscanf(str.c_str(), "%4d%2d%2d_%2d%2d%2d", &year, &month, &day, &hour, &minute, &second);
    }
    tm.tm_year = year - 1900;
    tm.tm_mon = month - 1;
    tm.tm_mday = day;
    tm.tm_hour = std::max(0, hour);
    tm.tm_min = std::max(0, minute);
    tm.tm_sec = std::max(0, second);
    tm.tm_isdst = 0;
    time_t timestamp = mktime(&tm);
    auto time_int = static_cast<int>(timestamp);
    // 如果输入了基准时间，则对原时间进行修正，改为相对时间
    if (!standard_time.empty()) {
        auto std_time_int = string_to_timestamp(standard_time, "");
        if (time_int > std_time_int) {
            time_int -= std_time_int;
        }
        else {
            time_int = 0;
        }
    }
    return time_int;
}

std::vector<std::string> PreProcessing::CommonUtils::get_days_in_interval(const std::string& begin_str, const std::string& end_str) {
    std::vector<std::string> dates;
    if (begin_str.length() < 8 || end_str.length() < 8) {
        return dates;
    }

    // 假设格式为 20260401_080000，前 6 位是年月，后 2 位是天
    std::string year_month = begin_str.substr(0, 6);
    // int start_day = std::stoi(begin_str.substr(6, 2));
    int start_day = CommonUtils::string_to_int(begin_str.substr(0, 6), "start_day");
    // int end_day = std::stoi(end_str.substr(6, 2));
    int end_day = CommonUtils::string_to_int(begin_str.substr(6, 2), "end_day");

    // 假设时间跨度为同一个月。若存在跨月，则需在此补充跨月处理逻辑
    for (int d = start_day; d <= end_day; ++d) {
        char buf[9];
        snprintf(buf, sizeof(buf), "%s%02d", year_month.c_str(), d);
        dates.emplace_back(buf);
    }
    return dates;
}

/**
 * 将已启用的 Association 规则静态转换为月层组合任务。
 *
 * 调用前提：任务、医生和静态资源池已建立，原成员的避让已生效。
 * 数据前提：两个班次的技能、人数和角色逐槽位一致，不再重复校验技能；
 * 仅首成员允许存在下级任务。当前支持两段月任务，不支持跨层组合或重复使用成员。
 *
 * 对每个前置实例，寻找开始不早于其结束、且时间最近的后继实例。
 * DR1 开启时按拆分标签配对子任务，关闭时保留整个多槽位任务。
 * 组合区间从首成员开始延续到后继结束，包含空档；负荷取成员之和。
 * 对应槽位取候选池交集，并要求原始可用时间窗覆盖完整组合区间。
 *
 * 输出：original_jobs 保存组合前快照；jobs 仅保留组合任务及未组合任务；
 * member_to_combined_jobs 支持原实例和 DR1 子任务查询组合决策。
 * 组合任务沿用首成员的层级、日期及周次，下级通过父池记录和统一剩余时间窗取得资格，
 * 输出模块根据 member_job_ids 恢复各成员的原日期与任务标识。
 *
 * 周期末无合法后继时记录边界并保留原任务；缺失规则对象、后继有下级、
 * 成员重复组合、结构缺失或组合候选不足时抛出异常，不静默放宽约束。
 */
void PreProcessing::RuleAnalysis::association_analysis(const DataReader& reader, DataSet& data) {
    // 即使没有衔接规则也保留快照，供统一的日期统计和后续原任务查询使用。
    data.original_jobs = data.jobs;
    data.member_to_combined_jobs.clear();
    const auto rules = reader.data_set.rules_dict.find("Association");
    if (rules == reader.data_set.rules_dict.end()) {
        return;
    }
    std::set<std::string> consumed;
    auto resolve = [&](const std::string& target) {
        // 优先匹配实例或子任务 ID；否则按任务族展开，并按原实例聚合 DR1 子任务。
        map_vec instances;
        bool exact = std::ranges::any_of(data.original_jobs, [&](const auto& item) {
            const auto return_value = item.second.original_id == target || item.first == target;
            return return_value;
        });
        for (const auto& [id, job] : data.original_jobs) {
            bool matches = job.project_id == target;
            if (exact) {
                matches = job.original_id == target || id == target;
            }
            if (matches) {
                instances[job.original_id].push_back(id);
            }
        }
        return instances;
    };
    for (const auto& rule : rules->second) {
        if (rule.at("is_enforced") != "1") {
            continue;
        }
        const auto targets = resolve(rule.at("target_shift"));
        const auto successors = resolve(rule.at("associate_shift"));
        if (targets.empty() || successors.empty()) {
            throw std::runtime_error("Association target missing: " + rule.at("rule_id"));
        }
        size_t pairs = 0;
        for (const auto& [instance, members] : targets) {
            const auto& first = data.original_jobs.at(members.front());
            // 先按时间选最近后继，随后用 consumed 检查一一对应，禁止重复占用后继。
            const std::vector<std::string>* next = nullptr;
            for (const auto& [other, ids] : successors) {
                const auto& candidate = data.original_jobs.at(ids.front());
                if (candidate.begin_time_int >= first.end_time_int &&
                    (!next || candidate.begin_time_int < data.original_jobs.at(next->front()).begin_time_int)) {
                    next = &ids;
                }
            }
            if (!next) {
                std::cout << "[rule] " << rule.at("rule_id") << " boundary: no successor for " << instance << std::endl;
                continue;
            }
            const auto& last = data.original_jobs.at(next->front());
            if (first.type != "M" || last.type != "M") {
                throw std::runtime_error("Association combination currently requires monthly shifts: " + instance);
            }
            // 技能、人数和角色的一致性由数据生成保证。仅检查组合结构。
            if (members.size() != next->size()) {
                throw std::runtime_error("Association slot structure differs: " + instance);
            }
            for (const auto& [id, child] : data.original_jobs) {
                if ((child.type == "W" || child.type == "D") && child.monthly_project_id == last.original_id) {
                    throw std::runtime_error("Association successor has children: " + last.original_id);
                }
            }
            std::vector<std::pair<std::string, std::string>> slot_pairs;
            for (const auto& id : members) {
                const auto& a = data.original_jobs.at(id);
                auto it = std::ranges::find_if(*next, [&](const auto& bid) {
                    const auto return_value = data.original_jobs.at(bid).label == a.label;
                    return return_value;
                });
                if (it == next->end()) {
                    throw std::runtime_error("Association corresponding slot missing: " + id);
                }
                if (consumed.contains(id) || consumed.contains(*it)) {
                    throw std::runtime_error("Association member reused: " + id);
                }
                slot_pairs.emplace_back(id, *it);
            }
            for (const auto& [aid, bid] : slot_pairs) {
                const auto& a = data.original_jobs.at(aid);
                const auto& b = data.original_jobs.at(bid);
                // 保留首成员的 original_id 和层级字段，避免混淆 DR1 来源与组合成员。
                Job combined = a;
                combined.id = aid + "__LINK__" + bid;
                combined.is_combined = true;
                combined.member_job_ids = {aid, bid};
                combined.end_time_int = b.end_time_int;
                combined.end_time_str = b.end_time_str;
                combined.duration = combined.end_time_int - combined.begin_time_int;
                combined.workload = a.workload + b.workload;
                combined.training_efficiency = a.training_efficiency + b.training_efficiency;
                combined.min_res_pool_size = 0;
                combined.max_res_pool_size = 0;
                bool initial = true;
                for (auto& [skill, pool] : combined.resource_pool) {
                    // 避让已作用于各成员池；交集及全跨度可用性筛选共同确定组合候选。
                    const auto& second_pool = b.resource_pool.at(skill);
                    std::erase_if(pool, [&](const auto& doctor) {
                        if (std::ranges::find(second_pool, doctor) == second_pool.end()) {
                            return true;
                        }
                        const auto& intervals = data.resources.at(doctor).intervals;
                        const bool available = std::ranges::any_of(intervals, [&](const auto& iv) {
                            const bool covered = iv[0] <= combined.begin_time_int && combined.end_time_int <= iv[1];
                            return covered;
                        });
                        const bool unavailable = !available;
                        return unavailable;
                    });
                    const int size = static_cast<int>(pool.size());
                    if (initial) {
                        combined.min_res_pool_size = size;
                    }
                    else {
                        combined.min_res_pool_size = std::min(combined.min_res_pool_size, size);
                    }
                    combined.max_res_pool_size = std::max(combined.max_res_pool_size, size);
                    initial = false;
                    if (size < combined.resource_skill_map.at(skill)) {
                        throw std::runtime_error("Association combined pool insufficient: " + combined.id);
                    }
                }
                for (const auto& member : combined.member_job_ids) {
                    // 从搜索任务集移除原成员，但保留快照及实例/子任务双重查询入口。
                    consumed.insert(member);
                    data.jobs.erase(member);
                    data.member_to_combined_jobs[member].push_back(combined.id);
                    const auto& original_id = data.original_jobs.at(member).original_id;
                    if (original_id != member) {
                        data.member_to_combined_jobs[original_id].push_back(combined.id);
                    }
                }
                if (!data.jobs.emplace(combined.id, combined).second) {
                    throw std::runtime_error("Association combined ID duplicate: " + combined.id);
                }
            }
            ++pairs;
        }
        std::cout << "[rule] " << rule.at("rule_id") << " applied: " << pairs << " instance pairs combined" << std::endl;
    }
}

// 负荷由层级匹配的主职责产生，人员池成员不因登记而增加负荷。
bool PreProcessing::CommonUtils::is_primary_role(const Job& job, const std::string& role) {
    const bool primary = (job.type == "M" && role == "MP") ||
                         (job.type == "W" && role == "PP") ||
                         (job.type == "D" && role == "SP");
    return primary;
}

bool PreProcessing::CommonUtils::occupies_time(const Job& job, const std::string& role) {
    if (job.is_combined || (job.type == "M" && job.project_id.ends_with("_A"))) {
        return true;
    }
    const bool occupied = is_primary_role(job, role);
    return occupied;
}
