#include "BranchBound.h"

void BranchBound::main_branch_bound(PreProcessing& processing, DataReader& reader) {
    CommonUtils::print_local("[Info] Start Model: BranchBound", 1);

    Control ctrl = Control::initialization(processing, reader);
    SingleNode root_node = NodeManager::original_node_generation(processing, ctrl);
    Solution solution = Solution::initialization(reader, root_node);
    bb_searching(root_node, solution, ctrl, processing);
    Solution::get_final_solution(solution, bb_solution, ctrl);

    CommonUtils::print_local("[Info] Finish Model: BranchBound\n", 1);
}

BranchBound::Solution BranchBound::Solution::initialization(DataReader& reader, SingleNode& current_node) {
    Solution solution;
    // 初始全局下界（即理论最优值）
    solution.lower_bound = current_node.lower_bound;
    solution.partial_lower_bound = current_node.partial_lower_bound;
    return solution;
}

void BranchBound::Solution::get_final_solution(Solution& original_solution, Solution& final_solution, Control& ctrl) {
    final_solution = original_solution;
    auto end_time = std::chrono::steady_clock::now();
    std::chrono::duration<double> elapsed = end_time - ctrl.start_time;
    final_solution.total_time_seconds = elapsed.count();
}


// 使用拆分任务的新字段，保留现有搜索与运行态结构。
BranchBound::Control BranchBound::Control::initialization(PreProcessing& processing, DataReader& reader) {
    Control ctrl;
    auto& parameter_dict = reader.data_set.global_parameter_dict;
    ctrl.start_time = std::chrono::steady_clock::now();
    ctrl.random_seed = std::stoi(parameter_dict["print_on_branch_info"]);
    ctrl.searching_end = false; // 搜索进度控制
    ctrl.searching_time = std::stod(parameter_dict["searching_time"]);
    ctrl.max_searching_time = std::stod(parameter_dict["max_searching_time"]);

    ctrl.print_on_branch_info = std::stoi(parameter_dict["print_on_branch_info"]);

    // 策略开关
    ctrl.domain_reduction_1_on = std::stoi(parameter_dict["domain_reduction_1_on"]);
    ctrl.domain_reduction_2_on = std::stoi(parameter_dict["domain_reduction_2_on"]);
    ctrl.domain_reduction_3_on = std::stoi(parameter_dict["domain_reduction_3_on"]);

    // 权重控制
    ctrl.weight_obj_workload = std::stod(parameter_dict["weight_obj_workload"]);
    ctrl.weight_obj_training = std::stod(parameter_dict["weight_obj_training"]);
    ctrl.weight_obj_holiday = std::stod(parameter_dict["weight_obj_holiday"]);

    ctrl.branch_maximum = std::stoi(parameter_dict["branch_maximum"]);
    // 按现有拆分方式将排程行映射到任务和技能，人数、角色及静态候选必须一致。
    ctrl.guide_on = parameter_dict["guide_on"] == "1";
    if (ctrl.guide_on) {
        int c = 1;
        for (const auto& row : reader.data_set.csv_files_dict.at("schedule")) {
            std::string job_id = row.at("shift_id");
            if (ctrl.domain_reduction_1_on == 1) {
                job_id += "_" + row.at("required_skill");
            }
            const auto& job = processing.data_set.jobs.at(job_id);
            std::vector<std::string> skill;
            for (const auto& tag : PreProcessing::CommonUtils::string_split(row.at("required_skill"), '/')) {
                skill.push_back(tag.substr(tag.find(':') + 1));
            }
            const auto& doctor = row.at("physician_id");
            const auto& pool = job.resource_pool_vec;
            if (c == 9) {
                int ss = 0;
            }
            if (job.type != row.at("level") || job.resource_label != row.at("role") || skill != job.resource_skill ||
                std::ranges::find(pool, doctor) == pool.end()) {
                throw std::runtime_error("[guide] Invalid schedule row: " + job_id + " / " + doctor);
            }

            c++;
            ctrl.guide_assignments[job_id][skill].push_back(doctor);
        }
        for (const auto& [id, job] : processing.data_set.jobs) {
            std::set<std::string> selected;
            const auto& doctors = ctrl.guide_assignments.at(id).at(job.resource_skill);
            if (doctors.size() != static_cast<size_t>(job.resource_num)) {
                throw std::runtime_error("[guide] Schedule count mismatch: " + id);
            }
            for (const auto& doctor : doctors) {
                if (!selected.insert(doctor).second) {
                    throw std::runtime_error("[guide] Duplicate physician: " + id + " / " + doctor);
                }
            }
        }
    }
    return ctrl;
}


BranchBound::SingleNode BranchBound::bb_searching(SingleNode& current_node, Solution& solution, Control& ctrl, PreProcessing& processing) {
    // 指引模式逐项核对三层任务，避免仅月层完成就报告复现成功。
    if (ctrl.guide_on && current_node.job_pool.empty()) {
        for (const auto& [id, slots] : ctrl.guide_assignments) {
            std::vector<std::string> expected;
            for (const auto& [skill, doctors] : slots) {
                expected.insert(expected.end(), doctors.begin(), doctors.end());
            }
            auto actual = current_node.job_map.at(id).assigned_res_vec;
            std::ranges::sort(expected);
            std::ranges::sort(actual);
            if (current_node.job_map.at(id).status != 1 || actual != expected) {
                CommonUtils::print_local(std::format("[guide] Incomplete or mismatched task: {}", id), ctrl.guide_on);
                return current_node;
            }
        }
        // 复现只验证指定方案，不依赖优化目标的优劣来接受方案。
        NodeManager::node_copy(current_node, solution.best_solution);
        solution.upper_bound = current_node.lower_bound;
        solution.partial_upper_bound = current_node.partial_lower_bound;
        ++solution.solution_count;
        ++solution.solution_update_time;
        return current_node;
    }
    // 判断解是否可以更新，如果更新则说明已到达叶子节点，回退至上层节点
    bool update = SolutionManager::check_solution(current_node, solution);
    if (update) {
        return current_node;
    }
    // 动态调整任务序列（序列第一位即为当前待作业任务）
    NodeManager::job_sequence_adjust(current_node, processing);
    // 动态调整资源池（第二次筛选，包含时间窗、技能过滤）
    NodeManager::resource_pool_adjust(current_node, processing, ctrl);

    // 生成当前节点的所有子分支（本环节不进行可行性校验，直接批量生成分支）
    std::vector<SingleBranch> sub_branches = BranchManager::branch_generation(current_node, processing, ctrl);

    // 按照得分高低依次遍历
    if (!sub_branches.empty()) {
        // 分支动态筛选，将相似的分支去除，实现动态值域缩减
        BranchManager::branch_filter(current_node, sub_branches, processing, ctrl);

        // 分支排序，筛选后的分支存在差异，对每个分支打分
        BranchManager::branch_sort(current_node, sub_branches, processing, ctrl);

        // 遍历搜索所有子分支
        for (auto single_sub_branch : sub_branches) {
            if (ctrl.searching_end) {
                return current_node;
            }
            // 只有在开启超时控制（>0）且未结束时，才获取当前时间
            if (ctrl.max_searching_time > 0) {
                auto time_now = std::chrono::steady_clock::now();
                std::chrono::duration<double> time_delta = time_now - ctrl.start_time;

                // 合并两种触发提前结束的条件：达到搜索时间且有解，或达到最大强制时间
                if ((time_delta.count() >= ctrl.searching_time && solution.solution_update_time >= 1) ||
                    time_delta.count() >= ctrl.max_searching_time) {
                    ctrl.searching_end = true;
                }
            }
            CommonUtils::print_local(std::format("[Info] Current branch: {}", current_node.current_job), ctrl.print_on_branch_info);
            // 生成子节点，并更新子节点中的任务、资源对应的决策变量
            SingleNode sub_node = NodeManager::sub_node_generation(current_node, single_sub_branch, processing);

            // 进入子问题，预检查或搜索确认不可行时标记当前节点剪枝。
            SubSearching::subproblem_alg(sub_node, processing, solution, ctrl);

            BoundManager::get_lower_bound(sub_node, processing, ctrl);

            // 判断是否进入下一层
            if ((ctrl.guide_on || sub_node.lower_bound < solution.upper_bound) && sub_node.benders_cut == 0) {
                CommonUtils::print_local(std::format("[Info] Enter next level"), ctrl.print_on_branch_info);
                solution.total_nodes++;
                bb_searching(sub_node, solution, ctrl, processing);
            }
            else {
                if (sub_node.benders_cut == 1) {
                    CommonUtils::print_local(std::format("[Info] Pruned by cut"), ctrl.print_on_branch_info);
                    solution.pruned_by_infeasibility++;
                }
                else {
                    CommonUtils::print_local(std::format("[Info] Pruned by bound"), ctrl.print_on_branch_info);
                    solution.pruned_by_bound++;
                }
            }
        }
    }
    return current_node;
}


