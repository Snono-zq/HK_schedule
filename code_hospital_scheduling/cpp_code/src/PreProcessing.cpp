#include "PreProcessing.h"

void PreProcessing::main_preprocessing(DataReader& reader) {
    std::cout << std::format("[Info] Start Model: Pre_processing") << std::endl;
    // 基本预处理，将数据表格做初步转换，填入任务和资源类对应的属性
    JobPreprocessing::job_preprocessing(reader, data_set);
    ResourcePreprocessing::resource_preprocessing(reader, data_set);

    // 高级预处理
    // 进行值域缩减，静态筛选出匹配的资源池（第一次筛选）
    AdvancedPreprocessing::job_resource_analysis(data_set);
    // 按照多个标准分别统计任务，并分类
    AdvancedPreprocessing::job_analysis(data_set);
    // 资源分类
    AdvancedPreprocessing::resource_analysis(data_set);
    // 假期信息处理
    AdvancedPreprocessing::holiday_analysis(data_set);
    // 根据特殊约束更新任务、资源状态
    RulePreprocessing::rule_analysis(reader, data_set);

    std::cout << std::format("[Info] Finish Model: Pre_processing\n") << std::endl;
}

// 初始化拆分任务，只填充单组需求的新字段。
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
    // 新字段仅表示拆分后的一组需求，禁止继续使用未拆分输入。
    if (reader.data_set.global_parameter_dict["domain_reduction_1_on"] != "1") {
        std::cout << "[Error] New job fields require domain_reduction_1_on=1" << std::endl;
        std::exit(1);
    }

    // ==== 主循环逻辑 ====
    for (auto& row : data_read) {
        auto skill_items = ToolUtils::string_split(row.at("res_skill"), ';');
        auto num_items = ToolUtils::string_split(row.at("res_num"), ';');
        auto label_items = ToolUtils::string_split(row.at("res_label"), ';');

        // 记录原始任务信息
        Job original_single_job;
        original_single_job.id = row.at("id");
        original_single_job.layer_type = row.at("type");
        original_single_job.class_id = row.at("project_id");
        data_set.original_jobs[original_single_job.id] = original_single_job;

        // 如果是补班次，则在特殊规则中处理
        if (original_single_job.class_id.ends_with("_A")) {
            if (!data_set.append_job_info.contains(original_single_job.class_id)) {
                auto begin_str = ToolUtils::string_split(row.at("begin_time"), '_')[1];
                auto end_str = ToolUtils::string_split(row.at("end_time"), '_')[1];
                int hour, minute, second;
                sscanf(begin_str.c_str(), "%2d%2d%2d", &hour, &minute, &second);
                int begin_int = hour * 3600 + minute * 60 + second;
                sscanf(end_str.c_str(), "%2d%2d%2d", &hour, &minute, &second);
                int end_int = hour * 3600 + minute * 60 + second;
                if (end_int < begin_int) {
                    end_int += 86400; //补一天
                }
                begin_int -= 8 * 3600;
                end_int -= 8 * 3600;
                data_set.append_job_info[original_single_job.class_id] = {begin_int, end_int};
            }
            continue;
        }
        // 记录拆分后的任务信息
        auto number = num_items.cbegin();
        auto resource_label = label_items.cbegin();
        for (const auto& label : skill_items) {
            const auto& num_item = *number++;
            const auto& label_item = *resource_label++;
            std::vector<std::string> info_tmp = {label, num_item, label_item};
            original_single_job.resource_info_vec.emplace_back(info_tmp);

            Job single_job;
            // 唯一标识
            single_job.id = std::format("{}_{}", row.at("id"), label);
            single_job.skill_label = label;
            original_single_job.job_class.emplace_back(single_job.id);
            single_job.index = index;

            // 解析技能与需求数
            std::vector<std::string> skills;
            for (const auto& skill_tag : ToolUtils::string_split(label, '/')) {
                auto sub_skill = ToolUtils::string_split(skill_tag, ':');
                if (sub_skill.size() > 1) {
                    skills.emplace_back(sub_skill[1]);
                }
            }
            single_job.skill_scarcity = static_cast<double>(skills.size());

            single_job.resource_skill = skills;
            single_job.resource_num = ToolUtils::string_to_int(num_item, "res_num");
            single_job.resource_label = label_item;

            original_single_job.resource_num_map[single_job.skill_label] = single_job.resource_num;

            // 设置基础属性
            single_job.project_id = row.at("id");
            single_job.monthly_project_id = row.at("monthly_project_id");
            single_job.weekly_project_id = row.at("weekly_project_id");
            single_job.class_id = row.at("project_id");

            single_job.layer_type = row.at("type");
            // 实职责占用医生时间，其他职责仅登记人员池。
            single_job.type_label = "virtual";
            if ((single_job.layer_type == "M" && single_job.resource_label == "MP") ||
                (single_job.layer_type == "W" && single_job.resource_label == "PP") ||
                (single_job.layer_type == "D" && single_job.resource_label == "SP")) {
                single_job.type_label = "real";
            }
            single_job.duty_model = row.at("duty_model");
            single_job.begin_time_str = row.at("begin_time");
            single_job.begin_time_int = ToolUtils::string_to_timestamp(single_job.begin_time_str);
            single_job.end_time_str = row.at("end_time");
            single_job.end_time_int = ToolUtils::string_to_timestamp(single_job.end_time_str);
            single_job.duration = single_job.end_time_int - single_job.begin_time_int;
            single_job.date_time_str = ToolUtils::string_split(single_job.begin_time_str, '_')[0];
            single_job.workload = std::stod(row.at("workload"));
            single_job.training_efficiency = std::stod(row.at("training_efficiency"));
            single_job.upper_job = row.at("upper_shift");
            single_job.week_id = row.at("week_id");

            // 存储
            data_set.jobs[single_job.id] = single_job;
            index++;
        }

        // 存储原任务信息
        data_set.original_jobs[original_single_job.id] = original_single_job;
        index_row++;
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
        single_resource.identity = ToolUtils::string_split(row["identity"], '/');
        single_resource.role = ToolUtils::string_split(row["role"], '/');
        single_resource.title = ToolUtils::string_split(row["title"], '/');
        single_resource.position = ToolUtils::string_split(row["position"], '/');
        single_resource.department = ToolUtils::string_split(row["department"], '/');
        single_resource.all_tags.insert(single_resource.all_tags.end(), single_resource.identity.begin(), single_resource.identity.end());
        single_resource.all_tags.insert(single_resource.all_tags.end(), single_resource.role.begin(), single_resource.role.end());
        single_resource.all_tags.insert(single_resource.all_tags.end(), single_resource.title.begin(), single_resource.title.end());
        single_resource.all_tags.insert(single_resource.all_tags.end(), single_resource.position.begin(), single_resource.position.end());
        single_resource.all_tags.insert(single_resource.all_tags.end(), single_resource.department.begin(), single_resource.department.end());
        // 处理可用时间窗
        auto segments = ToolUtils::string_split(row["free_intervals"], '/');
        for (auto& seg : segments) {
            // 2. 按 '-' 分割起始时间和结束时间
            auto times = ToolUtils::string_split(seg, '-');
            int begin_ts = ToolUtils::string_to_timestamp(times[0]);
            int end_ts = ToolUtils::string_to_timestamp(times[1]);
            single_resource.intervals.push_back({begin_ts, end_ts});
            auto days = ToolUtils::get_days_in_interval(times[0], times[1]);
            single_resource.interval_date.insert(single_resource.interval_date.end(), days.begin(), days.end());
        }
        auto holiday_segments = ToolUtils::string_split(row["holiday_intervals"], '/');
        for (auto& seg : holiday_segments) {
            // 2. 按 '-' 分割起始时间和结束时间
            auto times = ToolUtils::string_split(seg, '-');
            int begin_ts = ToolUtils::string_to_timestamp(times[0]);
            int end_ts = ToolUtils::string_to_timestamp(times[1]);
            single_resource.holiday_intervals.push_back({begin_ts, end_ts});
            auto days = ToolUtils::get_days_in_interval(times[0], times[1]);
            single_resource.holiday_intervals_date.insert(single_resource.holiday_intervals_date.end(), days.begin(), days.end());
        }
        data_set.resources[single_resource.id] = single_resource;
        index++;
    }
    std::cout << std::format("[Info] File load successfully: {}, item number: {}", table_name, index - 1) << std::endl;
}

