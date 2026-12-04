#include "BranchBound.h"

void BranchBound::main_branch_bound(PreProcessing& processing, DataReader& reader) {
    CommonUtils::print_local("[Info] Start Model: BranchBound", 1);

    // 初始化控制参数
    Control ctrl = Control::initialization(processing, reader);
    // 初始化根节点、全局下界
    SingleNode root_node = NodeManager::root_node_generation(processing, ctrl);
    // 构建初始解、更新全局上界
    SingleNode initial_node = InitialSchedule::main_initial_schedule(root_node, processing, ctrl);
    // 初始化解方案记录
    Solution solution = Solution::initialization(root_node, initial_node);
    // 搜索主函数，递归调用
    bb_searching(root_node, solution, ctrl, processing);
    // 获取搜索后的最优解
    Solution::get_final_solution(solution, bb_solution, ctrl);

    CommonUtils::print_local("[Info] Finish Model: BranchBound\n", 1);
}

BranchBound::Solution BranchBound::Solution::initialization(SingleNode& root_node, SingleNode& feasible_node) {
    Solution solution;
    // 初始全局下界（即理论最优值）
    solution.lower_bound = root_node.lower_bound;
    solution.partial_lower_bound = root_node.partial_lower_bound;
    // 全局上界（当前可行解的目标值）
    solution.upper_bound = feasible_node.lower_bound;
    solution.partial_upper_bound = feasible_node.partial_lower_bound;
    // 记录初始解
    NodeManager::node_copy(feasible_node, solution.best_solution);
    solution.best_solution_record.emplace_back(solution.best_solution);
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
    InitialSchedule::configure(ctrl, reader);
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
            // 子问题超时后立即退出，禁止将尚未完成的排程作为可行解更新。
            if (ctrl.searching_end) {
                return current_node;
            }
            if (sub_node.benders_cut == 1) {
                continue;
            }
            // 子问题提交实际占用后，先刷新剩余月任务再计算下界。
            SubConflict conflict;
            bool check = NodeManager::resource_pool_adjust(sub_node, processing, ctrl);
            if (!check) {
                continue;
            }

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
    const auto& job_info = processing.data_set.jobs.at(current_node.current_job);
    const auto& job = current_node.job_map.at(current_node.current_job);
    const auto& pool = job.dynamic_resource_vec;
    std::vector<SingleBranch> sub_branches;

    // 指引开启时读取当前拆分任务的唯一技能组，并检查指定医生的动态资格。
    if (ctrl.guide_on) {
        SingleBranch sub_branch;
        const auto& doctors = ctrl.guide_assignments.at(current_node.current_job).at(job_info.resource_skill);
        for (const auto& doctor : doctors) {
            if (std::ranges::find(pool, doctor) == pool.end()) {
                CommonUtils::print_local(std::format("[guide] REJECT monthly task={} doctor={} reason=dynamic resource pool",
                                                     current_node.current_job, doctor), ctrl.guide_on);
                return sub_branches;
            }
        }
        sub_branch.y_id_vec = doctors;
        sub_branch.y_skill_map[job_info.resource_skill] = doctors;
        sub_branches.push_back(sub_branch);
        return sub_branches;
    }

    // 每个拆分任务只有一个候选池，直接按需求人数枚举医生组合。
    const int required_num = job_info.resource_num;
    if (required_num > 0 && pool.size() >= static_cast<size_t>(required_num)) {
        std::vector<bool> selector(pool.size(), false);
        std::fill(selector.end() - required_num, selector.end(), true);
        do {
            SingleBranch sub_branch;
            auto selection = selector.cbegin();
            for (const auto& doctor : pool) {
                if (*selection) {
                    sub_branch.y_id_vec.push_back(doctor);
                }
                ++selection;
            }
            sub_branch.y_skill_map[job_info.resource_skill] = sub_branch.y_id_vec;
            sub_branches.push_back(sub_branch);
            if (sub_branches.size() >= ctrl.branch_maximum) {
                break;
            }
        }
        while (std::next_permutation(selector.begin(), selector.end()));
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
            auto& sub_job_pool = processing.data_set.job_structure.at(job_info.project_id);
            for (auto& idx_sub_job : sub_job_pool) {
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
                // 覆盖数量由分支评分按当前任务独立计算。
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
    auto remove_a = to_remove.cbegin();
    for (const auto& a : sub_branches) {
        const bool removed = *remove_a++;
        if (removed) {
            continue;
        }
        auto remove_b = to_remove.begin();
        for (const auto& b : sub_branches) {
            auto removed_b = *remove_b++;
            if (&a == &b || removed_b) {
                continue;
            }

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
            removed_b = true;
        }
    }

    // 移除被支配的分支
    std::vector<SingleBranch> filtered;
    auto removal = to_remove.cbegin();
    for (const auto& sub_branch : sub_branches) {
        if (!*removal) {
            filtered.push_back(sub_branch);
        }
        ++removal;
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
                    covered_num += count_covered_subjobs(current_node, current_node.current_job, res_id, processing);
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
        auto metrics = branch_metrics.cbegin();
        for (auto& sub_branch : sub_branches) {
            const auto& branch_metric = *metrics++;
            std::map<std::string, double> score;
            sub_branch.branch_score = 0.0;
            for (const auto& [name, metric_weight] : weight) {
                const auto& bounds = maxmin_score.at(name);
                const double value = branch_metric.at(name);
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
                sub_branch.branch_score += metric_weight * score.at(name);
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


BranchBound::SingleNode BranchBound::NodeManager::root_node_generation(PreProcessing& processing, Control& ctrl) {
    SingleNode root_node;
    root_node.node_type = "root";
    for (auto& [k, v] : processing.data_set.projects) {
        ProjectDecision prj;
        prj.index = v.index;
        prj.id = v.id;
        root_node.project_map[k] = prj;
    }
    for (auto& [k, v] : processing.data_set.resources) {
        ResourceDecision res;
        res.index = v.index;
        res.id = v.id;
        // res.dynamic_monthly_intervals = v.intervals;
        res.dynamic_intervals = v.intervals;
        root_node.resource_map[k] = res;
    }
    for (auto& [k, v] : processing.data_set.jobs) {
        JobDecision job;
        job.index = v.index;
        job.id = v.id;
        job.dynamic_resource_vec = v.resource_pool_vec;
        root_node.job_map[k] = job;
    }
    root_node.job_pool = processing.data_set.monthly_job_comprehensive_ranking;
    root_node.job_pool_week = processing.data_set.job_week;
    root_node.job_pool_by_class = processing.data_set.monthly_job_class;

    // 计算初始节点下界
    BoundManager::get_lower_bound(root_node, processing, ctrl);
    return root_node;
}

// 按实任务技能固定月层登记身份，在搜索末端补全月虚班次，失败则继续换人。
// 当前仅完成实班次和月虚班次，周虚班次及完整初始解登记尚未接入。
BranchBound::SingleNode BranchBound::InitialSchedule::main_initial_schedule(const SingleNode& root_node, PreProcessing& processing, Control& ctrl) {
    SingleNode feasible_node;
    const auto& real_jobs = processing.data_set.real_job;

    // 步骤 1. 按完整技能集合及职责定位唯一月层需求项，固定医生登记身份。
    std::map<std::string, std::string> monthly_tasks;
    for (const auto& job_id : real_jobs) {
        const auto& job_info = processing.data_set.jobs.at(job_id);
        if (job_info.type == "M") {
            monthly_tasks[job_id] = job_id;
            continue;
        }
        const auto parent = processing.data_set.original_jobs.find(job_info.monthly_project_id);
        if (parent != processing.data_set.original_jobs.end()) {
            const std::set<std::string> skills(
                job_info.resource_skill.begin(), job_info.resource_skill.end());
            for (const auto& task : parent->second.job_class) {
                const auto& monthly_job_info = processing.data_set.jobs.at(task);
                const std::set<std::string> monthly_skills(
                    monthly_job_info.resource_skill.begin(),
                    monthly_job_info.resource_skill.end());
                if (monthly_job_info.label_type == "virtual" &&
                    monthly_job_info.resource_label == job_info.resource_label &&
                    monthly_skills == skills) {
                    monthly_tasks[job_id] = task;
                }
            }
        }
    }

    // 步骤 2. 初始化搜索状态，每个位置保存指派前节点和下一名待尝试医生的位置。
    // 将实班次的静态资源向量直接复制到动态资源向量。
    std::vector<SingleNode> current_nodes(real_jobs.size() + 1);
    std::vector<size_t> next_doctor(real_jobs.size(), 0);
    NodeManager::node_copy(root_node, current_nodes.front());
    for (const auto& job_id : real_jobs) {
        const auto& job_info = processing.data_set.jobs.at(job_id);
        current_nodes.front().job_map.at(job_id).dynamic_resource_vec =
            job_info.resource_pool_vec;
    }

    size_t position = 0;
    bool found = false;

    // 步骤 3. 迭代搜索，按当前位置执行末端月池匹配、实班次指派及子节点前向检查。
    while (true) {
        auto& node = current_nodes[position];

        // 步骤 3.1. 检查全局时限。
        if (time_expired(ctrl)) {
            break;
        }

        // 步骤 3.2. 到达实班次搜索末端后，在独立候选节点中补全月虚班次。
        // 所有月池均匹配成功才结束搜索，失败则丢弃本次月池结果并回退实班次。
        if (position == real_jobs.size()) {
            if (virtual_job_assign(node, processing, ctrl)) {
                found = true;
                break;
            }
            if (ctrl.searching_end || position == 0) {
                break;
            }
            --position;
            continue;
        }

        const auto& job_id = real_jobs[position];
        const auto& job_info = processing.data_set.jobs.at(job_id);
        const auto& pool = node.job_map.at(job_id).dynamic_resource_vec;
        auto& doctor_position = next_doctor[position];

        // 步骤 3.3. 未到搜索末端时，当前候选耗尽触发回溯。
        // 上一位置的节点未被修改，因此时间窗、负荷和任务记录一并恢复。
        if (doctor_position >= pool.size()) {
            doctor_position = 0;
            if (position == 0) {
                break;
            }
            --position;
            continue;
        }

        // 步骤 3.4. 尝试当前实班次的下一名医生，在下一位置节点中更新实际占用。
        const auto& doctor = pool[doctor_position];
        ++doctor_position;
        auto& child = current_nodes[position + 1];
        NodeManager::node_copy(node, child);
        auto& job = child.job_map.at(job_id);
        job.assigned_res_vec = {doctor};
        job.status = 1;
        NodeManager::real_resource_assignment(child, job_id, doctor, processing);
        std::erase(child.job_pool, job_id);
        std::erase(child.job_pool_week[job_info.week_id][job_info.type], job_id);
        std::erase(child.job_pool_by_class[job_info.project_id], job_id);

        // 步骤 3.5. 按实任务技能登记到固定月虚需求项，同身份复用不重复占名额。
        if (job_info.type != "M") {
            auto& registered = child.job_map.at(monthly_tasks.at(job_id)).assigned_res_vec;
            if (std::ranges::find(registered, doctor) == registered.end()) {
                registered.push_back(doctor);
            }
        }

        // 步骤 3.6. 刷新子节点全部未完成实班次的资源池，并检查空池。
        // 已完成任务不再刷新，候选须满足固定身份、月层人数和实际时间约束。
        bool empty_pool = false;
        size_t job_position = 0;
        for (const auto& child_job_id : real_jobs) {
            // 跳过包括当前已指派任务在内的全部已完成任务。
            const bool assigned_position = job_position <= position;
            ++job_position;
            if (assigned_position) {
                continue;
            }

            const auto& child_job_info = processing.data_set.jobs.at(child_job_id);
            const auto& monthly_task = monthly_tasks.at(child_job_id);
            const auto& monthly_job_info = processing.data_set.jobs.at(monthly_task);
            const auto& registered = child.job_map.at(monthly_task).assigned_res_vec;
            auto& child_job = child.job_map.at(child_job_id);
            auto& child_pool = child_job.dynamic_resource_vec;
            child_pool.clear();

            for (const auto& child_doctor : child_job_info.resource_pool_vec) {
                if (std::ranges::find(
                        monthly_job_info.resource_pool_vec, child_doctor) ==
                    monthly_job_info.resource_pool_vec.end()) {
                    continue;
                }

                const bool reused =
                    std::ranges::find(registered, child_doctor) != registered.end();

                if (!reused && registered.size() >=
                    static_cast<size_t>(monthly_job_info.resource_num)) {
                    continue;
                }

                bool other_identity = false;
                for (const auto& task :
                     processing.data_set.original_jobs.at(monthly_job_info.project_id).job_class) {
                    const auto& assigned = child.job_map.at(task).assigned_res_vec;
                    if (task != monthly_task &&
                        std::ranges::find(assigned, child_doctor) != assigned.end()) {
                        other_identity = true;
                        break;
                    }
                }

                if (other_identity) {
                    continue;
                }

                if (BranchManager::interval_match_check(
                    child_job, child.resource_map.at(child_doctor),
                    processing, child_job_info.resource_label)) {
                    child_pool.push_back(child_doctor);
                }
            }

            // 优先复用同身份已登记医生，减少新增人数。
            std::stable_sort(
                child_pool.begin(), child_pool.end(),
                [&](const std::string& left, const std::string& right) {
                    const bool left_used =
                        std::ranges::find(registered, left) != registered.end();
                    const bool right_used =
                        std::ranges::find(registered, right) != registered.end();
                    const bool prefer = left_used && !right_used;
                    return prefer;
                });

            if (child_pool.empty()) {
                empty_pool = true;
            }
        }

        // 子节点不可行，直接尝试当前节点的下一名候选医生。
        if (empty_pool) {
            continue;
        }

        // 步骤 3.7. 前进并重置新位置的枚举进度。
        ++position;
        if (position < real_jobs.size()) {
            next_doctor[position] = 0;
        }
    }

    // 步骤 4. 处理搜索退出结果，区分超时与无法同时完成实班次和月池的搜索穷尽。
    if (!found) {
        if (ctrl.searching_end) {
            throw std::runtime_error("[Error] Time out in searching initial solution");
        }
    }
    else {
        feasible_node = current_nodes[position];
        BoundManager::get_lower_bound(feasible_node, processing, ctrl);
        CommonUtils::print_local("[Info] Initial solution obtained", 1);
    }
    return feasible_node;
}

// 按目标月虚任务的技能选择补充医生，仅回溯新增人员，不迁移已登记医生的身份。
bool BranchBound::InitialSchedule::virtual_job_assign(SingleNode& node, PreProcessing& processing, Control& ctrl) {
    // 步骤 1. 检查现有登记并选择尚未补足的月虚需求项。
    if (time_expired(ctrl)) {
        return false;
    }
    std::string selected;
    std::map<std::string, size_t> registration_count;
    for (const auto& [parent, original] : processing.data_set.original_jobs) {
        if (original.type != "M") {
            continue;
        }
        std::set<std::string> used;
        for (const auto& task : original.job_class) {
            const auto& info = processing.data_set.jobs.at(task);
            const auto& assigned = node.job_map.at(task).assigned_res_vec;
            if (info.resource_num < 0 || assigned.size() > static_cast<size_t>(info.resource_num)) {
                return false;
            }
            for (const auto& doctor : assigned) {
                if (!used.insert(doctor).second ||
                    std::ranges::find(info.resource_pool_vec, doctor) == info.resource_pool_vec.end()) {
                    return false;
                }
                ++registration_count[doctor];
            }
            if (selected.empty() && info.label_type == "virtual" && assigned.size() < static_cast<size_t>(info.resource_num)) {
                selected = task;
            }
        }
    }

    // 步骤 2. 全部月虚名额填满后统一提交任务状态和月层继承池。
    if (selected.empty()) {
        if (time_expired(ctrl)) {
            return false;
        }
        for (const auto& [parent, original] : processing.data_set.original_jobs) {
            if (original.type != "M") {
                continue;
            }
            auto& pool = node.res_pool_by_class[parent];
            pool.clear();
            for (const auto& task : original.job_class) {
                const auto& info = processing.data_set.jobs.at(task);
                if (info.label_type == "virtual") {
                    auto& job = node.job_map.at(task);
                    pool.insert(pool.end(), job.assigned_res_vec.begin(), job.assigned_res_vec.end());
                    job.status = 1;
                    std::erase(node.job_pool, task);
                    std::erase(node.job_pool_week[info.week_id][info.type], task);
                    std::erase(node.job_pool_by_class[info.project_id], task);
                }
            }
        }
        return true;
    }

    // 步骤 3. 从目标任务的静态池补人，不检查虚任务时间，不重复占据本月实例其他名额。
    const auto& info = processing.data_set.jobs.at(selected);
    std::set<std::string> used;
    for (const auto& task : processing.data_set.original_jobs.at(info.project_id).job_class) {
        const auto& assigned = node.job_map.at(task).assigned_res_vec;
        used.insert(assigned.begin(), assigned.end());
    }
    auto pool = info.resource_pool_vec;
    for (const auto& doctor : pool) {
        registration_count[doctor];
    }
    std::stable_sort(pool.begin(), pool.end(), [&](const std::string& left, const std::string& right) {
        bool fewer = registration_count.at(left) < registration_count.at(right);
        return fewer;
    });
    for (const auto& doctor : pool) {
        if (time_expired(ctrl)) {
            return false;
        }
        if (used.contains(doctor)) {
            continue;
        }
        SingleNode child;
        NodeManager::node_copy(node, child);
        child.job_map.at(selected).assigned_res_vec.push_back(doctor);
        if (virtual_job_assign(child, processing, ctrl)) {
            node = std::move(child);
            return true;
        }
    }
    return false;
}


// 总开关关闭全部初始解功能，启用后再读取分支模式。
void BranchBound::InitialSchedule::configure(Control& ctrl, DataReader& reader) {
    // 总开关优先，关闭时清除旧提示并忽略全部初始解子参数。
    const auto& parameters = reader.data_set.global_parameter_dict;
    ctrl.initial_on = false;
    ctrl.initial_schedule_mode = 0;
    ctrl.initial_assignments.clear();
    ctrl.initial_fixed_tasks.clear();
    ctrl.initial_failure.clear();
    if (parameters.contains("initial_on")) {
        const auto& value = parameters.at("initial_on");
        if (value != "0" && value != "1") {
            throw std::runtime_error("initial_on must be 0 or 1.");
        }
        ctrl.initial_on = value == "1";
    }
    if (!ctrl.initial_on) {
        return;
    }
    if (parameters.contains("initial_schedule_mode")) {
        ctrl.initial_schedule_mode = std::stoi(parameters.at("initial_schedule_mode"));
    }
    if (parameters.contains("initial_fixed_ratio")) {
        ctrl.initial_fixed_ratio = std::stod(parameters.at("initial_fixed_ratio"));
    }
    if (ctrl.initial_schedule_mode < 0 || ctrl.initial_schedule_mode > 2 ||
        !(ctrl.initial_fixed_ratio >= 0 && ctrl.initial_fixed_ratio < 1)) {
        throw std::runtime_error("initial_schedule_mode must be 0/1/2; initial_fixed_ratio must be in [0,1).");
    }
}


// 生成可行的初始解分支并优先尝试，固定任务只保留初始解对应的分支。
void BranchBound::InitialSchedule::branch_adjust(const SingleNode& node, std::vector<SingleBranch>& branches,
                                                 const std::string& task, PreProcessing& processing, Control& ctrl) {
    // 指引验证独立于两种搜索模式，关闭模式保持原分支行为。
    if (!ctrl.initial_on || ctrl.guide_on || ctrl.initial_schedule_mode == 0 || !ctrl.initial_assignments.contains(task)) {
        return;
    }
    bool fixed = ctrl.initial_schedule_mode == 2 && ctrl.initial_fixed_tasks.contains(task);
    const auto& job_info = processing.data_set.jobs.at(task);
    const auto& doctors = ctrl.initial_assignments.at(task).at(job_info.resource_skill);
    const auto& pool = node.job_map.at(task).dynamic_resource_vec;
    SingleBranch preferred;
    preferred.x_id = task;
    preferred.y_id_vec = doctors;
    preferred.y_skill_map[job_info.resource_skill] = doctors;
    bool feasible = true;
    for (const auto& doctor : doctors) {
        if (std::ranges::find(pool, doctor) == pool.end()) {
            feasible = false;
        }
    }
    if (fixed) {
        branches.clear();
    }
    if (!feasible) {
        return;
    }
    // 在已有筛选和排序之后插入，防止初始解分支被数量限制或相似分支筛掉。
    auto expected = preferred.y_id_vec;
    std::ranges::sort(expected);
    std::erase_if(branches, [&](const SingleBranch& branch) {
        auto actual = branch.y_id_vec;
        std::ranges::sort(actual);
        bool same = actual == expected;
        return same;
    });
    branches.insert(branches.begin(), std::move(preferred));
}

// 固定周虚职责仅限制匹配，不登记实际工作或占用。
void BranchBound::InitialSchedule::subproblem_prepare(SingleNode& node, PreProcessing& processing, Control& ctrl) {
    // 月虚职责由主 DFS 的固定分支控制，周虚职责由子 DFS 匹配入口控制。
    if (!ctrl.initial_on || ctrl.guide_on) {
        return;
    }
    for (const auto& id : ctrl.initial_fixed_tasks) {
        const auto& job_info = processing.data_set.jobs.at(id);
        if (job_info.type == "W" && job_info.label_type == "virtual" && job_info.week_id == node.sub_week) {
            node.sub_fixed_virtual[id] = ctrl.initial_assignments.at(id).at(job_info.resource_skill);
        }
    }
}


// 初始解阶段使用从主搜索起点计算的最大时限，超时保持未判定语义。
bool BranchBound::InitialSchedule::time_expired(Control& ctrl) {
    // 不使用 searching_time，避免首个实班次方案受完整解的软停止条件影响。
    if (ctrl.searching_end) {
        return true;
    }
    if (ctrl.max_searching_time > 0) {
        std::chrono::duration<double> elapsed = std::chrono::steady_clock::now() - ctrl.start_time;
        if (elapsed.count() >= ctrl.max_searching_time) {
            ctrl.searching_end = true;
        }
    }
    return ctrl.searching_end;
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

    // 更新子节点资源，实职责统一使用共用的资源记账函数。
    for (auto& [skill_type, res_id_vec] : sub_branch.y_skill_map) {
        for (auto& res_id : res_id_vec) {
            auto& identity_label = job_info.resource_label;
            if (identity_label == "MP") {
                real_resource_assignment(sub_node, current_node.current_job, res_id, processing);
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

    // 更新子节点信息
    std::erase(sub_node.job_pool, job.id);
    std::erase(sub_node.job_pool_week[job_info.week_id][job_info.type], job.id);
    std::erase(sub_node.job_pool_by_class[job_info.project_id], job.id);

    if (sub_node.job_pool.empty()) {
        sub_node.node_type = "leaf";
    }
    return sub_node;
}


// 完整复制节点，包括子搜索辅助属性，覆盖目标中的旧容器内容。
void BranchBound::NodeManager::node_copy(const SingleNode& original_node, SingleNode& copy_node) {
    // 所有属性采用值语义，父节点与兄弟节点之间不共享可变容器。
    copy_node = original_node;
}

// 主子 DFS 共用实职责的资源记账，虚职责不调用本函数。
void BranchBound::NodeManager::real_resource_assignment(SingleNode& node, const std::string& task,
                                                        const std::string& doctor, PreProcessing& processing) {
    // 按实任务登记记录并扣减实际占用。
    const auto& job_info = processing.data_set.jobs.at(task);
    auto& resource = node.resource_map.at(doctor);
    std::vector<int> interval = {job_info.begin_time_int, job_info.end_time_int};
    resource.job_record.push_back({task, job_info.resource_label});
    resource.job_record_by_date[job_info.date_time_str]["full_check"].emplace_back(task);
    IntervalCalculator::intervals_minus(resource.dynamic_intervals, interval);
    // 同步累计假期占用与工作负荷。
    resource.current_holiday_occupation += CommonUtils::calculate_overlap_interval(
        interval, processing.data_set.resources.at(doctor).holiday_intervals);
    resource.current_workload += job_info.workload;
}

void BranchBound::NodeManager::job_sequence_adjust(SingleNode& current_node, PreProcessing& processing) {
    current_node.current_job = current_node.job_pool[0];
    if (current_node.current_job == "LS2_20260401_role:Third_line") {
        int ss = 0;
    }
}

// 按搜索范围批量重建候选，主问题和子问题分别保留原有约束与失败语义。
bool BranchBound::NodeManager::resource_pool_adjust(SingleNode& node, PreProcessing& processing, Control& ctrl, bool is_subproblem) {
    // 按搜索模式选取任务列表，不改变节点中主问题和子问题的任务范围。
    std::vector<std::string> task_pool;
    if (is_subproblem) {
        task_pool = node.sub_real_tasks;
    }
    else {
        task_pool = node.job_pool;
    }
    // 直接按任务编号遍历，不再维护任务数量和位置索引。
    for (const auto& idx_job : task_pool) {
        auto& job = node.job_map.at(idx_job);
        if (is_subproblem) {
            if (!job.assigned_res_vec.empty()) {
                continue;
            }
        }
        else if (job.status == 1) {
            continue;
        }
        const auto& job_info = processing.data_set.jobs.at(idx_job);
        // 每次从基础候选重建，避免沿用父节点的动态候选和排序结果。
        auto& pool = job.dynamic_resource_vec;
        pool.clear();
        if (is_subproblem) {
            const auto& base = node.sub_base_pools.at(idx_job);
            for (const auto& doctor : base) {
                auto& resource = node.resource_map.at(doctor);
                bool class_match = !node.sub_used[job_info.project_id].contains(doctor);
                if (!class_match) {
                    continue;
                }
                bool time_match = BranchManager::interval_match_check(job, resource, processing, job_info.resource_label);
                if (!time_match) {
                    continue;
                }
                pool.push_back(doctor);
            }
        }
        else {
            const auto& base = job_info.resource_pool_vec;
            for (const auto& doctor : base) {
                auto& resource = node.resource_map.at(doctor);
                bool class_match = BranchManager::class_match_check(node, job, resource, processing);
                if (!class_match) {
                    continue;
                }
                bool time_match = BranchManager::interval_match_check(job, resource, processing, job_info.resource_label);
                if (!time_match) {
                    continue;
                }
                pool.push_back(doctor);
            }
        }

        // 主问题先检查所需人数，再按当日记录数量和人员索引排序。
        if (pool.size() < static_cast<size_t>(job_info.resource_num)) {
            node.benders_cut = 1;
            CommonUtils::print_local(std::format("[Info] Insufficient resource pool for: {}", idx_job), ctrl.print_on_branch_info);
            return false;
        }
        std::stable_sort(pool.begin(), pool.end(), [&](const auto& left, const auto& right) {
            const auto& a = node.resource_map.at(left);
            const auto& b = node.resource_map.at(right);
            const auto date_a = a.job_record_by_date.find(job_info.date_time_str);
            const auto date_b = b.job_record_by_date.find(job_info.date_time_str);
            for (const auto& category : {"full_check", "partial_check"}) {
                size_t count_a = 0;
                size_t count_b = 0;
                if (date_a != a.job_record_by_date.end()) {
                    const auto found = date_a->second.find(category);
                    if (found != date_a->second.end()) {
                        count_a = found->second.size();
                    }
                }
                if (date_b != b.job_record_by_date.end()) {
                    const auto found = date_b->second.find(category);
                    if (found != date_b->second.end()) {
                        count_b = found->second.size();
                    }
                }
                if (count_a != count_b) {
                    bool preferred = count_a < count_b;
                    return preferred;
                }
            }
            bool preferred = a.index < b.index;
            return preferred;
        });
    }
    return true;
}

// 按指定月任务计算下层覆盖数量，评分不读取其他任务留下的共享计数。
int BranchBound::BranchManager::count_covered_subjobs(const SingleNode& node, const std::string& task_id,
                                                      const std::string& doctor_id, const PreProcessing& processing) {
    // 获取当前任务的下层实任务和医生剩余时间窗。
    const auto& job_info = processing.data_set.jobs.at(task_id);
    const auto found = processing.data_set.job_structure.find(job_info.project_id);
    int count = 0;
    if (found == processing.data_set.job_structure.end()) {
        return count;
    }
    const auto& resource = node.resource_map.at(doctor_id);
    // 每个下层任务只计数一次，不合并不同医生的覆盖贡献。
    for (const auto& id : found->second) {
        const auto& child = processing.data_set.jobs.at(id);
        for (const auto& interval : resource.dynamic_intervals) {
            if (interval[0] <= child.begin_time_int && child.end_time_int <= interval[1]) {
                ++count;
                break;
            }
        }
    }
    return count;
}


bool BranchBound::SolutionManager::check_solution(SingleNode& current_node, Solution& solution) {
    if (current_node.node_type == "leaf") {
        // 记录可行解次数
        solution.solution_count++;
        // 更新最优解
        if (current_node.lower_bound < solution.upper_bound) {
            NodeManager::node_copy(current_node, solution.best_solution);
            solution.solution_update_time++;
            CommonUtils::print_local(std::format("[Info] Solution updated ({}th): {:.2f} -> {:.2f}",
                                                 solution.solution_update_time, solution.upper_bound, solution.best_solution.lower_bound), 1);
            solution.best_solution_record.emplace_back(solution.best_solution);
            solution.partial_upper_bound = solution.best_solution.partial_lower_bound;
            solution.upper_bound = solution.best_solution.lower_bound;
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
        const auto& candidate_res = job.dynamic_resource_vec;
        auto& res = processing.data_set.resources;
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
                const auto& candidate_res = job.dynamic_resource_vec;
                auto& res = processing.data_set.resources;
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
                    const auto& candidate_res = job.dynamic_resource_vec;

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

        // 直接读取当前拆分任务的动态候选医生
        const auto& candidate_res = job.dynamic_resource_vec;
        // 记录不同医生执行该任务所需要占用的假期时间，选取其中最少的
        std::vector<double> current_occupation;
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
            // 防止独立调用下界时对人数不足的候选池越界访问。
            const int shortage = required_num - available_count;
            if (current_occupation.size() < static_cast<size_t>(shortage)) {
                node.benders_cut = 1;
                return;
            }
            std::sort(current_occupation.begin(), current_occupation.end());
            for (int idx = 0; idx < shortage; idx++) {
                relaxed_holiday_occupation += current_occupation[idx];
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
    if (result == 0) {
        node.benders_cut = 1;
        node.benders_cut_week = 1;
    }
}

// 子问题求解失败时保留入口，成功时一次性提交整周排程。
int BranchBound::SubSearching::subproblem_schedule(SingleNode& node, PreProcessing& processing,
                                                   Solution& solution, const std::string& week, Control& ctrl) {
    // 构造独立根节点，主任务 current_job 不被子任务选择覆盖。
    SingleNode sub_node;
    NodeManager::node_copy(node, sub_node);
    original_node_generation(sub_node, processing, week, ctrl);
    InitialSchedule::subproblem_prepare(sub_node, processing, ctrl);
    SubConflict conflict;
    int result = bb_searching(sub_node, solution, ctrl, processing, conflict);
    if (result == 1) {
        // 虚职责仅在完整成功后标记完成，递归中的匹配方案保持可调整。
        auto& daily_pool = sub_node.res_pool_week[week]["D"];
        daily_pool.clear();
        for (const auto& [parent, slots] : sub_node.sub_weekly_slots) {
            std::set<std::string> unique_slots(slots.begin(), slots.end());
            for (const auto& id : unique_slots) {
                auto& job = sub_node.job_map.at(id);
                job.status = 1;
                daily_pool.insert(daily_pool.end(), job.assigned_res_vec.begin(), job.assigned_res_vec.end());
            }
        }
        subproblem_state_clear(sub_node);
        node = std::move(sub_node);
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

// 清理子问题辅助状态，使已提交节点仅保留实际排程结果。
void BranchBound::SubSearching::subproblem_state_clear(SingleNode& node) {
    // 入口上下文与分支统计必须同步清理，防止下一次入口继承旧路径。
    node.sub_week.clear();
    node.sub_real_tasks.clear();
    node.sub_base_pools.clear();
    node.sub_weekly_slots.clear();
    node.sub_fixed_virtual.clear();
    node.sub_used.clear();
    node.sub_daily_use.clear();
    node.sub_path.clear();
}

// 初始化当周单人实任务与周池名额，基础候选排序仅用于集合比较。
void BranchBound::SubSearching::original_node_generation(SingleNode& node, PreProcessing& processing,
                                                         const std::string& week, Control& ctrl) {
    // 每次入口重新构造辅助状态，不沿用上一周的路径或临时匹配。
    subproblem_state_clear(node);
    node.sub_week = week;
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
            const auto& job_info = processing.data_set.jobs.at(id);
            auto& job = node.job_map.at(id);
            if (job_info.label_type == "real") {
                node.sub_real_tasks.push_back(id);
                // 按指引开关引用对应候选池，不复制或修改原池。
                const auto& source = [&]() -> const std::vector<std::string>& {
                    if (ctrl.guide_on) {
                        return ctrl.guide_assignments.at(id).at(job_info.resource_skill);
                    }
                    return job_info.resource_pool_vec;
                }();
                auto& base = node.sub_base_pools[id];
                const auto pool = node.res_pool_by_class.find(job_info.monthly_project_id);
                if (pool != node.res_pool_by_class.end()) {
                    for (const auto& doctor : source) {
                        if (std::ranges::find(pool->second, doctor) != pool->second.end()) {
                            base.push_back(doctor);
                        }
                    }
                }
                std::ranges::sort(base);
                base.erase(std::unique(base.begin(), base.end()), base.end());
                job.dynamic_resource_vec = base;
                // 已固定的真实指派纳入周池及同班次检查，本次搜索不重新指派。
                if (!job.assigned_res_vec.empty()) {
                    node.sub_used[job_info.project_id].insert(job.assigned_res_vec.begin(), job.assigned_res_vec.end());
                    if (job_info.type == "D") {
                        for (const auto& doctor : job.assigned_res_vec) {
                            ++node.sub_daily_use[job_info.weekly_project_id][doctor];
                        }
                    }
                }
                if (job_info.type == "D") {
                    node.sub_weekly_slots[job_info.weekly_project_id];
                }
            }
            else if (job_info.type == "W") {
                for (int slot = 0; slot < job_info.resource_num; ++slot) {
                    node.sub_weekly_slots[job_info.weekly_project_id].push_back(id);
                }
                if (job.status == 1) {
                    node.sub_fixed_virtual[id] = job.assigned_res_vec;
                }
            }
        }
    }
}

// 检查全局搜索预算，非正上限沿用主 DFS 的不限时约定。
bool BranchBound::SubSearching::time_expired(Solution& solution, Control& ctrl) {
    // 两种时间预算均以本次主搜索的起始时刻为准。
    std::chrono::duration<double> elapsed = std::chrono::steady_clock::now() - ctrl.start_time;
    if ((ctrl.max_searching_time > 0 && elapsed.count() >= ctrl.max_searching_time) ||
        (ctrl.searching_time > 0 && elapsed.count() >= ctrl.searching_time && solution.solution_update_time > 0)) {
        ctrl.searching_end = true;
    }
    return ctrl.searching_end;
}

// 全局最小动态池优先，同池任务数量作为平局优先级。
std::string BranchBound::SubSearching::job_sequence_adjust(const SingleNode& node, PreProcessing& processing) {
    // 每层重新统计规范化动态池，非重叠任务仅影响排序，不产生互斥剪枝。
    std::map<std::vector<std::string>, size_t> frequencies;
    for (const auto& id : node.sub_real_tasks) {
        const auto& job = node.job_map.at(id);
        if (job.assigned_res_vec.empty()) {
            ++frequencies[job.dynamic_resource_vec];
        }
    }
    std::string selected;
    for (const auto& id : node.sub_real_tasks) {
        const auto& job = node.job_map.at(id);
        if (!job.assigned_res_vec.empty()) {
            continue;
        }
        const auto& job_info = processing.data_set.jobs.at(id);
        const auto& pool = job.dynamic_resource_vec;
        bool prefer = selected.empty();
        if (!selected.empty()) {
            const auto& previous = processing.data_set.jobs.at(selected);
            const auto& old_pool = node.job_map.at(selected).dynamic_resource_vec;
            if (pool.size() != old_pool.size()) {
                prefer = pool.size() < old_pool.size();
            }
            else if (frequencies.at(pool) != frequencies.at(old_pool)) {
                prefer = frequencies.at(pool) > frequencies.at(old_pool);
            }
            else if (job_info.type != previous.type) {
                prefer = job_info.type == "W";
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

// 为选中的实任务生成统一的单人分支，保留全部候选。
std::vector<BranchBound::SingleBranch> BranchBound::SubSearching::branch_generation(
    const SingleNode& node, const std::string& task, PreProcessing& processing) {
    // 分支显式携带任务编号，不修改主问题的任务游标。
    const auto& job_info = processing.data_set.jobs.at(task);
    std::vector<SingleBranch> branches;
    for (const auto& doctor : node.job_map.at(task).dynamic_resource_vec) {
        SingleBranch branch;
        branch.x_id = task;
        branch.y_id_vec = {doctor};
        branch.y_skill_map[job_info.resource_skill] = {doctor};
        branches.push_back(std::move(branch));
    }
    return branches;
}

// 沿用原子 DFS 的字典序优先级，不引入主问题的分支筛选。
void BranchBound::SubSearching::branch_sort(const SingleNode& node, std::vector<SingleBranch>& branches,
                                            PreProcessing& processing) {
    // 优先复用本周池的日任务医生，再比较稀缺度及医生编号。
    std::ranges::sort(branches, [&](const SingleBranch& left, const SingleBranch& right) {
        const auto& job_info = processing.data_set.jobs.at(left.x_id);
        const auto& left_doctor = left.y_id_vec.front();
        const auto& right_doctor = right.y_id_vec.front();
        bool left_reuse = false;
        bool right_reuse = false;
        const auto used = node.sub_daily_use.find(job_info.weekly_project_id);
        if (job_info.type == "D" && used != node.sub_daily_use.end()) {
            left_reuse = used->second.contains(left_doctor);
            right_reuse = used->second.contains(right_doctor);
        }
        if (left_reuse != right_reuse) {
            return left_reuse;
        }
        int left_scarcity = processing.data_set.resources.at(left_doctor).scarcity;
        int right_scarcity = processing.data_set.resources.at(right_doctor).scarcity;
        bool preferred = left_doctor < right_doctor;
        if (left_scarcity != right_scarcity) {
            preferred = left_scarcity > right_scarcity;
        }
        return preferred;
    });
}

// 复制 SingleNode 并应用 SingleBranch，失败分支直接丢弃整个子节点。
BranchBound::SingleNode BranchBound::SubSearching::sub_node_generation(
    const SingleNode& parent, const SingleBranch& branch, PreProcessing& processing) {
    // 共用节点复制函数，隔离候选池、用人统计与冲突路径。
    SingleNode child;
    NodeManager::node_copy(parent, child);
    const auto& task = branch.x_id;
    const auto& doctor = branch.y_id_vec.front();
    const auto& job_info = processing.data_set.jobs.at(task);
    auto& job = child.job_map.at(task);
    job.assigned_res_vec = branch.y_id_vec;
    job.status = 1;
    child.sub_used[job_info.project_id].insert(doctor);
    child.sub_path.emplace_back(task, doctor);
    if (job_info.type == "D") {
        ++child.sub_daily_use[job_info.weekly_project_id][doctor];
    }
    // 共用实际占用计算，不执行月任务池的移除及候选入池操作。
    NodeManager::real_resource_assignment(child, task, doctor, processing);
    return child;
}

// 独立增广函数，保持原周池匹配的可重新分配语义。
bool BranchBound::SubSearching::augment(const std::string& doctor,
                                        const std::map<std::string, std::vector<size_t>>& edges, std::vector<std::string>& owner,
                                        std::vector<bool>& visited, Solution& solution, Control& ctrl) {
    // 超时中断匹配，调用方将结果转换为未判定。
    if (time_expired(solution, ctrl)) {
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
        if (owner[slot].empty() || augment(owner[slot], edges, owner, visited, solution, ctrl)) {
            owner[slot] = doctor;
            return true;
        }
    }
    return false;
}

// 检查周池人数和技能匹配，临时匹配不固定后续指派。
bool BranchBound::SubSearching::complete_weekly_pools(SingleNode& node, SubConflict& conflict,
                                                      PreProcessing& processing, Solution& solution, Control& ctrl) {
    // 每个周班次独立匹配，日任务已用医生必须全部进入本周池。
    for (const auto& [parent, slots] : node.sub_weekly_slots) {
        if (node.sub_daily_use[parent].size() > slots.size()) {
            prefix_conflict(node, "weekly_pool_distinct_doctors_exceed_slots", parent, conflict);
            return false;
        }
        std::map<std::string, std::vector<size_t>> edges;
        size_t next_slot = 0;
        for (const auto& task : slots) {
            const auto slot = next_slot++;
            const auto& job_info = processing.data_set.jobs.at(task);
            // 先选择指引池，再按固定虚职责覆盖候选来源。
            const auto& source = [&]() -> const std::vector<std::string>& {
                if (ctrl.guide_on) {
                    const auto& guide_pool = ctrl.guide_assignments.at(job_info.id).at(job_info.resource_skill);
                    if (node.sub_fixed_virtual.contains(job_info.id)) {
                        return node.sub_fixed_virtual.at(job_info.id);
                    }
                    return guide_pool;
                }
                if (node.sub_fixed_virtual.contains(job_info.id)) {
                    return node.sub_fixed_virtual.at(job_info.id);
                }
                return job_info.resource_pool_vec;
            }();
            const auto pool = node.res_pool_by_class.find(job_info.monthly_project_id);
            if (pool == node.res_pool_by_class.end()) {
                continue;
            }
            for (const auto& doctor : source) {
                if (std::ranges::find(pool->second, doctor) != pool->second.end() &&
                    !node.sub_used[job_info.project_id].contains(doctor)) {
                    edges[doctor].push_back(slot);
                }
            }
        }
        std::vector<std::string> owner(slots.size());
        std::vector<bool> visited(slots.size());
        size_t matched = 0;
        for (const auto& [doctor, count] : node.sub_daily_use[parent]) {
            std::fill(visited.begin(), visited.end(), false);
            if (!augment(doctor, edges, owner, visited, solution, ctrl)) {
                prefix_conflict(node, "weekly_pool_daily_doctor_matching_failed", parent, conflict);
                return false;
            }
            ++matched;
        }
        for (const auto& [doctor, eligible] : edges) {
            if (matched == slots.size()) {
                break;
            }
            if (node.sub_daily_use[parent].contains(doctor)) {
                continue;
            }
            std::fill(visited.begin(), visited.end(), false);
            if (augment(doctor, edges, owner, visited, solution, ctrl)) {
                ++matched;
            }
            if (ctrl.searching_end) {
                return false;
            }
        }
        if (matched != slots.size()) {
            prefix_conflict(node, "weekly_pool_skill_matching_failed", parent, conflict);
            return false;
        }
        // 匹配成功才覆盖当前子节点中的虚职责方案。
        for (const auto& id : slots) {
            node.job_map.at(id).assigned_res_vec.clear();
        }
        auto doctor = owner.cbegin();
        for (const auto& task : slots) {
            node.job_map.at(task).assigned_res_vec.push_back(*doctor++);
        }
    }
    return true;
}

// 将候选排除原因追溯到具体指派，入口已有占用以深度零标识。
void BranchBound::SubSearching::explain_exclusion(const SingleNode& node, const std::string& task,
                                                  const std::string& doctor, SubConflict& conflict, PreProcessing& processing) {
    // 本次子 DFS 只增加真实占用，已选任务足以解释新增时间与同班次阻塞。
    const auto& target = processing.data_set.jobs.at(task);
    bool explained = false;
    for (const auto& id : node.sub_real_tasks) {
        const auto& job = node.job_map.at(id);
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
        size_t path_depth = 0;
        for (const auto& decision : node.sub_path) {
            ++path_depth;
            if (decision.first == id && decision.second == doctor) {
                depth = path_depth;
                conflict.decisions.insert(decision);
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
void BranchBound::SubSearching::prefix_conflict(const SingleNode& node, const std::string& reason,
                                                const std::string& task, SubConflict& conflict) {
    // 仅描述当前状态，不写入主问题割池。
    conflict = SubConflict{};
    conflict.reason = reason;
    conflict.week = node.sub_week;
    conflict.tasks.insert(task);
    conflict.decisions.insert(node.sub_path.begin(), node.sub_path.end());
}

// 汇总分支依赖，详细候选证据由 last_subproblem_blocker 独立保留。
void BranchBound::SubSearching::merge_conflict(SubConflict& target, const SubConflict& source) {
    // 集合合并去重，避免把同一阻塞决策重复传到上层。
    target.tasks.insert(source.tasks.begin(), source.tasks.end());
    target.decisions.insert(source.decisions.begin(), source.decisions.end());
}

// 单人实任务 DFS，失败丢弃子节点，成功回传整份状态。
int BranchBound::SubSearching::bb_searching(SingleNode& node, Solution& solution, Control& ctrl,
                                            PreProcessing& processing, SubConflict& conflict) {
    // 前向检查先发现便宜的空池失败，再执行周层技能匹配。
    if (time_expired(solution, ctrl)) {
        return -1;
    }
    ++solution.subproblem_nodes;
    if (!NodeManager::resource_pool_adjust(node, processing, ctrl, true)) {
        if (time_expired(solution, ctrl)) {
            return -1;
        }
        ++solution.subproblem_empty_domains;
        solution.last_subproblem_blocker = conflict;
        return 0;
    }
    if (!complete_weekly_pools(node, conflict, processing, solution, ctrl)) {
        if (ctrl.searching_end) {
            return -1;
        }
        solution.last_subproblem_blocker = conflict;
        return 0;
    }
    std::string task = job_sequence_adjust(node, processing);
    if (task.empty()) {
        return 1;
    }
    const auto& pool = node.job_map.at(task).dynamic_resource_vec;
    // 统一使用分支结构，保持原来的全部候选与排序顺序。
    std::vector<SingleBranch> sub_branches = branch_generation(node, task, processing);
    branch_sort(node, sub_branches, processing);
    InitialSchedule::branch_adjust(node, sub_branches, task, processing, ctrl);
    conflict = SubConflict{};
    conflict.week = node.sub_week;
    conflict.reason = "branches_exhausted";
    conflict.tasks.insert(task);
    // 被上层排除而未进入循环的医生也必须提供解释，不能在上推时遗漏。
    for (const auto& doctor : node.sub_base_pools.at(task)) {
        if (std::ranges::find(pool, doctor) == pool.end()) {
            explain_exclusion(node, task, doctor, conflict, processing);
        }
    }
    for (const auto& branch : sub_branches) {
        if (time_expired(solution, ctrl)) {
            return -1;
        }
        SingleNode child = sub_node_generation(node, branch, processing);
        SubConflict child_conflict;
        int result = bb_searching(child, solution, ctrl, processing, child_conflict);
        if (result == 1) {
            node = std::move(child);
            return 1;
        }
        if (result == -1) {
            return -1;
        }
        // 本候选失败且已回到父节点，本层选择只在全部候选失败后才被消除。
        child_conflict.decisions.erase({task, branch.y_id_vec.front()});
        merge_conflict(conflict, child_conflict);
    }
    // 已覆盖基础池所有候选，返回仅依赖祖先决策及固定入口的冲突。
    conflict.exclusions.clear();
    return 0;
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