// 使用拆分任务的新字段，保留现有搜索与运行态结构。
std::vector<BranchBound::SingleBranch> BranchBound::BranchManager::branch_generation(SingleNode& current_node, PreProcessing& processing, Control& ctrl) {
    auto current_job_info = &processing.data_set.jobs[current_node.current_job];
    auto current_job = &current_node.job_map[current_node.current_job];

    // 指引开启时直接构建唯一分支，仍检查指定医生是否通过现有动态筛选。
    if (ctrl.guide_on) {
        std::vector<SingleBranch> sub_branches;
        SingleBranch sub_branch;
        sub_branch.y_skill_map = ctrl.guide_assignments.at(current_node.current_job);
        for (const auto& [skill, doctors] : sub_branch.y_skill_map) {
            const auto& pool = current_job->dynamic_resource_pool.at(skill);
            for (const auto& doctor : doctors) {
                if (std::ranges::find(pool, doctor) == pool.end()) {
                    CommonUtils::print_local(std::format("[guide] REJECT monthly task={} doctor={} reason=dynamic resource pool",
                                                         current_node.current_job, doctor), ctrl.guide_on);
                    return sub_branches;
                }
                sub_branch.y_id_vec.push_back(doctor);
            }
        }
        sub_branches.push_back(sub_branch);
        return sub_branches;
    }

    std::vector<std::vector<std::string>> combine_result = {{}};
    std::vector<std::map<std::vector<std::string>, std::vector<std::string>>> combine_result_map = {{}};

    if (!current_job->dynamic_resource_pool.empty()) {
        // 【改进1】：将技能按候选池大小升序排序，最受限的技能优先参与合并
        std::vector<std::pair<std::vector<std::string>, std::vector<std::string>>> sorted_pools;
        for (auto& kv : current_job->dynamic_resource_pool) {
            if (!kv.second.empty()) {
                sorted_pools.push_back(kv);
            }
        }
        std::sort(sorted_pools.begin(), sorted_pools.end(), [](const auto& a, const auto& b) {
            return a.second.size() < b.second.size();
        });

        for (auto& [k_skill, v_skill] : sorted_pools) {
            std::vector<std::vector<std::string>> temp;
            std::vector<std::map<std::vector<std::string>, std::vector<std::string>>> temp_map;

            int n = v_skill.size();
            int k = current_job_info->resource_num;
            if (k > n) {
                continue;
            }

            std::vector<bool> selector(n, false);
            std::fill(selector.end() - k, selector.end(), true);

            do {
                std::vector<std::string> selected;
                for (int j = 0; j < n; ++j) {
                    if (selector[j]) selected.push_back(v_skill[j]);
                }

                // 【改进2】：为了缓解截断偏差，在每次组合前随机打乱一下基底顺序
                std::mt19937 g(ctrl.random_seed + temp.size());
                std::vector<size_t> idx_order(combine_result.size());
                std::iota(idx_order.begin(), idx_order.end(), 0);
                // 只在数量较大时打乱，避免小规模时浪费开销
                if (combine_result.size() > ctrl.branch_maximum / 4) {
                    std::shuffle(idx_order.begin(), idx_order.end(), g);
                }

                for (size_t order_idx = 0; order_idx < idx_order.size(); ++order_idx) {
                    size_t idx = idx_order[order_idx];
                    const auto& comb = combine_result[idx];
                    const auto& comb_map = combine_result_map[idx];

                    bool duplicate = false;
                    for (const auto& doc : selected) {
                        if (std::find(comb.begin(), comb.end(), doc) != comb.end()) {
                            duplicate = true;
                            break;
                        }
                    }
                    if (duplicate) {
                        continue;
                    }

                    auto new_comb = comb;
                    new_comb.insert(new_comb.end(), selected.begin(), selected.end());
                    temp.push_back(new_comb);

                    auto new_comb_map = comb_map;
                    new_comb_map[k_skill] = selected;
                    temp_map.push_back(new_comb_map);

                    if (temp.size() >= ctrl.branch_maximum) {
                        break;
                    }
                }
                if (temp.size() >= ctrl.branch_maximum) {
                    break;
                }
            }
            while (std::next_permutation(selector.begin(), selector.end()));

            combine_result = temp;
            combine_result_map = temp_map;
        }
    }

    std::vector<SingleBranch> sub_branches = {};
    for (size_t i = 0; i < combine_result.size(); ++i) {
        if (!combine_result[i].empty()) {
            SingleBranch sub_branch;
            sub_branch.y_id_vec = combine_result[i];
            sub_branch.y_skill_map = combine_result_map[i];
            sub_branches.emplace_back(sub_branch);
        }
    }
    if (sub_branches.empty()) {
        CommonUtils::print_local(std::format("[Info] No sub branch"), ctrl.print_on_branch_info);
    }
    return sub_branches;
}


bool BranchBound::BranchManager::interval_match_check(JobDecision& job, ResourceDecision& res, PreProcessing& processing, const std::string& res_label) {
    bool is_match = false;
    auto& job_info = processing.data_set.jobs[job.id];

    bool fully_match = job_info.label_type == "real";
    bool semi_match = job_info.type == "M" && res_label != "MP";

    // 完全满足：任务区间必须被可用区间完全包含
    if (fully_match) {
        for (auto& interval : res.dynamic_intervals) {
            int avail_begin = interval[0];
            int avail_end = interval[1];

            if (avail_begin <= job_info.begin_time_int && job_info.end_time_int <= avail_end) {
                is_match = true;
            }
        }
    }
    // 半满足：覆盖至少一个子任务
    else if (semi_match) {
        // 如果存在下层任务，则需要查看
        if (processing.data_set.job_structure.contains(job_info.project_id)) {
            int covered_job_num = 0;
            for (auto& idx_sub_job : processing.data_set.job_structure.at(job_info.project_id)) {
                auto& sub_job_info = processing.data_set.jobs[idx_sub_job];
                for (auto& interval : res.dynamic_intervals) {
                    int avail_begin = interval[0];
                    int avail_end = interval[1];

                    if (avail_begin <= sub_job_info.begin_time_int && sub_job_info.end_time_int <= avail_end) {
                        covered_job_num++;
                        break;
                    }
                }
            }
            if (covered_job_num > 0) {
                is_match = true;
                res.covered_job_num = covered_job_num;
            }
        }
        // 不存在下层任务，则无需查看
        else {
            is_match = true;
        }
    }
    else {
        is_match = true;
    }
    return is_match;
}


// 同组校验：医生已登记在当前月任务的人员池中时，不再允许重复选择。
bool BranchBound::BranchManager::class_match_check(SingleNode& current_node, JobDecision& job, ResourceDecision& res, PreProcessing& processing) {
    const auto& job_info = processing.data_set.jobs.at(job.id);
    // 查询同组已用人员，尚无记录时允许选择。
    const auto pool = current_node.res_pool_by_class.find(job_info.monthly_project_id);
    bool class_match = true;
    if (pool != current_node.res_pool_by_class.end()) {
        class_match = std::ranges::find(pool->second, res.id) == pool->second.end();
    }
    return class_match;
}