void PreProcessing::RulePreprocessing::rule_analysis(DataReader& reader, DataSet& data_set) {
    std::string table_name = "rules";
    if (!reader.data_set.csv_files_dict.contains(table_name)) {
        std::cout << std::format("[Info] File not found: {}", table_name) << std::endl;
        return;
    }
    auto& data_read = reader.data_set.csv_files_dict[table_name];
    for (auto& row : data_read) {
        if (row["is_enforced"] == "0") {
            continue;
        }
        auto rule_type = row["rule_type"];
        // 约束1，人员指定
        if (rule_type == "Mandatory") {
            load_rule_mandatory(row, data_set);
        }
        // 约束2，人员避让
        else if (rule_type == "Avoided") {
            load_rule_avoided(row, data_set);
        }
        // 约束3，班次衔接
        else if (rule_type == "Association") {
            load_rule_association(row, data_set);
        }
        // 约束4，班次模式
        else if (rule_type == "DutyPattern") {
            load_rule_duty_pattern(row, data_set);
        }
        // 约束5，班次间隔
        else if (rule_type == "ShiftInterval") {
            load_rule_shift_interval(row, data_set);
        }
        // 约束6，工作量限制
        else if (rule_type == "WorkloadLimit") {
            load_rule_workload_limit(row, data_set);
        }
        // 约束7，职级平衡
        else if (rule_type == "RankBalance") {
            load_rule_rank_balance(row, data_set);
        }
    }
}


