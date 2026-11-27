#include "BranchBound.h"

void BranchBound::main_branch_bound(PreProcessing& processing, DataReader& reader) {
    std::cout << "[Info] Start Model: BranchBound" << std::endl;

    Control ctrl = Control::initialization(processing, reader);
    SingleNode root_node = NodeManager::original_node_generation(processing, ctrl);
    Solution solution = Solution::initialization(reader, root_node);
    bb_searching(root_node, solution, ctrl, processing);
    Solution::get_final_solution(solution, bb_solution, ctrl);

    std::cout << "[Info] Finish Model: BranchBound\n" << std::endl;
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
    ctrl.lbbd_cut_on = std::stoi(parameter_dict["lbbd_cut_on"]);

    // 权重控制
    ctrl.weight_obj_workload = std::stod(parameter_dict["weight_obj_workload"]);
    ctrl.weight_obj_training = std::stod(parameter_dict["weight_obj_training"]);
    ctrl.weight_obj_holiday = std::stod(parameter_dict["weight_obj_holiday"]);

    ctrl.branch_maximum = std::stoi(parameter_dict["branch_maximum"]);
    return ctrl;
}


BranchBound::SingleNode BranchBound::bb_searching(SingleNode& current_node, Solution& solution, Control& ctrl, PreProcessing& processing) {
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

        // 逻辑benders割筛选，去除不可行的分支
        LogicBendersManager::benders_branch_cut(current_node, processing, sub_branches, solution, ctrl);

        // 分支排序，筛选后的分支存在差异，对每个分支打分
        BranchManager::branch_sort(current_node, sub_branches, processing, ctrl);

        // 遍历搜索所有子分支
        for (auto single_sub_branch : sub_branches) {
            if (!ctrl.searching_end) {
                auto time_now = std::chrono::steady_clock::now();
                std::chrono::duration<double> time_delta = time_now - ctrl.start_time;
                if (time_delta.count() >= ctrl.searching_time && solution.solution_update_time >= 1) {
                    ctrl.searching_end = true;
                }
                if (time_delta.count() >= ctrl.max_searching_time) {
                    ctrl.searching_end = true;
                }
            }
            else {
                return current_node;
            }
            CommonUtils::print_local(std::format("[Info] Current branch: {}", current_node.current_job), ctrl.print_on_branch_info);
            // 生成子节点，并更新子节点中的任务、资源对应的决策变量
            SingleNode sub_node = NodeManager::sub_node_generation(current_node, single_sub_branch, processing);
            if (sub_node.job_pool.empty()) {
                int s = 0;
            }
            // 计算下界
            BoundManager::get_lower_bound(sub_node, processing, ctrl);

            // 进入子问题 如果未通过校验，则直接剪枝，并增加逻辑割
            LogicBendersManager::subproblem_alg(sub_node, processing, solution, ctrl);

            // 判断是否进入下一层
            if (sub_node.lower_bound < solution.upper_bound && sub_node.benders_cut == 0) {
                CommonUtils::print_local(std::format("[Info] Enter next level"), ctrl.print_on_branch_info);
                solution.total_nodes++;
                bb_searching(sub_node, solution, ctrl, processing);
            }
            else {
                if (sub_node.benders_cut == 1) {
                    CommonUtils::print_local(std::format("[Info] Pruned by cut"), ctrl.print_on_branch_info);
                    solution.pruned_by_infeasibility++;
                    if (sub_node.benders_cut_week == 1) {
                        solution.pruned_by_infeasibility_week++;
                    }
                    if (sub_node.benders_cut_day == 1) {
                        solution.pruned_by_infeasibility_day++;
                    }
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


std::vector<BranchBound::SingleBranch> BranchBound::BranchManager::branch_generation(SingleNode& current_node, PreProcessing& processing, Control& ctrl) {
    auto current_job_info = &processing.data_set.jobs[current_node.current_job];
    auto current_job = &current_node.job_map[current_node.current_job];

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
            int k = current_job_info->resource_skill_map[k_skill];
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
    auto& job_info = processing.data_set.jobs[job.id];
    auto& res_info = processing.data_set.resources[res.id];
    // 1.判断医生的时间窗是否可用
    // decltype(res.dynamic_intervals) intervals = res.dynamic_intervals;

    decltype(res.dynamic_monthly_intervals) intervals;
    // 需要判断待执行的任务属于月排班还是周排班，以此更改判断的时间窗种类
    if (job_info.type == "M") {
        intervals = res.dynamic_monthly_intervals;
    }
    else if (job_info.type == "W") {
        intervals = res.dynamic_weekly_intervals;
    }
    else if (job_info.type == "D") {
        intervals = res.dynamic_daily_intervals;
    }

    bool fully_check = (job_info.type == "M" && res_label == "MP") || (job_info.type == "W" && res_label == "PP") || (job_info.type == "D" && res_label == "SP");
    // 合并为一个循环，仅根据 fully_check 区分判断条件
    for (auto& interval : intervals) {
        int avail_begin = interval[0];
        int avail_end = interval[1];
        bool is_match = false;
        if (fully_check) {
            // 完全满足：任务区间必须被可用区间完全包含
            if (avail_begin <= job_info.begin_time_int && job_info.end_time_int <= avail_end) {
                is_match = true;
            }
        }
        else {
            // 存在交集：任务开始 < 可用结束，且任务结束 > 可用开始
            if (std::max(job_info.begin_time_int, avail_begin) < std::min(job_info.end_time_int, avail_end)) {
                is_match = true;
            }
        }
        if (is_match) {
            return true;
        }
    }
    return false;
}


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
        for (const auto& [skill_key, count] : processing.data_set.jobs[job_id].resource_skill_map) {
            for (auto& skill : skill_key) {
                needed_skills.insert(skill);
            }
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
            const auto& intervals_i = res_i.dynamic_monthly_intervals;
            const auto& intervals_j = res_j.dynamic_monthly_intervals;
            // const auto& intervals_i = res_i.dynamic_intervals;
            // const auto& intervals_j = res_j.dynamic_intervals;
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

void BranchBound::BranchManager::branch_sort(SingleNode& current_node, std::vector<SingleBranch>& sub_branches, PreProcessing& processing, Control& ctrl) {
    if (sub_branches.size() <= 1) {
        return;
    }
    // 执行DR策略，分支排序
    if (ctrl.domain_reduction_3_on == 1) {
        for (auto& sub_branch : sub_branches) {
            // 计算人员负荷
            double w1 = -1;
            double workload = 0;
            double w2 = -1;
            int scarcity = 99;
            for (const auto& res_id : sub_branch.y_id_vec) {
                auto res = &current_node.resource_map[res_id];
                auto res_info = &processing.data_set.resources[res_id];
                workload += current_node.resource_map[res_id].current_workload;
                for (auto& tag : res_info->all_tags) {
                    scarcity = std::min(processing.data_set.skill_holder_count[tag], scarcity);
                }
            }

            // 计算技能的稀缺程度
            sub_branch.branch_score = w1 * workload + w2 * scarcity;
        }
        // 按照得分从高到低排序
        std::sort(sub_branches.begin(), sub_branches.end(), [](const SingleBranch& a, const SingleBranch& b) {
            return a.branch_score > b.branch_score;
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
        res.dynamic_monthly_intervals = v.intervals;
        // res.dynamic_intervals = v.intervals;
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

    // 计算全局下界
    BoundManager::get_lower_bound(original_node, processing, ctrl);
    return original_node;
}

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

            auto& identity_label = job_info.resource_skill_label[skill_type];
            auto& skill_label = job_info.label;

            res.skill_label = skill_label;
            res.identity_label = identity_label;

            // 更新当前资源的负荷
            if (res.identity_label == "MP") {
                res.job_record.emplace_back(current_node.current_job);
                // 更新资源的时间窗
                IntervalCalculator::intervals_minus(res.dynamic_monthly_intervals, occupied_interval);
                // 更新假期占用
                auto occupied_length = CommonUtils::calculate_overlap_interval(occupied_interval, res_info.holiday_intervals);
                res.current_holiday_occupation += occupied_length;
                res.current_workload += job_info.workload;
            }
            // MP医生负责管理任务，其余的医生视作下层资源池
            else {
                // 扣除当前时间窗(不一定是完全匹配,时间窗可能仅存在交集)并增加下层时间窗
                auto occupied_itv_real = IntervalCalculator::intervals_minus(res.dynamic_monthly_intervals, occupied_interval);
                // 增加下层时间窗
                IntervalCalculator::intervals_plus(res.dynamic_weekly_intervals, occupied_itv_real);
                sub_node.resource_pool_week[job_info.week_id]["W"].emplace_back(res_id);
            }
        }
    }
    // std::cout << "//" <<std::endl;

    // 更新子节点信息
    std::erase(sub_node.job_pool, job.id);
    std::erase(sub_node.job_pool_week[job_info.week_id][job_info.type], job.id);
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
    copy_node.resource_pool_week = original_node.resource_pool_week;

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
}

void BranchBound::NodeManager::resource_pool_adjust(SingleNode& current_node, PreProcessing& processing, Control& ctrl) {
    auto& job_info = processing.data_set.jobs[current_node.current_job];
    auto& job = current_node.job_map[current_node.current_job];
    // 根据动态约束调整资源池
    for (auto& [k_skill,v_res] : job_info.resource_pool) {
        {
            std::vector<std::string> filtered_resource_pool = {};
            auto& res_label = job_info.resource_skill_label[k_skill];
            for (auto& idx_res : v_res) {
                auto& current_res = current_node.resource_map[idx_res];
                // 判断分支是否可用
                bool if_match = BranchManager::interval_match_check(job, current_res, processing);
                if (if_match) {
                    filtered_resource_pool.emplace_back(idx_res);
                }
            }
            if (filtered_resource_pool.empty()) {
                CommonUtils::print_local(std::format("[Info] Empty resource pool for: {}", current_node.current_job), ctrl.print_on_branch_info);
            }
            job.dynamic_resource_pool[k_skill] = filtered_resource_pool;
        }
    }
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
            std::cout << std::format("[Info] Solution updated ({}th): {:.2f} -> {:.2f}", solution.solution_update_time, solution.upper_bound, current_node.lower_bound) <<
                std::endl;
            NodeManager::node_copy(current_node, solution.best_solution);
            solution.best_solution_record.emplace_back(solution.best_solution);
            solution.partial_upper_bound = current_node.partial_lower_bound;
            solution.upper_bound = current_node.lower_bound;
        }
        return true;
    }
    return false;
}

void BranchBound::BoundManager::get_lower_bound(SingleNode& node, PreProcessing& processing, Control& ctrl) {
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
            res_pool = job_info.resource_pool;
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
                if (job_info.resource_skill_label[skill_type] == "MP") {
                    workload += job_info.workload;
                }
                count++;
                monthly_schedule[job_info.date_time_str][job_info.monthly_project_id].emplace_back(res_id);
                if (count >= job_info.resource_skill_map[skill_type]) {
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
                    res_pool = job_info.resource_pool;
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
                        if (job_info.resource_skill_label[skill_type] == "PP") {
                            workload += job_info.workload;
                        }
                        count++;
                        weekly_schedule[job_info.weekly_project_id].emplace_back(res_id);
                        if (count >= job_info.resource_skill_map[skill_type]) {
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
                        res_pool = job_info.resource_pool;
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
                            if (job_info.resource_skill_label[skill_type] == "SP") {
                                workload += job_info.workload;
                            }
                            count++;
                            if (count >= job_info.resource_skill_map[skill_type]) {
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
            res_pool = job_info.resource_pool;
        }
        // 记录不同医生执行该任务所需要占用的假期时间，选取其中最少的
        std::vector<double> current_occupation;
        for (auto& [skill_type, candidate_res] : res_pool) {
            auto required_num = job_info.resource_skill_map[skill_type];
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
    else {
        obj2 = ctrl.weight_obj_holiday;
    }

    // 目标3 规培效果 越大越好
    // 松弛解，所有未完成的规培班次都有规培生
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
    obj3 = ctrl.weight_obj_training * (processing.data_set.total_training_efficiency - total_efficiency);

    node.partial_lower_bound = {obj1, obj2, obj3};
    node.lower_bound = obj1 + obj2 + obj3;
}

double BranchBound::BoundManager::get_upper_bound() {
    return 0.0;
}


void BranchBound::LogicBendersManager::subproblem_alg(SingleNode& current_node, PreProcessing& processing, Solution& solution, Control& ctrl) {
    auto& week = processing.data_set.jobs[current_node.current_job].week_id;
    // 检验当周的月任务是否全部已完成
    if (!current_node.job_pool_week[week]["M"].empty()) {
        return;
    }
    solution.benders_subproblem_calls++;
    // 判断子问题是否可行
    SingleNode copied_node;
    NodeManager::node_copy(current_node, copied_node);

    // 排当前的周任务
    bool week_feasible = subproblem_schedule(copied_node, processing, solution, week, "W");
    if (!week_feasible) {
        current_node.benders_cut = 1;
        current_node.benders_cut_week = 1;
        return;
    }

    // 排当前周对应的日任务
    bool day_feasible = subproblem_schedule(copied_node, processing, solution, week, "D");
    if (!day_feasible) {
        current_node.benders_cut = 1;
        current_node.benders_cut_day = 1;
        return;
    }

    // 如果结果可行，更新节点信息
    NodeManager::node_copy(copied_node, current_node);
    BoundManager::get_lower_bound(current_node, processing, ctrl);
}


bool BranchBound::LogicBendersManager::subproblem_schedule(SingleNode& current_node, PreProcessing& processing, Solution& solution, const std::string& week,
                                                           const std::string& layer) {
    // 进入贪婪构造，指派当天的周任务
    auto& res_pool = current_node.resource_pool_week[week][layer];
    for (auto& job_id : processing.data_set.job_week[week][layer]) {
        auto& job = current_node.job_map[job_id];
        auto& job_info = processing.data_set.jobs[job_id];

        std::vector<std::string> total_candidate_res = {};
        // std::map<std::string, std::string> total_candidate_res_label = {};

        for (auto& [res_skill, res_id_vec] : job_info.resource_pool) {
            std::vector<std::string> candidate_res = {};
            int required_num = job_info.resource_skill_map[res_skill];
            // auto& skill_label = job_info.resource_skill_label[res_skill];
            for (auto& res_id : res_id_vec) {
                auto& res = current_node.resource_map[res_id];

                // 过滤技能标签不符合
                if (res.skill_label != job_info.label) {
                    continue;
                }
                // 过滤不可用
                if (std::ranges::find(res_pool, res_id) == res_pool.end()) {
                    continue;
                }
                // 过滤时间窗
                if (!BranchManager::interval_match_check(job, res, processing)) {
                    continue;
                }
                candidate_res.emplace_back(res_id);
            }

            if (candidate_res.size() >= required_num) {
                // 资源按照稀缺程度排序
                std::ranges::sort(total_candidate_res, [&](const auto& a, const auto& b) {
                    // 按 map 中对应的值从大到小排序
                    return processing.data_set.resources[a].scarcity > processing.data_set.resources[b].scarcity;
                });

                for (int i = 0; i < required_num && i < candidate_res.size(); ++i) {
                    total_candidate_res.emplace_back(candidate_res[i]);
                    // total_candidate_res_label[candidate_res[i]] = skill_label;
                }
            }
            else {
                total_candidate_res = {};
                break;
            }
        }

        if (!total_candidate_res.empty()) {
            // 更新资源信息
            std::vector<int> occupied_interval = {job_info.begin_time_int, job_info.end_time_int};
            for (auto& res_id : total_candidate_res) {
                auto& res = current_node.resource_map[res_id];
                auto& res_info = processing.data_set.resources[res_id];

                if (layer == "W") {
                    if (res.identity_label == "PP") {
                        res.job_record.emplace_back(job_id);
                        // 更新资源的时间窗
                        IntervalCalculator::intervals_minus(res.dynamic_weekly_intervals, occupied_interval);
                        // 更新假期占用
                        auto occupied_length = CommonUtils::calculate_overlap_interval(occupied_interval, res_info.holiday_intervals);
                        res.current_holiday_occupation += occupied_length;
                        res.current_workload += job_info.workload;
                    }
                    else {
                        // 扣除当前时间窗(不一定是完全匹配,时间窗可能仅存在交集)并增加下层时间窗
                        auto occupied_itv_real = IntervalCalculator::intervals_minus(res.dynamic_weekly_intervals, occupied_interval);
                        // 增加下层时间窗
                        IntervalCalculator::intervals_plus(res.dynamic_daily_intervals, occupied_itv_real);
                        current_node.resource_pool_week[week]["D"].emplace_back(res_id);
                        continue;
                    }
                }

                if (layer == "D") {
                    res.job_record.emplace_back(job_id);
                    // 更新资源的时间窗
                    IntervalCalculator::intervals_minus(res.dynamic_daily_intervals, occupied_interval);
                    // 更新假期占用
                    auto occupied_length = CommonUtils::calculate_overlap_interval(occupied_interval, res_info.holiday_intervals);
                    res.current_holiday_occupation += occupied_length;
                    res.current_workload += job_info.workload;
                }
            }
            // 更新任务信息
            job.status = 1;
            job.assigned_res_vec = total_candidate_res;
        }
        // 生成割
        else {
            add_benders_cut(current_node, processing, solution);
            return false;
        }
    }
    return true;
}

void BranchBound::LogicBendersManager::add_benders_cut(SingleNode& current_node, PreProcessing& processing, Solution& solution) {
}

void BranchBound::LogicBendersManager::benders_branch_cut(SingleNode& current_node, PreProcessing& processing, std::vector<SingleBranch>& sub_branches,
                                                          Solution& solution, Control& ctrl) {
    // 割生效且割池非空时触发校验
    if (ctrl.lbbd_cut_on != 1 || solution.logic_cuts.empty()) {
        return;
    }

    // 标记被剔除的分支
    std::vector<bool> to_remove(sub_branches.size(), false);

    for (auto& branch : sub_branches) {
        bool feasibility = true;
        for (auto& cut : solution.logic_cuts) {
            if (cut.cut_type == 1) {
                feasibility = false;
                break;
            }
        }
        if (feasibility) {
            to_remove.emplace_back(0);
        }
        else {
            to_remove.emplace_back(1);
        }
    }

    // 移除被剔除的分支
    std::vector<SingleBranch> filtered;
    for (size_t i = 0; i < sub_branches.size(); ++i) {
        if (!to_remove[i]) {
            filtered.push_back(sub_branches[i]);
        }
    }

    // 记录被割的分支数
    solution.pruned_by_infeasibility += static_cast<int>(sub_branches.size()) - static_cast<int>(filtered.size());
    sub_branches = filtered;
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