// 使用拆分任务的新字段，保留现有搜索与运行态结构。
void BranchBound::BranchManager::branch_filter(SingleNode& current_node, std::vector<SingleBranch>& sub_branches, PreProcessing& processing, Control& ctrl) {
    if (sub_branches.size() <= 1 || ctrl.domain_reduction_2_on != 1) {
        return;
    }
    // 执行DR策略，分支排序
    // 剩余任务中需要的技能（排除当前任务）
    std::set<std::string> needed_skills;
    for (const auto& job_id : current_node.job_pool) {
        if (job_id == current_node.current_job) {
            continue;
        }
        for (const auto& skill : processing.data_set.jobs[job_id].resource_skill) {
            needed_skills.insert(skill);
        }
    }

    // 标记被支配的分支
    std::vector<bool> to_remove(sub_branches.size(), false);
    for (size_t i = 0; i < sub_branches.size(); ++i) {
        if (to_remove[i]) continue;
        for (size_t j = 0; j < sub_branches.size(); ++j) {
            if (i == j || to_remove[j]) continue;

            const SingleBranch& a = sub_branches[i];
            const SingleBranch& b = sub_branches[j];

            // 仅处理单医生分支
            if (a.y_id_vec.size() != 1 || b.y_id_vec.size() != 1) continue;

            const std::string& i_doc = a.y_id_vec[0];
            const std::string& j_doc = b.y_id_vec[0];

            auto it_res_i = current_node.resource_map.find(i_doc);
            auto it_res_j = current_node.resource_map.find(j_doc);
            if (it_res_i == current_node.resource_map.end() || it_res_j == current_node.resource_map.end()) continue;

            const auto& res_i = it_res_i->second;
            const auto& res_j = it_res_j->second;

            // 规则1：累计负荷 i <= j
            if (res_i.current_workload > res_j.current_workload) continue;

            // 规则2：时间窗 i 包含 j
            // const auto& intervals_i = res_i.dynamic_monthly_intervals;
            // const auto& intervals_j = res_j.dynamic_monthly_intervals;
            const auto& intervals_i = res_i.dynamic_intervals;
            const auto& intervals_j = res_j.dynamic_intervals;
            bool time_contained = true;
            for (const auto& interval_b : intervals_j) {
                bool covered = false;
                for (const auto& interval_a : intervals_i) {
                    if (interval_a[0] <= interval_b[0] && interval_b[1] <= interval_a[1]) {
                        covered = true;
                        break;
                    }
                }
                if (!covered) {
                    time_contained = false;
                    break;
                }
            }
            if (!time_contained) continue;

            // 规则3：技能 i 包含 j
            auto it_r_i = processing.data_set.resources.find(i_doc);
            auto it_r_j = processing.data_set.resources.find(j_doc);
            if (it_r_i == processing.data_set.resources.end() || it_r_j == processing.data_set.resources.end()) continue;
            const auto& r_i = it_r_i->second;
            const auto& r_j = it_r_j->second;

            std::set<std::string> skills_i, skills_j;
            for (const auto& s : r_i.identity) skills_i.insert(s);
            for (const auto& s : r_i.role) skills_i.insert(s);
            for (const auto& s : r_i.title) skills_i.insert(s);
            for (const auto& s : r_i.position) skills_i.insert(s);
            for (const auto& s : r_i.department) skills_i.insert(s);

            for (const auto& s : r_j.identity) skills_j.insert(s);
            for (const auto& s : r_j.role) skills_j.insert(s);
            for (const auto& s : r_j.title) skills_j.insert(s);
            for (const auto& s : r_j.position) skills_j.insert(s);
            for (const auto& s : r_j.department) skills_j.insert(s);

            bool skill_contained = true;
            for (const auto& s : skills_j) {
                if (skills_i.find(s) == skills_i.end()) {
                    skill_contained = false;
                    break;
                }
            }
            if (!skill_contained) continue;

            // 规则4：锁定与避让状态兼容
            // TODO: 从 processing 中获取医生 i 和 j 对当前任务的锁定/避让状态
            // 若状态不一致，则 continue;
            // 示例：
            // bool lock_i = get_lock_status(i_doc, current_node.current_job, processing);
            // bool lock_j = get_lock_status(j_doc, current_node.current_job, processing);
            // if (lock_i != lock_j) continue;

            // 规则5：稀缺技能保护
            bool scarce_skill_blocked = false;
            for (const auto& s : skills_i) {
                if (skills_j.find(s) != skills_j.end()) continue;
                if (needed_skills.find(s) != needed_skills.end()) {
                    auto it_cnt = processing.data_set.skill_holder_count.find(s);
                    if (it_cnt == processing.data_set.skill_holder_count.end() || it_cnt->second < 2) {
                        scarce_skill_blocked = true;
                        break;
                    }
                }
            }
            if (scarce_skill_blocked) continue;

            // 满足所有规则，a 支配 b，标记 b 被移除
            to_remove[j] = true;
        }
    }

    // 移除被支配的分支
    std::vector<SingleBranch> filtered;
    for (size_t i = 0; i < sub_branches.size(); ++i) {
        if (!to_remove[i]) {
            filtered.push_back(sub_branches[i]);
        }
    }
    sub_branches = filtered;
}


// 按当前候选分支的三项指标归一化评分，得分越高越优先搜索。
void BranchBound::BranchManager::branch_sort(SingleNode& current_node, std::vector<SingleBranch>& sub_branches, PreProcessing& processing, Control& ctrl) {
    if (sub_branches.size() <= 1) {
        return;
    }
    // 执行DR策略，分支排序
    if (ctrl.domain_reduction_3_on == 1) {
        const auto& job_info = processing.data_set.jobs.at(current_node.current_job);
        // 指标依次为负荷、技能持有人数、覆盖子班次数
        const std::map<std::string, double> weight = {
            {"workload", 0.3},
            {"scarcity", 0.3},
            {"covered_num", 0.3},
        };
        std::vector<std::map<std::string, double>> branch_metrics;
        branch_metrics.reserve(sub_branches.size());
        // 各指标的边界依次存储最小值和最大值，由首个分支初始化。
        std::map<std::string, std::vector<double>> maxmin_score = {
            {"workload", {0.0, 0.0}},
            {"scarcity", {0.0, 0.0}},
            {"covered_num", {0.0, 0.0}},
        };

        // 第一次遍历计算原始指标，并统计当前节点各项指标的范围。
        for (const auto& sub_branch : sub_branches) {
            double workload = 0;
            int scarcity = static_cast<int>(processing.data_set.resources.size());
            int covered_num = 0;
            for (const auto& res_id : sub_branch.y_id_vec) {
                const auto& res = current_node.resource_map.at(res_id);
                const auto& res_info = processing.data_set.resources.at(res_id);

                // 计算人员负荷
                workload += res.current_workload;

                // 取分支内最稀有技能的持有人数，数值越大越能保留稀缺人员。
                scarcity = std::min(res_info.scarcity, scarcity);

                // 虚任务累加各人员的下层任务覆盖数，允许不同人员覆盖同一任务。
                // 实任务不使用此指标，避免读取此前虚任务留下的覆盖计数。
                if (job_info.label_type == "virtual") {
                    covered_num += res.covered_job_num;
                }
            }
            branch_metrics.push_back({
                {"workload", workload},
                {"scarcity", static_cast<double>(scarcity)},
                {"covered_num", static_cast<double>(covered_num)}
            });
            // 使用真实分支值初始化，避免零值扩大指标范围。
            for (const auto& [name, value] : branch_metrics.back()) {
                auto& bounds = maxmin_score.at(name);
                if (branch_metrics.size() == 1) {
                    bounds = {value, value};
                }
                else {
                    bounds[0] = std::min(bounds[0], value);
                    bounds[1] = std::max(bounds[1], value);
                }
            }
        }

        // 第二次遍历统一为越大越优先的 [0,1] 得分，权重均采用非负值。
        for (size_t i = 0; i < sub_branches.size(); ++i) {
            std::map<std::string, double> score;
            sub_branches[i].branch_score = 0.0;
            for (const auto& [name, metric_weight] : weight) {
                const auto& bounds = maxmin_score.at(name);
                const double value = branch_metrics[i].at(name);
                score[name] = 0.0;
                // 所有分支数值相同时，该指标无区分作用，得分保持为零。
                if (bounds[1] == bounds[0]) {
                    continue;
                }
                if (name == "workload") {
                    // 分支内人员的总负荷越小越好。
                    score[name] = (bounds[1] - value) / (bounds[1] - bounds[0]);
                }
                else {
                    // 技能持有人数和下层任务覆盖数越大越好。
                    score[name] = (value - bounds[0]) / (bounds[1] - bounds[0]);
                }
                sub_branches[i].branch_score += metric_weight * score.at(name);
            }
        }

        // 按照得分从高到低排序，同分时保留原有分支顺序。
        std::stable_sort(sub_branches.begin(), sub_branches.end(), [](const SingleBranch& a, const SingleBranch& b) {
            const bool higher_score = a.branch_score > b.branch_score;
            return higher_score;
        });
    }
    // 执行随机策略
    else {
        std::mt19937 g(ctrl.random_seed); // 固定种子，每次运行结果相同
        std::shuffle(sub_branches.begin(), sub_branches.end(), g);
    }
}