void PreProcessing::RulePreprocessing::load_rule_mandatory(map_str& info, DataSet& data_set) {
    // 原任务实例id
    auto& job_id = info.at("target_shift");
    auto& res_id = info.at("target_tag_or_physician");
    // 找出下属实班次
    for (auto& sub_job_id : data_set.original_jobs[job_id].job_class) {
        auto& sub_job_info = data_set.jobs[sub_job_id];
        if (sub_job_info.type_label == "real") {
            sub_job_info.resource_pool_vec = {res_id};
            break;
        }
    }
}


void PreProcessing::RulePreprocessing::load_rule_association(map_str& info, DataSet& data_set) {
    auto& class_id = info.at("target_shift"); // 原班次类id
    auto& class_a_id = info.at("associate_shift"); // 补班次类id

    // 遍历所有该类班次下的所有实班次，为其增加补班
    std::vector<std::string> job_id_vec = {};
    for (auto& [job_id, job_info] : data_set.jobs) {
        if (job_info.class_id == class_id) {
            job_id_vec.emplace_back(job_id);
            if (data_set.job_structure.contains(job_info.project_id)) {
                for (auto& sub_job_id : data_set.job_structure.at(job_info.project_id)) {
                    job_id_vec.emplace_back(sub_job_id);
                }
            }
        }
    }

    // 搜索对应的补班次
    if (data_set.append_job_info.contains(class_a_id)) {
        int standard_begin = data_set.append_job_info.at(class_a_id)[0];
        int standard_end = data_set.append_job_info.at(class_a_id)[1];
        for (auto& job_id : job_id_vec) {
            // 计算基准时间段需要推迟的最小天数
            int delay_days = std::max(0, (data_set.jobs[job_id].end_time_int - standard_begin + 86399) / 86400);
            // 更新附加任务的时间段
            data_set.jobs[job_id].append_begin_time_int = standard_begin + delay_days * 86400;
            data_set.jobs[job_id].append_end_time_int = standard_end + delay_days * 86400;
        }
    }
}