BranchBound::SingleNode BranchBound::NodeManager::original_node_generation(PreProcessing& processing, Control& ctrl) {
    SingleNode original_node;
    original_node.node_type = "root";
    for (auto& [k, v] : processing.data_set.projects) {
        ProjectDecision prj;
        prj.index = v.index;
        prj.id = v.id;
        original_node.project_map[k] = prj;
    }
    for (auto& [k, v] : processing.data_set.resources) {
        ResourceDecision res;
        res.index = v.index;
        res.id = v.id;
        // res.dynamic_monthly_intervals = v.intervals;
        res.dynamic_intervals = v.intervals;
        original_node.resource_map[k] = res;
    }
    for (auto& [k, v] : processing.data_set.jobs) {
        JobDecision job;
        job.index = v.index;
        job.id = v.id;
        original_node.job_map[k] = job;
        original_node.job_pool.emplace_back(job.id);
    }
    original_node.job_pool = processing.data_set.monthly_job_comprehensive_ranking;
    original_node.job_pool_week = processing.data_set.job_week;
    original_node.job_pool_by_class = processing.data_set.monthly_job_class;
    // 启发式生成全局上界

    // 计算全局下界
    BoundManager::get_lower_bound(original_node, processing, ctrl);
    return original_node;
}

// 使用拆分任务的新字段，保留现有搜索与运行态结构。
BranchBound::SingleNode BranchBound::NodeManager::sub_node_generation(SingleNode& current_node, SingleBranch& sub_branch, PreProcessing& processing) {
    // 生成子节点
    SingleNode sub_node;
    node_copy(current_node, sub_node);

    // 更新子节点信息——任务部分
    auto& job = sub_node.job_map[current_node.current_job];
    auto& job_info = processing.data_set.jobs[current_node.current_job];

    job.status = 1;
    job.assigned_res_vec = sub_branch.y_id_vec;

    // 更新子节点信息——资源部分
    std::vector<int> occupied_interval = {job_info.begin_time_int, job_info.end_time_int};
    for (auto& [skill_type, res_id_vec] : sub_branch.y_skill_map) {
        for (auto& res_id : res_id_vec) {
            auto& res = sub_node.resource_map[res_id];
            auto& res_info = processing.data_set.resources[res_id];

            auto& identity_label = job_info.resource_label;

            // 更新当前资源的负荷
            if (identity_label == "MP") {
                res.job_record.push_back({current_node.current_job, identity_label});
                // 更新资源的时间窗
                IntervalCalculator::intervals_minus(res.dynamic_intervals, occupied_interval);
                // 更新假期占用
                auto occupied_length = CommonUtils::calculate_overlap_interval(occupied_interval, res_info.holiday_intervals);
                res.current_holiday_occupation += occupied_length;
                res.current_workload += job_info.workload;
            }
            // MP医生负责管理任务，其余的医生视作下层资源池
            else {
                // 判断周资源池是否已存在
                auto& res_tmp = sub_node.res_pool_week[job_info.week_id]["W"];
                if (std::find(res_tmp.begin(), res_tmp.end(), res_id) == res_tmp.end()) {
                    res_tmp.emplace_back(res_id);
                }

                // 判断月资源池是否已存在
                auto& res_class_tmp = sub_node.res_pool_by_class[job_info.monthly_project_id];
                if (std::find(res_class_tmp.begin(), res_class_tmp.end(), res_id) == res_class_tmp.end()) {
                    res_class_tmp.emplace_back(res_id);
                }
            }
        }
    }
    // std::cout << "//" <<std::endl;

    // 更新子节点信息
    std::erase(sub_node.job_pool, job.id);
    std::erase(sub_node.job_pool_week[job_info.week_id][job_info.type], job.id);
    std::erase(sub_node.job_pool_by_class[job_info.project_id], job.id);
    return sub_node;
}


void BranchBound::NodeManager::node_copy(SingleNode& original_node, SingleNode& copy_node) {
    copy_node.benders_cut = original_node.benders_cut;
    copy_node.benders_cut_week = original_node.benders_cut_week;
    copy_node.benders_cut_day = original_node.benders_cut_day;

    copy_node.upper_bound = original_node.upper_bound;
    copy_node.lower_bound = original_node.lower_bound;

    copy_node.partial_lower_bound = original_node.partial_lower_bound;

    copy_node.current_job = original_node.current_job;
    copy_node.node_type = original_node.node_type;

    copy_node.job_pool = original_node.job_pool;
    copy_node.resource_pool = original_node.resource_pool;
    copy_node.job_pool_week = original_node.job_pool_week;
    copy_node.res_pool_week = original_node.res_pool_week;
    copy_node.job_pool_by_class = original_node.job_pool_by_class;
    copy_node.res_pool_by_class = original_node.res_pool_by_class;

    for (auto& [k, v] : original_node.project_map) {
        copy_node.project_map[k] = v;
    }
    for (auto& [k, v] : original_node.job_map) {
        copy_node.job_map[k] = v;
    }
    for (auto& [k, v] : original_node.resource_map) {
        copy_node.resource_map[k] = v;
    }
}


void BranchBound::NodeManager::job_sequence_adjust(SingleNode& current_node, PreProcessing& processing) {
    current_node.current_job = current_node.job_pool[0];
    if (current_node.current_job == "LS2_20260401_role:Third_line") {
        int ss = 0;
    }
}

// 使用拆分任务的新字段，保留现有搜索与运行态结构。
void BranchBound::NodeManager::resource_pool_adjust(SingleNode& current_node, PreProcessing& processing, Control& ctrl) {
    auto& job_info = processing.data_set.jobs[current_node.current_job];
    auto& job = current_node.job_map[current_node.current_job];
    // 根据动态约束调整资源池
    std::vector<std::string> filtered_resource_pool = {};
    auto& res_label = job_info.resource_label;
    for (auto& idx_res : job_info.resource_pool_vec) {
        auto& current_res = current_node.resource_map[idx_res];
        // 判断是否被同组任务占用
        bool class_match = BranchManager::class_match_check(current_node, job, current_res, processing);
        if (!class_match) {
            continue;
        }

        // 判断时间窗是否可用（全覆盖或覆盖至少一个下层任务）
        bool time_match = BranchManager::interval_match_check(job, current_res, processing, res_label);
        if (!time_match) {
            continue;
        }

        filtered_resource_pool.emplace_back(idx_res);
    }
    if (filtered_resource_pool.empty()) {
        CommonUtils::print_local(std::format("[Info] Empty resource pool for: {}", current_node.current_job), ctrl.print_on_branch_info);
    }
    job.dynamic_resource_pool[job_info.resource_skill] = filtered_resource_pool;
}


bool BranchBound::SolutionManager::check_solution(SingleNode& current_node, Solution& solution) {
    // 更新下界
    if (current_node.lower_bound < solution.lower_bound) {
        solution.partial_lower_bound = current_node.partial_lower_bound;
        solution.lower_bound = current_node.lower_bound;
    }
    if (current_node.job_pool.empty()) {
        // 记录可行解
        solution.best_solution_record.emplace_back(solution.best_solution);
        solution.solution_count++;
        // 更新最优解
        if (current_node.lower_bound < solution.upper_bound) {
            solution.solution_update_time++;
            CommonUtils::print_local(std::format("[Info] Solution updated ({}th): {:.2f} -> {:.2f}",
                                                 solution.solution_update_time, solution.upper_bound, current_node.lower_bound), 1);
            NodeManager::node_copy(current_node, solution.best_solution);
            solution.best_solution_record.emplace_back(solution.best_solution);
            solution.partial_upper_bound = current_node.partial_lower_bound;
            solution.upper_bound = current_node.lower_bound;
        }
        return true;
    }
    return false;
}

// 使用拆分任务的新字段，保留现有搜索与运行态结构。
void BranchBound::BoundManager::get_lower_bound(SingleNode& node, PreProcessing& processing, Control& ctrl) {
    if (node.benders_cut == 1) {
        return;
    }
    double obj1 = 0.0;
    double obj2 = 0.0;
    double obj3 = 0.0;

    // 目标1 任务负荷差距 越小越好
    // 收集当前所有医生的负荷
    std::vector<std::pair<std::string, double>> current_workload;
    map_vec sch;
    for (auto& [k, v] : node.resource_map) {
        current_workload.emplace_back(k, v.current_workload);
    }
    // 收集月模拟排班结果
    std::map<std::string, std::map<std::string, std::vector<std::string>>> monthly_schedule;
    // 任务按照负荷顺序先排序, 根据技能匹配负荷最少的医生，不考虑时间窗约束尝试松弛
    // for (auto& job_id : processing.data_set.monthly_job_comprehensive_ranking) {
    for (auto& job_id : processing.data_set.monthly_job_sorted_by_workload) {
        // for (auto& job_id : processing.data_set.monthly_job_sorted_by_pool) {
        auto& job = node.job_map[job_id];
        auto& job_info = processing.data_set.jobs[job_id];
        if (job.status == 1) {
            auto& vec_tmp = monthly_schedule[job_info.date_time_str][job_info.monthly_project_id];
            vec_tmp.insert(vec_tmp.end(), job.assigned_res_vec.begin(), job.assigned_res_vec.end());
            continue;
        }
        auto res_pool = job.dynamic_resource_pool;
        if (job.dynamic_resource_pool.empty()) {
            res_pool[job_info.resource_skill] = job_info.resource_pool_vec;
        }
        auto& res = processing.data_set.resources;
        for (auto& [skill_type, candidate_res] : res_pool) {
            int count = 0;
            // 指派前重新整理医生的负荷情况
            std::ranges::sort(current_workload, [&](auto& a, auto& b) {
                // 1. 开始负荷升序
                if (a.second != b.second) {
                    return a.second < b.second;
                }
                if (sch[a.first].size() != sch[b.first].size()) {
                    return sch[a.first].size() < sch[b.first].size();
                }
                if (res[a.first].scarcity != res[b.first].scarcity) {
                    return res[a.first].scarcity > res[b.first].scarcity;
                }
                return res[a.first].index < res[b.first].index;
            });
            for (auto& [res_id, workload] : current_workload) {
                if (std::ranges::find(candidate_res, res_id) == candidate_res.end()) {
                    continue;
                }
                sch[res_id].emplace_back(job_id);
                if (job_info.resource_label == "MP") {
                    workload += job_info.workload;
                }
                count++;
                monthly_schedule[job_info.date_time_str][job_info.monthly_project_id].emplace_back(res_id);
                if (count >= job_info.resource_num) {
                    break;
                }
            }
        }
    }

    // 模拟分配周和日的任务 遍历每个date
    for (auto date : processing.data_set.scheduling_horizon) {
        std::map<std::string, std::vector<std::string>> weekly_schedule;
        auto weekly_job_dict_tmp = processing.data_set.job_dict[date];
        // 依次选择当日的月班次，提取和指派出对应的周班次
        for (auto& [id_monthly_job, weekly_job_dict] : weekly_job_dict_tmp) {
            if (weekly_job_dict.empty()) {
                continue;
            }
            // 选择单个月排班中被使用的医生，视作当天周任务的医生池
            auto prj_id_tmp = processing.data_set.jobs[id_monthly_job].monthly_project_id;
            auto today_resource_pool = monthly_schedule[date][prj_id_tmp];

            // 遍历所有的周任务
            for (auto& job_id : processing.data_set.weekly_job_sorted_by_workload) {
                if (!weekly_job_dict.contains(job_id)) {
                    continue;
                }
                auto& job = node.job_map[job_id];
                auto& job_info = processing.data_set.jobs[job_id];
                if (job.status == 1) {
                    continue;
                }
                auto res_pool = job.dynamic_resource_pool;
                if (job.dynamic_resource_pool.empty()) {
                    res_pool[job_info.resource_skill] = job_info.resource_pool_vec;
                }
                auto& res = processing.data_set.resources;
                for (auto& [skill_type, candidate_res] : res_pool) {
                    int count = 0;
                    // 指派前重新整理医生的负荷情况
                    std::ranges::sort(current_workload, [&](auto& a, auto& b) {
                        // 1. 开始负荷升序
                        if (a.second != b.second) {
                            return a.second < b.second;
                        }
                        if (res[a.first].scarcity != res[b.first].scarcity) {
                            return res[a.first].scarcity > res[b.first].scarcity;
                        }
                        return res[a.first].index < res[b.first].index;
                    });
                    for (auto& [res_id, workload] : current_workload) {
                        if (std::ranges::find(candidate_res, res_id) == candidate_res.end()) {
                            continue;
                        }
                        if (std::ranges::find(today_resource_pool, res_id) == today_resource_pool.end()) {
                            continue;
                        }
                        if (job_info.resource_label == "PP") {
                            workload += job_info.workload;
                        }
                        count++;
                        weekly_schedule[job_info.weekly_project_id].emplace_back(res_id);
                        if (count >= job_info.resource_num) {
                            break;
                        }
                    }
                }
            }

            // 指派当天的周任务
            for (auto& [id_weekly_job, daily_job_dict] : weekly_job_dict) {
                if (daily_job_dict.empty()) {
                    continue;
                }
                auto daily_prj_id_tmp = processing.data_set.jobs[id_weekly_job].weekly_project_id;
                auto today_daily_resource_pool = weekly_schedule[daily_prj_id_tmp];
                for (auto& job_id : processing.data_set.daily_job_sorted_by_workload) {
                    if (std::ranges::find(daily_job_dict, job_id) == daily_job_dict.end()) {
                        continue;
                    }
                    auto& job = node.job_map[job_id];
                    auto& job_info = processing.data_set.jobs[job_id];
                    if (job.status == 1) {
                        continue;
                    }
                    auto res_pool = job.dynamic_resource_pool;
                    if (job.dynamic_resource_pool.empty()) {
                        res_pool[job_info.resource_skill] = job_info.resource_pool_vec;
                    }

                    for (auto& [skill_type, candidate_res] : res_pool) {
                        int count = 0;
                        // 指派前重新整理医生的负荷情况
                        std::ranges::sort(current_workload, [](auto& a, auto& b) {
                            return a.second < b.second; // 按 value 升序
                        });
                        for (auto& [res_id, workload] : current_workload) {
                            if (std::ranges::find(candidate_res, res_id) == candidate_res.end()) {
                                continue;
                            }
                            if (std::ranges::find(today_daily_resource_pool, res_id) == today_daily_resource_pool.end()) {
                                continue;
                            }
                            if (job_info.resource_label == "SP") {
                                workload += job_info.workload;
                            }
                            count++;
                            if (count >= job_info.resource_num) {
                                break;
                            }
                        }
                    }
                }
            }
        }
    }

    // 使用 lambda 按照 pair 的 second (double) 进行比较
    // auto result = std::minmax_element(current_workload.begin(), current_workload.end(), [](const auto& a, const auto& b) {
    //     return a.second < b.second;
    // });

    double jain_fairness = 0.0;
    double sum_w = 0.0;
    double sum_w2 = 0.0;
    for (const auto& [id, w] : current_workload) {
        sum_w += w;
        sum_w2 += w * w;
    }

    if (sum_w2 <= 0.0) {
        // 所有医生负荷均为 0，视为完全均匀
        jain_fairness = 1.0;
    }
    else {
        auto res_num = static_cast<double>(current_workload.size());
        jain_fairness = (sum_w * sum_w) / (res_num * sum_w2);
    }

    obj1 = ctrl.weight_obj_workload * (1 - jain_fairness);


    // 目标2：松弛的假期占用（基于模拟分配法，只排除休假医生）
    double relaxed_holiday_occupation = 0.0;
    for (auto& [k_res, v_res] : node.resource_map) {
        relaxed_holiday_occupation += v_res.current_holiday_occupation;
    }
    // 直接遍历所有任务，获取更紧的下界
    for (auto job_id : node.job_pool) {
        auto& job = node.job_map[job_id];
        auto& job_info = processing.data_set.jobs[job_id];
        if (job_info.type != "M") {
            continue;
        }
        std::vector<int> task_interval = {job_info.begin_time_int, job_info.end_time_int};
        int task_duration = job_info.end_time_int - job_info.begin_time_int;

        // 遍历任务需要的每种技能
        auto res_pool = job.dynamic_resource_pool;
        if (job.dynamic_resource_pool.empty()) {
            res_pool[job_info.resource_skill] = job_info.resource_pool_vec;
        }
        // 记录不同医生执行该任务所需要占用的假期时间，选取其中最少的
        std::vector<double> current_occupation;
        for (auto& [skill_type, candidate_res] : res_pool) {
            auto required_num = job_info.resource_num;
            int available_count = 0;
            // 在候选池中寻找不处于假期的医生
            for (auto& res_id : candidate_res) {
                auto& res_info = processing.data_set.resources[res_id];
                // 判断医生在该任务期间是否休假（有重叠即视为休假）
                auto occupied_length = CommonUtils::calculate_overlap_interval(task_interval, res_info.holiday_intervals);
                if (occupied_length <= 0) {
                    available_count++;
                    if (available_count >= required_num) {
                        break; // 已经找够了非休假医生
                    }
                }
                else {
                    current_occupation.emplace_back(occupied_length);
                }
            }
            // 如果非休假医生数量不足，产生强制假期占用缺口
            if (available_count < required_num) {
                std::sort(current_occupation.begin(), current_occupation.end());
                for (int idx = 0; idx < required_num - available_count; idx++) {
                    relaxed_holiday_occupation += current_occupation[idx];
                }
            }
        }
    }

    // 将强制假期占用（秒）转换为与 get_lower_bound 一致的量纲，并乘上权重
    // obj2 = ctrl.weight_obj_holiday * relaxed_holiday_occupation / 3600.0;
    if (processing.data_set.total_achievable_holiday_hours > 0.0) {
        obj2 = ctrl.weight_obj_holiday * (relaxed_holiday_occupation / 3600.0) / processing.data_set.total_achievable_holiday_hours;
    }

    // 目标3 规培效果 越大越好
    // 松弛解，所有未完成的规培班次都有规培生
    if (processing.data_set.total_training_efficiency > 0.0) {
        double total_efficiency = 0.0;
        for (auto& [k_job, v_job] : processing.data_set.jobs) {
            auto& job = node.job_map[k_job];
            if (v_job.type != "D") {
                continue;
            }
            if (job.status == 1) {
                for (auto& res_id : job.assigned_res_vec) {
                    if (std::ranges::find(processing.data_set.STR_vec, res_id) != processing.data_set.STR_vec.end()) {
                        total_efficiency += v_job.training_efficiency;
                        break;
                    }
                }
            }
            else {
                total_efficiency += v_job.training_efficiency;
            }
        }
        obj3 = ctrl.weight_obj_training * (1 - total_efficiency / processing.data_set.total_training_efficiency);
    }
    node.partial_lower_bound = {obj1, obj2, obj3};
    node.lower_bound = obj1 + obj2 + obj3;
}