void PreProcessing::RulePreprocessing::load_rule_duty_pattern(map_str& info, DataSet& data_set) {
    auto& class_id = info.at("target_shift");
    auto& mode_type = info.at("value_param");

    std::vector<std::string> job_id_vec = {}; // 获取类内月实班次任务id
    std::vector<std::string> res_id_vec = {}; // 获取所有满足条件的医生
    for (auto& [job_id, job_info] : data_set.jobs) {
        if (job_info.class_id == class_id) {
            job_id_vec.emplace_back(job_id);
        }
        if (res_id_vec.empty()) {
            res_id_vec = job_info.resource_pool_vec;
        }
    }

    // 任务按照开始时间升序排列
    std::sort(job_id_vec.begin(), job_id_vec.end(), [&](const auto& a, const auto& b) {
        return data_set.jobs.at(a).begin_time_int < data_set.jobs.at(b).begin_time_int;
    });


    // 初始化各医生承担的任务数量
    std::map<std::string, int> job_count_vec = {};

    for (auto& res_id : res_id_vec) {
        job_count_vec[res_id] = 0;
    }

    // 根据模式搜索可行的医生顺序（主要是为了避开F假期）
    std::map<std::string, int> job_res_index_vec = {};
    std::map<std::string, std::string> job_res_map = {};

    int job_num = static_cast<int>(job_id_vec.size());
    int res_num = static_cast<int>(res_id_vec.size());
    int used_res_num = std::min(job_num, res_num);
    int base = job_num / res_num;
    int remainder = job_num % res_num;

    // 初始化医生排列顺序
    std::vector<int> res_order_vec = {};
    for (int i = 0; i < res_num; ++i) {
        res_order_vec.emplace_back(i);
    }
    // 初始化额外任务的分配位置
    std::vector<int> extra_vec(res_num, 0);
    for (int i = 0; i < remainder; ++i) {
        extra_vec[i] = 1;
    }

    auto ff = [&](const std::string& job_id, const std::string& res_id) -> bool {
        auto& job_info = data_set.jobs.at(job_id);
        auto& res_info = data_set.resources.at(res_id);

        for (auto& interval : res_info.intervals) {
            if (job_info.begin_time_int >= interval[0] && job_info.end_time_int <= interval[1]) {
                return true;
            }
        }
        return false;
    };

    // 根据模式搜索可行的医生顺序（主要是为了避开F假期）
    bool feasible = false;
    while (true) {
        // 1. 更新各医生承担的任务数量
        for (int i = 0; i < res_num; ++i) {
            job_count_vec[res_id_vec[res_order_vec[i]]] = base + extra_vec[i];
        }

        // 2. 根据当前医生顺序生成任务与医生的对应关系
        if (mode_type == "CDP") {
            int job_index = 0;
            for (int i = 0; i < used_res_num; ++i) {
                auto& res_id = res_id_vec[res_order_vec[i]];
                for (int j = 0; j < job_count_vec.at(res_id); ++j) {
                    job_res_index_vec[job_id_vec[job_index]] = res_order_vec[i];
                    ++job_index;
                }
            }
        }
        else if (mode_type == "DDP") {
            for (int i = 0; i < job_num; ++i) {
                job_res_index_vec[job_id_vec[i]] = res_order_vec[i % res_num];
            }
        }

        // 3. 检验当前任务与医生对应关系的时间窗可行性
        feasible = true;
        for (auto& job_id : job_id_vec) {
            if (!ff(job_id, res_id_vec[job_res_index_vec.at(job_id)])) {
                feasible = false;
                break;
            }
        }

        // 4. 全部任务可行，绑定任务与医生
        if (feasible) {
            for (auto& job_id : job_id_vec) {
                job_res_map[job_id] = res_id_vec[job_res_index_vec.at(job_id)];
            }
            break;
        }

        // 5. CDP模式下调整额外任务的分配位置
        if (mode_type == "CDP") {
            if (std::prev_permutation(extra_vec.begin(),
                                      extra_vec.begin() + used_res_num)) {
                continue;
            }
        }

        // 6. 跳过未参与值班的医生之间的无效排列
        std::reverse(res_order_vec.begin() + used_res_num, res_order_vec.end());

        // 7. 生成新的医生顺序
        if (!std::next_permutation(res_order_vec.begin(), res_order_vec.end())) {
            break;
        }
    }

    if (feasible) {
        for (auto& [job_id,res_id] : job_res_map) {
            data_set.jobs[job_id].resource_pool_vec = {res_id};
        }
    }
    else {
        std::cout << std::format("No feasible resource sequence for {}:{}", class_id, mode_type) << std::endl;
    }
}

void PreProcessing::RulePreprocessing::load_rule_avoided(map_str& info, DataSet& data_set) {
    // 原任务实例id
    auto& job_id = info.at("target_shift");
    auto& res_id = info.at("target_tag_or_physician");
    // 找出下属实班次
    for (auto& sub_job_id : data_set.original_jobs[job_id].job_class) {
        auto& sub_job_info = data_set.jobs[sub_job_id];
        if (sub_job_info.type_label == "real") {
            std::erase(sub_job_info.resource_pool_vec, res_id);
            break;
        }
    }
}