double BranchBound::BoundManager::get_upper_bound() {
    return 0.0;
}


// 子问题入口负责预检查、当周求解及向主问题反馈结果。
void BranchBound::SubSearching::subproblem_alg(SingleNode& node, PreProcessing& processing, Solution& solution, Control& ctrl) {
    // 单个月班次完成指派后，进行可行性校验
    subproblem_precheck(node, processing);
    if (node.benders_cut == 1) {
        return;
    }
    // 当周月池尚未形成时，不调用子问题。
    const std::string week = processing.data_set.jobs.at(node.current_job).week_id;
    if (!node.job_pool_week[week]["M"].empty()) {
        return;
    }
    ++solution.benders_subproblem_calls;
    int result = subproblem_schedule(node, processing, solution, week, ctrl);
    // 只将穷尽失败反馈给主 DFS，超时沿用 searching_end 退出。
    if (result == 1) {
        BoundManager::get_lower_bound(node, processing, ctrl);
    }
    else if (result == 0) {
        node.benders_cut = 1;
        node.benders_cut_week = 1;
    }
}

// 每次子问题调用创建独立搜索器，静态索引在递归中只读共享。
BranchBound::SubSearching::SubSearching(PreProcessing& processing, Solution& solution, Control& ctrl,
                                        const std::string& week)
    : processing(processing), solution(solution), ctrl(ctrl), week(week) {
    // 可变指派由 SearchState 持有，不存放在共享搜索器中。
}

// 子问题求解失败时保留入口，成功时一次性提交整周排程。
int BranchBound::SubSearching::subproblem_schedule(SingleNode& node, PreProcessing& processing,
                                                   Solution& solution, const std::string& week, Control& ctrl) {
    // 构造独立根节点，主任务 current_job 不被子任务选择覆盖。
    SubSearching engine(processing, solution, ctrl, week);
    SearchState state;
    NodeManager::node_copy(node, state.node);
    engine.subproblem_preprocessing(state);
    SubConflict conflict;
    int result = engine.search(state, conflict);
    if (result == 1) {
        // 虚职责仅在完整成功后标记完成，递归中的匹配方案保持可调整。
        auto& daily_pool = state.node.res_pool_week[week]["D"];
        daily_pool.clear();
        for (const auto& [parent, slots] : engine.weekly_slots) {
            std::set<std::string> unique_slots(slots.begin(), slots.end());
            for (const auto& id : unique_slots) {
                auto& job = state.node.job_map.at(id);
                job.status = 1;
                daily_pool.insert(daily_pool.end(), job.assigned_res_vec.begin(), job.assigned_res_vec.end());
            }
        }
        node = std::move(state.node);
    }
    else if (result == 0) {
        solution.last_subproblem_conflict = std::move(conflict);
    }
    // 日志明确区分入口不可行与局部失败，不将超时作为不可行证据。
    CommonUtils::print_local(std::format("[SubSearching] week={} result={} nodes={} empty_domains={}",
                                         week, result, solution.subproblem_nodes, solution.subproblem_empty_domains), ctrl.print_on_branch_info);
    return result;
}

// 预检查单个月任务的可行性（当一组月任务完成后，预先查看子任务是否均有至少一个可用的医生，如果没有则可以剪枝）
void BranchBound::SubSearching::subproblem_precheck(SingleNode& node, PreProcessing& processing) {
    auto& job_info = processing.data_set.jobs.at(node.current_job);
    // 无下层实班次时无需预检查，避免读取时插入空的任务集合。
    if (!processing.data_set.job_structure.contains(job_info.project_id)) {
        return;
    }
    // 如果当前指派的任务是该组任务中的最后一个，则说明该组任务刚好完成指派，其下层资源池已确定
    if (node.job_pool_by_class[job_info.project_id].empty()) {
        // job_structure 已存储下层实班次，逐项检查是否存在可用医生。
        for (const auto& idx_sub_job : processing.data_set.job_structure.at(job_info.project_id)) {
            const auto& sub_job_info = processing.data_set.jobs.at(idx_sub_job);
            auto& sub_job = node.job_map.at(idx_sub_job);
            bool covered = false;
            for (const auto& idx_sub_res : node.res_pool_by_class[job_info.project_id]) {
                // 月池限定人员归属，静态候选池已包含满足该实班次技能要求的医生。
                if (std::ranges::find(sub_job_info.resource_pool_vec, idx_sub_res) == sub_job_info.resource_pool_vec.end()) {
                    continue;
                }
                // 剩余时间窗须完整覆盖实班次，找到一人即可检查下一个任务。
                auto& sub_res = node.resource_map.at(idx_sub_res);
                if (BranchManager::interval_match_check(sub_job, sub_res, processing, sub_job_info.resource_label)) {
                    covered = true;
                    break;
                }
            }
            // 如果不可行则直接剪枝
            if (!covered) {
                node.benders_cut = 1;
                break;
            }
        }
    }
}

// 初始化当周单人实任务与周池名额，基础候选排序仅用于集合比较。
void BranchBound::SubSearching::subproblem_preprocessing(SearchState& state) {
    // 按数据中的周索引构造任务清单，月组顺序不再限制搜索。
    const auto found = processing.data_set.job_week.find(week);
    if (found == processing.data_set.job_week.end()) {
        return;
    }
    for (const auto& [layer, tasks] : found->second) {
        if (layer == "M") {
            continue;
        }
        for (const auto& id : tasks) {
            const auto& info = processing.data_set.jobs.at(id);
            auto& job = state.node.job_map.at(id);
            if (info.label_type == "real") {
                real_tasks.push_back(id);
                const auto* source = &info.resource_pool_vec;
                if (ctrl.guide_on) {
                    source = &ctrl.guide_assignments.at(id).at(info.resource_skill);
                }
                auto& base = base_pools[id];
                const auto pool = state.node.res_pool_by_class.find(info.monthly_project_id);
                if (pool != state.node.res_pool_by_class.end()) {
                    for (const auto& doctor : *source) {
                        if (std::ranges::find(pool->second, doctor) != pool->second.end()) {
                            base.push_back(doctor);
                        }
                    }
                }
                std::ranges::sort(base);
                base.erase(std::unique(base.begin(), base.end()), base.end());
                job.dynamic_resource_pool.clear();
                job.dynamic_resource_pool[info.resource_skill] = base;
                // 已固定的真实指派纳入周池及同班次检查，本次搜索不重新指派。
                if (!job.assigned_res_vec.empty()) {
                    state.used[info.project_id].insert(job.assigned_res_vec.begin(), job.assigned_res_vec.end());
                    if (info.type == "D") {
                        for (const auto& doctor : job.assigned_res_vec) {
                            ++state.daily_use[info.weekly_project_id][doctor];
                        }
                    }
                }
                if (info.type == "D") {
                    weekly_slots[info.weekly_project_id];
                }
            }
            else if (info.type == "W") {
                for (int slot = 0; slot < info.resource_num; ++slot) {
                    weekly_slots[info.weekly_project_id].push_back(id);
                }
                if (job.status == 1) {
                    fixed_virtual[id] = job.assigned_res_vec;
                }
            }
        }
    }
}

// 检查全局搜索预算，非正上限沿用主 DFS 的不限时约定。
bool BranchBound::SubSearching::time_expired() {
    // 两种时间预算均以本次主搜索的起始时刻为准。
    std::chrono::duration<double> elapsed = std::chrono::steady_clock::now() - ctrl.start_time;
    if ((ctrl.max_searching_time > 0 && elapsed.count() >= ctrl.max_searching_time) ||
        (ctrl.searching_time > 0 && elapsed.count() >= ctrl.searching_time && solution.solution_update_time > 0)) {
        ctrl.searching_end = true;
    }
    return ctrl.searching_end;
}

// 从基础池重新筛选，节点复制保证父层候选不随本层变化。
bool BranchBound::SubSearching::refresh_domains(SearchState& state, SubConflict& conflict) {
    // 仅未完成的单人实任务参与空池检查。
    for (const auto& id : real_tasks) {
        auto& job = state.node.job_map.at(id);
        if (!job.assigned_res_vec.empty()) {
            continue;
        }
        const auto& info = processing.data_set.jobs.at(id);
        auto& pool = job.dynamic_resource_pool[info.resource_skill];
        pool.clear();
        for (const auto& doctor : base_pools.at(id)) {
            if (!state.used[info.project_id].contains(doctor) &&
                BranchManager::interval_match_check(job, state.node.resource_map.at(doctor), processing, info.resource_label)) {
                pool.push_back(doctor);
            }
        }
        if (pool.empty()) {
            conflict = SubConflict{};
            conflict.week = week;
            conflict.reason = "empty_domain";
            conflict.tasks.insert(id);
            for (const auto& doctor : base_pools.at(id)) {
                explain_exclusion(state, id, doctor, conflict);
            }
            if (base_pools.at(id).empty()) {
                conflict.exclusions.push_back({id, "", "", "entry_month_pool_empty", "0"});
            }
            ++solution.subproblem_empty_domains;
            solution.last_subproblem_blocker = conflict;
            return false;
        }
    }
    return true;
}

// 全局最小动态池优先，同池任务数量作为平局优先级。
std::string BranchBound::SubSearching::select_task(const SearchState& state) {
    // 每层重新统计规范化动态池，非重叠任务仅影响排序，不产生互斥剪枝。
    std::map<std::vector<std::string>, size_t> frequencies;
    for (const auto& id : real_tasks) {
        const auto& job = state.node.job_map.at(id);
        if (job.assigned_res_vec.empty()) {
            const auto& info = processing.data_set.jobs.at(id);
            ++frequencies[job.dynamic_resource_pool.at(info.resource_skill)];
        }
    }
    std::string selected;
    for (const auto& id : real_tasks) {
        const auto& job = state.node.job_map.at(id);
        if (!job.assigned_res_vec.empty()) {
            continue;
        }
        const auto& info = processing.data_set.jobs.at(id);
        const auto& pool = job.dynamic_resource_pool.at(info.resource_skill);
        bool prefer = selected.empty();
        if (!selected.empty()) {
            const auto& previous = processing.data_set.jobs.at(selected);
            const auto& old_pool = state.node.job_map.at(selected).dynamic_resource_pool.at(previous.resource_skill);
            if (pool.size() != old_pool.size()) {
                prefer = pool.size() < old_pool.size();
            }
            else if (frequencies.at(pool) != frequencies.at(old_pool)) {
                prefer = frequencies.at(pool) > frequencies.at(old_pool);
            }
            else if (info.type != previous.type) {
                prefer = info.type == "W";
            }
            else {
                prefer = id < selected;
            }
        }
        if (prefer) {
            selected = id;
        }
    }
    return selected;
}

// 分支独占状态，只登记一个真实医生，不调用月层专用节点生成逻辑。
BranchBound::SubSearching::SearchState BranchBound::SubSearching::create_child(
    const SearchState& parent, const std::string& task, const std::string& doctor) {
    // 深复制容器，used、daily_use 和决策路径一并隔离。
    SearchState child = parent;
    const auto& info = processing.data_set.jobs.at(task);
    auto& job = child.node.job_map.at(task);
    job.assigned_res_vec = {doctor};
    job.status = 1;
    child.used[info.project_id].insert(doctor);
    child.path.emplace_back(task, doctor);
    if (info.type == "D") {
        ++child.daily_use[info.weekly_project_id][doctor];
    }
    // 复用真实职责的时间、假期和负荷计算。
    auto& resource = child.node.resource_map.at(doctor);
    std::vector<int> interval = {info.begin_time_int, info.end_time_int};
    resource.job_record.push_back({task, info.resource_label});
    IntervalCalculator::intervals_minus(resource.dynamic_intervals, interval);
    resource.current_holiday_occupation += CommonUtils::calculate_overlap_interval(
        interval, processing.data_set.resources.at(doctor).holiday_intervals);
    resource.current_workload += info.workload;
    return child;
}

// 独立增广函数，保持原周池匹配的可重新分配语义。
bool BranchBound::SubSearching::augment(const std::string& doctor,
                                        const std::map<std::string, std::vector<size_t>>& edges, std::vector<std::string>& owner,
                                        std::vector<bool>& visited) {
    // 超时中断匹配，调用方将结果转换为未判定。
    if (time_expired()) {
        return false;
    }
    const auto found = edges.find(doctor);
    if (found == edges.end()) {
        return false;
    }
    for (size_t slot : found->second) {
        if (visited[slot]) {
            continue;
        }
        visited[slot] = true;
        if (owner[slot].empty() || augment(owner[slot], edges, owner, visited)) {
            owner[slot] = doctor;
            return true;
        }
    }
    return false;
}

// 检查周池人数和技能匹配，临时匹配不固定后续指派。
bool BranchBound::SubSearching::complete_weekly_pools(SearchState& state, SubConflict& conflict) {
    // 每个周班次独立匹配，日任务已用医生必须全部进入本周池。
    for (const auto& [parent, slots] : weekly_slots) {
        if (state.daily_use[parent].size() > slots.size()) {
            prefix_conflict(state, "weekly_pool_distinct_doctors_exceed_slots", parent, conflict);
            return false;
        }
        std::map<std::string, std::vector<size_t>> edges;
        for (size_t slot = 0; slot < slots.size(); ++slot) {
            const auto& info = processing.data_set.jobs.at(slots[slot]);
            const auto* source = &info.resource_pool_vec;
            if (ctrl.guide_on) {
                source = &ctrl.guide_assignments.at(info.id).at(info.resource_skill);
            }
            if (fixed_virtual.contains(info.id)) {
                source = &fixed_virtual.at(info.id);
            }
            const auto pool = state.node.res_pool_by_class.find(info.monthly_project_id);
            if (pool == state.node.res_pool_by_class.end()) {
                continue;
            }
            for (const auto& doctor : *source) {
                if (std::ranges::find(pool->second, doctor) != pool->second.end() &&
                    !state.used[info.project_id].contains(doctor)) {
                    edges[doctor].push_back(slot);
                }
            }
        }
        std::vector<std::string> owner(slots.size());
        std::vector<bool> visited(slots.size());
        size_t matched = 0;
        for (const auto& [doctor, count] : state.daily_use[parent]) {
            std::fill(visited.begin(), visited.end(), false);
            if (!augment(doctor, edges, owner, visited)) {
                prefix_conflict(state, "weekly_pool_daily_doctor_matching_failed", parent, conflict);
                return false;
            }
            ++matched;
        }
        for (const auto& [doctor, eligible] : edges) {
            if (matched == slots.size()) {
                break;
            }
            if (state.daily_use[parent].contains(doctor)) {
                continue;
            }
            std::fill(visited.begin(), visited.end(), false);
            if (augment(doctor, edges, owner, visited)) {
                ++matched;
            }
            if (ctrl.searching_end) {
                return false;
            }
        }
        if (matched != slots.size()) {
            prefix_conflict(state, "weekly_pool_skill_matching_failed", parent, conflict);
            return false;
        }
        // 匹配成功才覆盖当前子节点中的虚职责方案。
        for (const auto& id : slots) {
            state.node.job_map.at(id).assigned_res_vec.clear();
        }
        for (size_t slot = 0; slot < slots.size(); ++slot) {
            state.node.job_map.at(slots[slot]).assigned_res_vec.push_back(owner[slot]);
        }
    }
    return true;
}