void PreProcessing::RulePreprocessing::load_rule_shift_interval(map_str& info, DataSet& data_set) {
    auto& job_id = info.at("target_shift");
    auto& res_id = info.at("target_tag_or_physician");
    auto& num = info.at("value_param");

    // 专用的时间窗初始化
    data_set.resources[res_id].intervals_class[job_id] = data_set.resources[res_id].intervals;
    data_set.resources[res_id].intervals_offset[job_id] = ToolUtils::string_to_int(num, "shift_interval");
}

void PreProcessing::RulePreprocessing::load_rule_workload_limit(map_str& info, DataSet& data_set) {
    auto& job_id = info.at("target_shift");
    auto& res_id = info.at("target_tag_or_physician");
    int limit = ToolUtils::string_to_int(info.at("value_param"), "workload_limit");

    data_set.resources[res_id].assignment_limit[job_id] = limit;
}

void PreProcessing::RulePreprocessing::load_rule_rank_balance(map_str& info, DataSet& data_set) {
    auto& job_id = info.at("target_shift");
    auto& relation = info.at("value_param");
    auto label_vec = ToolUtils::string_split(relation, '>');

    if (data_set.resource_skill_structure.contains(label_vec[0]) && data_set.resource_skill_structure.contains(label_vec[1])) {
        data_set.rank_balance[job_id]["larger"] = data_set.resource_skill_structure.at(label_vec[0]);
        data_set.rank_balance[job_id]["smaller"] = data_set.resource_skill_structure.at(label_vec[1]);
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
        for (auto& [k_res, v_res] : data_set.resources) {
            auto if_match = match_check(v_job.resource_skill, v_res);
            if (if_match) {
                v_job.resource_pool_vec.emplace_back(k_res);
            }
        }
        // 更新原始任务的资源池、
        auto& original_job = data_set.original_jobs[v_job.monthly_project_id];
        original_job.resource_pool_map[v_job.skill_label] = v_job.resource_pool_vec;
        // 更新最小、最大的资源池数量
        int current_size = static_cast<int>(v_job.resource_pool_vec.size());

        v_job.min_res_pool_size = std::min(v_job.min_res_pool_size, current_size);
        v_job.max_res_pool_size = std::max(v_job.max_res_pool_size, current_size);

        // 计算技能稀缺度：基于技能持有者总数
        double scarcity_num = 999.0;
        for (auto& skill : v_job.resource_skill) {
            scarcity_num = std::min<double>(scarcity_num, data_set.skill_holder_count[skill]);
        }

        v_job.skill_scarcity -= scarcity_num / 100;
    }
}