// 将候选排除原因追溯到具体指派，入口已有占用以深度零标识。
void BranchBound::SubSearching::explain_exclusion(const SearchState& state, const std::string& task,
                                                  const std::string& doctor, SubConflict& conflict) {
    // 本次子 DFS 只增加真实占用，已选任务足以解释新增时间与同班次阻塞。
    const auto& target = processing.data_set.jobs.at(task);
    bool explained = false;
    for (const auto& id : real_tasks) {
        const auto& job = state.node.job_map.at(id);
        if (std::ranges::find(job.assigned_res_vec, doctor) == job.assigned_res_vec.end()) {
            continue;
        }
        const auto& blocker = processing.data_set.jobs.at(id);
        std::string reason;
        if (target.project_id == blocker.project_id) {
            reason = "same_project";
        }
        else if (std::max(target.begin_time_int, blocker.begin_time_int) <
            std::min(target.end_time_int, blocker.end_time_int)) {
            reason = "time_overlap";
        }
        else {
            continue;
        }
        size_t depth = 0;
        for (size_t index = 0; index < state.path.size(); ++index) {
            if (state.path[index].first == id && state.path[index].second == doctor) {
                depth = index + 1;
                conflict.decisions.insert(state.path[index]);
                break;
            }
        }
        conflict.exclusions.push_back({task, doctor, id, reason, std::to_string(depth)});
        explained = true;
    }
    if (!explained) {
        // 历史占用或原始可用区间不足，当前路径不能解除，保留入口依赖。
        conflict.exclusions.push_back({task, doctor, "", "entry_time_unavailable", "0"});
    }
}

// 集合匹配失败暂不缩小冲突，完整前缀在固定入口下是安全的解释。
void BranchBound::SubSearching::prefix_conflict(const SearchState& state, const std::string& reason,
                                                const std::string& task, SubConflict& conflict) {
    // 仅描述当前状态，不写入主问题割池。
    conflict = SubConflict{};
    conflict.reason = reason;
    conflict.week = week;
    conflict.tasks.insert(task);
    conflict.decisions.insert(state.path.begin(), state.path.end());
}

// 汇总分支依赖，详细候选证据由 last_subproblem_blocker 独立保留。
void BranchBound::SubSearching::merge_conflict(SubConflict& target, const SubConflict& source) {
    // 集合合并去重，避免把同一阻塞决策重复传到上层。
    target.tasks.insert(source.tasks.begin(), source.tasks.end());
    target.decisions.insert(source.decisions.begin(), source.decisions.end());
}

// 单人实任务 DFS，失败丢弃子节点，成功回传整份状态。
int BranchBound::SubSearching::search(SearchState& state, SubConflict& conflict) {
    // 前向检查先发现便宜的空池失败，再执行周层技能匹配。
    if (time_expired()) {
        return -1;
    }
    ++solution.subproblem_nodes;
    if (!refresh_domains(state, conflict)) {
        if (time_expired()) {
            return -1;
        }
        return 0;
    }
    if (!complete_weekly_pools(state, conflict)) {
        if (ctrl.searching_end) {
            return -1;
        }
        solution.last_subproblem_blocker = conflict;
        return 0;
    }
    std::string task = select_task(state);
    if (task.empty()) {
        return 1;
    }
    const auto& info = processing.data_set.jobs.at(task);
    const auto& pool = state.node.job_map.at(task).dynamic_resource_pool.at(info.resource_skill);
    // 实际尝试顺序保留日任务复用倾向和常见技能人员优先，不改变集合比较顺序。
    std::vector<std::pair<std::pair<int, int>, std::string>> choices;
    for (const auto& doctor : pool) {
        int reuse_rank = 1;
        if (info.type == "D" && state.daily_use[info.weekly_project_id].contains(doctor)) {
            reuse_rank = 0;
        }
        int scarcity_rank = -processing.data_set.resources.at(doctor).scarcity;
        choices.push_back({{reuse_rank, scarcity_rank}, doctor});
    }
    std::ranges::sort(choices);
    conflict = SubConflict{};
    conflict.week = week;
    conflict.reason = "branches_exhausted";
    conflict.tasks.insert(task);
    // 被上层排除而未进入循环的医生也必须提供解释，不能在上推时遗漏。
    for (const auto& doctor : base_pools.at(task)) {
        if (std::ranges::find(pool, doctor) == pool.end()) {
            explain_exclusion(state, task, doctor, conflict);
        }
    }
    for (const auto& choice : choices) {
        if (time_expired()) {
            return -1;
        }
        SearchState child = create_child(state, task, choice.second);
        SubConflict child_conflict;
        int result = search(child, child_conflict);
        if (result == 1) {
            state = std::move(child);
            return 1;
        }
        if (result == -1) {
            return -1;
        }
        // 本候选失败且已回到父节点，本层选择只在全部候选失败后才被消除。
        child_conflict.decisions.erase({task, choice.second});
        merge_conflict(conflict, child_conflict);
    }
    // 已覆盖基础池所有候选，返回仅依赖祖先决策及固定入口的冲突。
    conflict.exclusions.clear();
    return 0;
}

void BranchBound::IntervalCalculator::intervals_plus(std::vector<std::vector<int>>& intervals, const std::vector<std::vector<int>>& new_intervals) {
    if (new_intervals.empty()) {
        return;
    }

    // 1. 批量追加
    intervals.insert(intervals.end(), new_intervals.begin(), new_intervals.end());

    // 2. 按起点排序
    std::sort(intervals.begin(), intervals.end(),
              [](const std::vector<int>& a, const std::vector<int>& b) {
                  return a[0] < b[0];
              });

    // 3. 合并相邻/重叠区间
    std::vector<std::vector<int>> merged;
    merged.reserve(intervals.size());
    for (const auto& seg : intervals) {
        if (!merged.empty() && seg[0] <= merged.back()[1]) {
            merged.back()[1] = std::max(merged.back()[1], seg[1]);
        }
        else {
            merged.push_back(seg);
        }
    }
    intervals = std::move(merged);
}

std::vector<std::vector<int>> BranchBound::IntervalCalculator::intervals_minus(std::vector<std::vector<int>>& intervals, const std::vector<int>& occupied) {
    int occ_begin = occupied[0];
    int occ_end = occupied[1];
    std::vector<std::vector<int>> remaining; // 扣除后剩余的月可用时段
    std::vector<std::vector<int>> occupied_result; // 被真实占用的时段（交集）

    for (const auto& interval : intervals) {
        int avail_begin = interval[0];
        int avail_end = interval[1];

        // 无交集：原样保留
        if (occ_end <= avail_begin || occ_begin >= avail_end) {
            remaining.push_back(interval);
            continue;
        }

        // 计算真实交集（被占用的时段）
        int overlap_begin = std::max(occ_begin, avail_begin);
        int overlap_end = std::min(occ_end, avail_end);
        if (overlap_begin < overlap_end) {
            occupied_result.push_back({overlap_begin, overlap_end});
        }

        // 左侧剩余
        if (avail_begin < occ_begin) {
            remaining.push_back({avail_begin, std::min(occ_begin, avail_end)});
        }
        // 右侧剩余
        if (occ_end < avail_end) {
            remaining.push_back({std::max(occ_end, avail_begin), avail_end});
        }
    }
    intervals = remaining;
    return occupied_result;
}

void BranchBound::CommonUtils::print_local(const std::string& str, int print_on) {
    if (print_on) {
        std::cout << str << std::endl;
    }
}

int BranchBound::CommonUtils::calculate_overlap_interval(const std::vector<int>& task_interval, std::vector<std::vector<int>>& time_windows) {
    std::vector<int> overlapped_interval = {0, 0};
    int task_st = task_interval[0];
    int task_et = task_interval[1];

    int earliest_overlap_start = -1;
    int total_overlap_duration = 0;

    for (const auto& interval : time_windows) {
        int overlap_st = std::max(task_st, interval[0]);
        int overlap_et = std::min(task_et, interval[1]);

        // 如果存在重叠片段
        if (overlap_et > overlap_st) {
            if (earliest_overlap_start == -1) {
                earliest_overlap_start = overlap_st;
            }
            total_overlap_duration += (overlap_et - overlap_st);
        }
    }
    return total_overlap_duration;
}