// 使用单组需求统计工作量，保留任务分类和排序逻辑。
void PreProcessing::AdvancedPreprocessing::job_analysis(DataSet& data_set) {
    auto& jobs = data_set.jobs;
    double total_training_efficiency = 0.0;
    // 第一遍：按类型和日期归类，并构建 job_dict 的月、周层级
    for (auto& [k_job, v_job] : jobs) {
        if (v_job.type_label == "real") {
            data_set.real_job.emplace_back(k_job);
        }
        data_set.job_week[v_job.week_id][v_job.layer_type].emplace_back(k_job);
        auto date = v_job.date_time_str;
        if (v_job.layer_type == "M") {
            data_set.monthly_job_class[v_job.project_id].push_back(k_job);
            data_set.monthly_job_date[date].push_back(k_job);
            data_set.monthly_job.push_back(k_job);
            data_set.job_dict[date][k_job];
            if (v_job.resource_label == "MP") {
                data_set.total_workload += v_job.workload * v_job.resource_num;
            }
        }
        else if (v_job.layer_type == "W") {
            if (v_job.resource_label == "PP") {
                data_set.job_structure[v_job.monthly_project_id].emplace_back(k_job);
            }

            data_set.weekly_job_date[date].push_back(k_job);
            data_set.weekly_job.push_back(k_job);
            std::string month_id;
            for (auto& [k_job1, v_job1] : jobs) {
                if (v_job1.layer_type == "M" && v_job1.project_id == v_job.monthly_project_id) {
                    month_id = v_job1.id;
                    break;
                }
            }
            if (!month_id.empty()) {
                data_set.job_dict[date][month_id][k_job];
            }
            if (v_job.resource_label == "PP") {
                data_set.total_workload += v_job.workload * v_job.resource_num;
            }
        }
        else if (v_job.layer_type == "D") {
            if (v_job.resource_label == "SP") {
                data_set.job_structure[v_job.monthly_project_id].emplace_back(k_job);
            }

            data_set.daily_job_date[date].push_back(k_job);
            data_set.daily_job.push_back(k_job);
            if (v_job.resource_label == "SP") {
                data_set.total_workload += v_job.workload * v_job.resource_num;
            }
            total_training_efficiency += v_job.training_efficiency;
        }
    }

    data_set.total_training_efficiency = total_training_efficiency;
    // 第二遍：处理日任务，插入到对应的周任务下
    for (auto& [k_job, v_job] : jobs) {
        if (v_job.layer_type != "D") {
            continue;
        }
        auto date = v_job.date_time_str;

        std::string week_project_id;
        std::string month_project_id;

        for (auto& [k_job1, v_job1] : jobs) {
            if (v_job1.layer_type == "W" && v_job1.project_id == v_job.weekly_project_id) {
                week_project_id = v_job1.id;
                for (auto& [k_job2, v_job2] : jobs) {
                    if (v_job2.layer_type == "M" && v_job2.project_id == v_job.monthly_project_id) {
                        month_project_id = v_job2.id;
                        break;
                    }
                }
                break;
            }
        }
        data_set.job_dict[date][month_project_id][week_project_id].push_back(k_job);
    }

    // 排所有实班次
    std::ranges::sort(data_set.real_job, [&](const std::string& k1, const std::string& k2) {
        const auto& left_pool = data_set.jobs.at(k1).resource_pool_vec;
        const auto& right_pool = data_set.jobs.at(k2).resource_pool_vec;
        if (left_pool.size() != right_pool.size()) {
            bool smaller = left_pool.size() < right_pool.size();
            return smaller;
        }
        bool earlier = k1 < k2;
        return earlier;
    });

    // 单独排月任务
    // 按照负荷量从大到小排序，从大到小用 >，从小到大用 <
    data_set.monthly_job_sorted_by_workload = data_set.monthly_job;
    std::ranges::sort(data_set.monthly_job_sorted_by_workload, [&](const std::string& k1, const std::string& k2) {
        return jobs[k1].workload > jobs[k2].workload;
    });
    // 按照总稀缺性从大到小排序
    data_set.monthly_job_sorted_by_scarcity = data_set.monthly_job;
    std::ranges::sort(data_set.monthly_job_sorted_by_scarcity, [&](const std::string& k1, const std::string& k2) {
        return jobs[k1].skill_scarcity > jobs[k2].skill_scarcity;
    });
    // 按照可用资源数量从小到大排序
    data_set.monthly_job_sorted_by_pool = data_set.monthly_job;
    std::ranges::sort(data_set.monthly_job_sorted_by_pool, [&](const std::string& k1, const std::string& k2) {
        return jobs[k1].min_res_pool_size < jobs[k2].min_res_pool_size;
    });
    // 按照综合指标排序
    data_set.monthly_job_comprehensive_ranking = data_set.monthly_job;
    std::ranges::sort(data_set.monthly_job_comprehensive_ranking, [&](const std::string& a, const std::string& b) {
        // 1. 先排所有实班次
        if (jobs[a].type_label != jobs[b].type_label) {
            if (jobs[a].type_label == "real") {
                return true;
            }
            return false;
        }
        // 2. 开始date升序
        if (jobs[a].date_time_str != jobs[b].date_time_str) {
            return jobs[a].date_time_str < jobs[b].date_time_str;
        }
        // 3. 技能稀缺度降序（越稀缺越先排）
        if (jobs[a].skill_scarcity != jobs[b].skill_scarcity) {
            return jobs[a].skill_scarcity > jobs[b].skill_scarcity;
        }
        // 3. 任务索引升序
        return jobs[a].index < jobs[b].index;
    });

    // 单独排周任务
    data_set.weekly_job_sorted_by_workload = data_set.weekly_job;
    std::ranges::sort(data_set.weekly_job_sorted_by_workload, [&](const std::string& k1, const std::string& k2) {
        return jobs[k1].workload > jobs[k2].workload;
    });
    data_set.weekly_job_sorted_by_scarcity = data_set.weekly_job;
    std::ranges::sort(data_set.weekly_job_sorted_by_scarcity, [&](const std::string& k1, const std::string& k2) {
        return jobs[k1].skill_scarcity > jobs[k2].skill_scarcity;
    });

    // 单独排日任务
    data_set.daily_job_sorted_by_training = data_set.daily_job;
    std::ranges::sort(data_set.daily_job_sorted_by_training, [&](const std::string& k1, const std::string& k2) {
        return jobs[k1].training_efficiency > jobs[k2].training_efficiency;
    });
    data_set.daily_job_sorted_by_workload = data_set.daily_job;
    std::ranges::sort(data_set.daily_job_sorted_by_workload, [&](const std::string& k1, const std::string& k2) {
        return jobs[k1].workload > jobs[k2].workload;
    });
    data_set.daily_job_sorted_by_scarcity = data_set.daily_job;
    std::ranges::sort(data_set.daily_job_sorted_by_scarcity, [&](const std::string& k1, const std::string& k2) {
        return jobs[k1].skill_scarcity > jobs[k2].skill_scarcity;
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

    // 计算资源的稀缺属性
    for (auto& [k_res, v_res] : data_set.resources) {
        int min_count = std::numeric_limits<int>::max(); // 初始化为一个极大值
        for (auto& tag : v_res.all_tags) {
            // 获取拥有该标签的总资源数量
            int count = static_cast<int>(data_set.resource_skill_structure[tag].size());
            if (count < min_count) {
                min_count = count;
            }
        }
        v_res.scarcity = min_count;
    }

    data_set.STR_vec = data_set.resource_skill_structure["Resident_(Standardized_Training)"];
}

// 使用拆分任务的候选向量和需求人数计算假期占用上界。
void PreProcessing::AdvancedPreprocessing::holiday_analysis(DataSet& data_set) {
    double total = 0.0;

    for (auto& [job_id, job] : data_set.jobs) {
        // 拆分任务直接读取唯一的候选池与需求人数。
        const auto& pool = job.resource_pool_vec;
        int need_num = job.resource_num;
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
        for (const auto overlap : overlaps) {
            if (take <= 0) {
                break;
            }
            total += overlap;
            --take;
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

std::vector<std::string> PreProcessing::ToolUtils::string_split(const std::string& str, char split) {
    std::vector<std::string> res = {};
    if (!str.empty()) {
        std::string strs = str + split;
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

int PreProcessing::ToolUtils::string_to_int(const std::string& str, const std::string& column_name) {
    int ret = -1;
    try {
        ret = std::stoi(str);
        return ret;
    }
    catch (...) {
        std::cout << std::format("[Error] Fail to trans str to int: {}", column_name) << std::endl;
        std::exit(1);
    }
    return ret;
}

int PreProcessing::ToolUtils::string_to_timestamp(const std::string& str, std::string standard_time) {
    tm tm = {};
    int year = 0, month = 0, day = 0, hour = 0, minute = 0, second = 0;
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

std::vector<std::string> PreProcessing::ToolUtils::get_days_in_interval(const std::string& begin_str, const std::string& end_str) {
    std::vector<std::string> dates;
    if (begin_str.length() < 8 || end_str.length() < 8) {
        return dates;
    }

    // 假设格式为 20260401_080000，前 6 位是年月，后 2 位是天
    std::string year_month = begin_str.substr(0, 6);
    int start_day = ToolUtils::string_to_int(begin_str.substr(0, 6), "start_day");
    int end_day = ToolUtils::string_to_int(begin_str.substr(6, 2), "end_day");

    // 假设时间跨度为同一个月。若存在跨月，则需在此补充跨月处理逻辑
    for (int d = start_day; d <= end_day; ++d) {
        char buf[9];
        snprintf(buf, sizeof(buf), "%s%02d", year_month.c_str(), d);
        dates.emplace_back(buf);
    }
    return dates;
}
