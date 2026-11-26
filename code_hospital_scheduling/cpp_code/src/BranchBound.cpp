#include "BranchBound.h"

void BranchBound::main_branch_bound(PreProcessing& processing, DataReader& reader) {
    std::cout << "[Info] Start Model: BranchBound" << std::endl;

    Control ctrl = Control::initialization(processing, reader);
    SingleNode root_node = NodeManager::original_node_generation(processing, ctrl);
    Solution solution = Solution::initialization(reader, root_node);
    if (ctrl.guided_schedule_on) {
        solution.upper_bound = std::numeric_limits<double>::infinity();
    }
    bb_searching(root_node, solution, ctrl, processing);
    if (ctrl.guided_schedule_on) {
        if (solution.solution_count > 0) {
            std::cout << "[guide] PASSED: all M/W/D assignments reproduced\n";
        }
        else {
            std::cout << "[guide] FAILED or incomplete: inspect rejection, task coverage and time limit\n";
        }
    }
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
    // 读取实际随机种子，旧配置未提供时沿用 Control 的默认值。
    const auto seed = parameter_dict.find("random_seed");
    if (seed != parameter_dict.end()) {
        ctrl.random_seed = std::stoi(seed->second);
    }
    ctrl.searching_end = false; // 搜索进度控制
    ctrl.searching_time = std::stod(parameter_dict["searching_time"]);
    ctrl.max_searching_time = std::stod(parameter_dict["max_searching_time"]);

    ctrl.print_on_branch_info = std::stoi(parameter_dict["print_on_branch_info"]);

    // 策略开关
    ctrl.domain_reduction_1_on = std::stoi(parameter_dict["domain_reduction_1_on"]);
    ctrl.domain_reduction_2_on = std::stoi(parameter_dict["domain_reduction_2_on"]);
    ctrl.domain_reduction_3_on = std::stoi(parameter_dict["domain_reduction_3_on"]);
    // 割开关仅控制学习和过滤，不关闭周日子问题的基本可行性检查。
    // 兼容缺少该参数的旧配置，沿用 Control 默认值 0。
    const auto cut_switch = parameter_dict.find("lbbd_cut_on");
    if (cut_switch != parameter_dict.end()) {
        ctrl.lbbd_cut_on = std::stoi(cut_switch->second);
    }

    // 权重控制
    ctrl.weight_obj_workload = std::stod(parameter_dict["weight_obj_workload"]);
    ctrl.weight_obj_training = std::stod(parameter_dict["weight_obj_training"]);
    ctrl.weight_obj_holiday = std::stod(parameter_dict["weight_obj_holiday"]);

    ctrl.branch_maximum = std::stoi(parameter_dict["branch_maximum"]);
    const auto guide = parameter_dict.find("guided_schedule_on");
    ctrl.guided_schedule_on = guide != parameter_dict.end() && guide->second == "1";
    if (ctrl.guided_schedule_on) {
        NodeManager::load_guided_assignments(processing, reader, ctrl);
    }
    return ctrl;
}


BranchBound::SingleNode BranchBound::bb_searching(SingleNode& current_node, Solution& solution, Control& ctrl, PreProcessing& processing) {
    // 指定验证必须逐项完成三层排程，不能仅以月任务池为空判定成功。
    if (ctrl.guided_schedule_on && current_node.job_pool.empty()) {
        for (const auto& [id, expected] : ctrl.guided_assignments) {
            const auto& actual = current_node.job_map.at(id);
            if (actual.status != 1 || actual.assigned_res_by_skill != expected) {
                std::cout << "[guide] Incomplete or mismatched task: " << id << "\n";
                return current_node;
            }
        }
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

        // 逻辑benders割筛选，去除不可行的分支
        LogicBendersManager::benders_branch_cut(current_node, processing, sub_branches, solution, ctrl);

        // 分支排序，筛选后的分支存在差异，对每个分支打分
        BranchManager::branch_sort(current_node, sub_branches, processing, ctrl);

        // 遍历搜索所有子分支
        for (auto single_sub_branch : sub_branches) {
            // 深层产生的新割也必须作用于已生成的兄弟分支，不能只在进入节点时过滤。
            if (ctrl.lbbd_cut_on == 1 && !solution.logic_cuts.empty()) {
                std::vector pending = {single_sub_branch};
                LogicBendersManager::benders_branch_cut(current_node, processing, pending, solution, ctrl);
                if (pending.empty()) {
                    continue;
                }
            }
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
            if ((ctrl.guided_schedule_on || sub_node.lower_bound < solution.upper_bound) && sub_node.benders_cut == 0) {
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

    // 验证模式仅生成导入的唯一分支，仍通过统一校验，不进行组合枚举或自动换人。
    if (ctrl.guided_schedule_on) {
        SingleBranch branch;
        if (!NodeManager::guided_assignment(current_node, current_node.current_job, processing, ctrl, branch.y_skill_map)) {
            return {};
        }
        for (const auto& [skill, doctors] : branch.y_skill_map) {
            branch.y_id_vec.insert(branch.y_id_vec.end(), doctors.begin(), doctors.end());
        }
        std::vector<SingleBranch> guided = {branch};
        return guided;
    }

    std::vector<std::vector<std::string>> combine_result = {{}};
    std::vector<std::map<std::vector<std::string>, std::vector<std::string>>> combine_result_map = {{}};

    if (!current_job->dynamic_resource_pool.empty()) {
        // 【改进1】：将技能按候选池大小升序排序，最受限的技能优先参与合并
        std::vector<std::pair<std::vector<std::string>, std::vector<std::string>>> sorted_pools;
        for (auto& kv : current_job->dynamic_resource_pool) {
            if (kv.second.size() < static_cast<size_t>(current_job_info->resource_skill_map.at(kv.first))) {
                return {};
            }
            if (!kv.second.empty()) {
                sorted_pools.push_back(kv);
            }
        }
        std::sort(sorted_pools.begin(), sorted_pools.end(), [](const auto& a, const auto& b) {
            const auto return_value = a.second.size() < b.second.size();
            return return_value;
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
                    if (selector[j]) {
                        selected.push_back(v_skill[j]);
                    }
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


// 这里只执行时间窗匹配，不产生状态变更。匹配强度由 candidate_available 统一确定。
// 三层和所有角色均从实际剩余时间出发，普通池登记也不能绕过已有实体占用。
bool BranchBound::BranchManager::interval_match_check(const JobDecision& job, const ResourceDecision& res,
                                                      const SingleNode& node, const PreProcessing& processing, const bool requires_full_coverage) {
    const auto& info = processing.data_set.jobs.at(job.id);
    auto intervals = res.dynamic_intervals;
    std::string reservation;
    const PreProcessing::Job* first = nullptr;
    // 组合父任务为 PP/SP 预留的区间可供其首成员下级使用。
    // 此授权对周层 PP 的实体执行和 SP 的人员池登记均适用，不是另设一套时间窗。
    for (const auto& occupied_id : res.job_record) {
        const auto& occupied = processing.data_set.jobs.at(occupied_id);
        if (!occupied.is_combined || info.type == "M") {
            continue;
        }
        const auto& member = processing.data_set.original_jobs.at(occupied.member_job_ids.front());
        if (member.original_id != info.monthly_project_id) {
            continue;
        }
        const auto& decision = node.job_map.at(occupied_id);
        for (const auto& [skill, doctors] : decision.assigned_res_by_skill) {
            if (occupied.resource_skill_label.at(skill) != "MP" &&
                std::ranges::find(doctors, res.id) != doctors.end()) {
                reservation = occupied_id;
                first = &member;
            }
        }
    }
    if (first != nullptr) {
        // 仅恢复归属于该父班次的首成员区间，随后扣除其他已经执行的实体任务。
        // 初始可用窗仅用于重建这份授权，不能作为普通候选的筛选依据。
        intervals.clear();
        for (const auto& iv : processing.data_set.resources.at(res.id).intervals) {
            const int begin = std::max(iv[0], first->begin_time_int);
            const int end = std::min(iv[1], first->end_time_int);
            if (begin < end) {
                intervals.push_back({begin, end});
            }
        }
        for (const auto& occupied_id : res.job_record) {
            if (occupied_id != reservation) {
                const auto& occupied = processing.data_set.jobs.at(occupied_id);
                IntervalCalculator::intervals_minus(intervals, {occupied.begin_time_int, occupied.end_time_int});
            }
        }
    }
    for (const auto& iv : intervals) {
        if (requires_full_coverage) {
            if (iv[0] <= info.begin_time_int && info.end_time_int <= iv[1]) {
                return true;
            }
        }
        else if (std::max(iv[0], info.begin_time_int) < std::min(iv[1], info.end_time_int)) {
            return true;
        }
    }
    return false;
}

// 同一原班次的所有子任务共用一个已选医生集合，组合同时查询两个原成员。
bool BranchBound::NodeManager::candidate_available(const SingleNode& node, const PreProcessing::Job& job,
                                                   const std::string& doctor, const std::string& role, const PreProcessing& processing) {
    std::vector<std::string> originals = {job.original_id};
    if (job.is_combined) {
        originals.clear();
        for (const auto& member : job.member_job_ids) {
            originals.push_back(processing.data_set.original_jobs.at(member).original_id);
        }
    }
    for (const auto& id : originals) {
        const auto used = node.assigned_resources_by_original_job.find(id);
        if (used != node.assigned_resources_by_original_job.end() &&
            std::ranges::find(used->second, doctor) != used->second.end()) {
            return false;
        }
    }
    std::string parent;
    if (job.type == "W") {
        parent = job.monthly_project_id;
    }
    else if (job.type == "D") {
        parent = job.weekly_project_id;
    }
    if (job.type != "M") {
        const auto pool = node.assigned_resources_by_original_job.find(parent);
        if (pool == node.assigned_resources_by_original_job.end() ||
            std::ranges::find(pool->second, doctor) == pool->second.end()) {
            return false;
        }
    }
    // 在统一入口按层级、角色和特殊任务标识决定匹配强度。
    // 实体职责要求完整覆盖，普通人员池只要求与当前剩余时间存在交集。
    // 同一 occupies_time 判定也供 apply_assignment 使用，筛选阶段绝不实际扣减。
    const bool requires_full_coverage = PreProcessing::CommonUtils::occupies_time(job, role);
    const bool available = BranchManager::interval_match_check(node.job_map.at(job.id),
                                                               node.resource_map.at(doctor), node, processing, requires_full_coverage);
    return available;
}

// 接受完整分支后才登记，防止组合对应成员被误判为同一医生重复指派。
void BranchBound::NodeManager::apply_assignment(SingleNode& node, const std::string& job_id,
                                                const map_double_vec& assignments, PreProcessing& processing) {
    const auto& info = processing.data_set.jobs.at(job_id);
    auto& decision = node.job_map.at(job_id);
    decision.assigned_res_by_skill = assignments;
    decision.assigned_res_vec.clear();
    std::vector<std::string> originals = {info.original_id};
    if (info.is_combined) {
        originals.clear();
        for (const auto& member : info.member_job_ids) {
            originals.push_back(processing.data_set.original_jobs.at(member).original_id);
        }
    }
    for (const auto& [skill, doctors] : assignments) {
        const auto& role = info.resource_skill_label.at(skill);
        for (const auto& doctor : doctors) {
            decision.assigned_res_vec.push_back(doctor);
            for (const auto& original : originals) {
                auto& used = node.assigned_resources_by_original_job[original];
                if (std::ranges::find(used, doctor) == used.end()) {
                    used.push_back(doctor);
                }
            }
            auto& resource = node.resource_map.at(doctor);
            if (PreProcessing::CommonUtils::is_primary_role(info, role)) {
                resource.current_workload += info.workload;
            }
            if (PreProcessing::CommonUtils::occupies_time(info, role)) {
                // 下级在组合预留内执行时不重复计算同一医生的假期占用。
                std::vector<std::vector<int>> newly_occupied = {{info.begin_time_int, info.end_time_int}};
                for (const auto& previous_id : resource.job_record) {
                    const auto& previous = processing.data_set.jobs.at(previous_id);
                    IntervalCalculator::intervals_minus(newly_occupied, {previous.begin_time_int, previous.end_time_int});
                }
                for (const auto& iv : newly_occupied) {
                    resource.current_holiday_occupation += CommonUtils::calculate_overlap_interval(
                        iv, processing.data_set.resources.at(doctor).holiday_intervals);
                }
                IntervalCalculator::intervals_minus(resource.dynamic_intervals, {info.begin_time_int, info.end_time_int});
                resource.job_record.push_back(job_id);
            }
        }
    }
    decision.status = 1;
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
        if (to_remove[i]) {
            continue;
        }
        for (size_t j = 0; j < sub_branches.size(); ++j) {
            if (i == j || to_remove[j]) {
                continue;
            }

            const SingleBranch& a = sub_branches[i];
            const SingleBranch& b = sub_branches[j];

            // 仅处理单医生分支
            if (a.y_id_vec.size() != 1 || b.y_id_vec.size() != 1) {
                continue;
            }

            const std::string& i_doc = a.y_id_vec[0];
            const std::string& j_doc = b.y_id_vec[0];

            auto it_res_i = current_node.resource_map.find(i_doc);
            auto it_res_j = current_node.resource_map.find(j_doc);
            if (it_res_i == current_node.resource_map.end() || it_res_j == current_node.resource_map.end()) {
                continue;
            }

            const auto& res_i = it_res_i->second;
            const auto& res_j = it_res_j->second;

            // 规则1：累计负荷 i <= j
            if (res_i.current_workload > res_j.current_workload) {
                continue;
            }

            // 已选人员池和任务槽位资格不同的医生不能相互替代。
            bool same_membership = true;
            for (const auto& [id, used] : current_node.assigned_resources_by_original_job) {
                const bool in_i = std::ranges::find(used, i_doc) != used.end();
                const bool in_j = std::ranges::find(used, j_doc) != used.end();
                if (in_i != in_j) {
                    same_membership = false;
                    break;
                }
            }
            for (const auto& [id, decision] : current_node.job_map) {
                for (const auto& [skill, used] : decision.assigned_res_by_skill) {
                    const bool in_i = std::ranges::find(used, i_doc) != used.end();
                    const bool in_j = std::ranges::find(used, j_doc) != used.end();
                    if (in_i != in_j) {
                        same_membership = false;
                    }
                }
            }
            // 静态避让和组合交集也形成任务特定资格，B 可进入的池必须允许 A 进入。
            for (const auto& [id, info] : processing.data_set.jobs) {
                if (current_node.job_map.at(id).status == 1) {
                    continue;
                }
                for (const auto& [skill, pool] : info.resource_pool) {
                    const bool admits_i = std::ranges::find(pool, i_doc) != pool.end();
                    const bool admits_j = std::ranges::find(pool, j_doc) != pool.end();
                    if (admits_j && !admits_i) {
                        same_membership = false;
                    }
                }
            }
            if (!same_membership) {
                continue;
            }
            // 规则2：时间窗 i 包含 j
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
            if (!time_contained) {
                continue;
            }

            // 规则3：技能 i 包含 j
            auto it_r_i = processing.data_set.resources.find(i_doc);
            auto it_r_j = processing.data_set.resources.find(j_doc);
            if (it_r_i == processing.data_set.resources.end() || it_r_j == processing.data_set.resources.end()) {
                continue;
            }
            const auto& r_i = it_r_i->second;
            const auto& r_j = it_r_j->second;

            // 复用预处理汇总的标签，不再逐一拼接五类医生属性。
            const auto& skills_i = r_i.all_tags;
            const auto& skills_j = r_j.all_tags;

            bool skill_contained = true;
            for (const auto& s : skills_j) {
                if (std::ranges::find(skills_i, s) == skills_i.end()) {
                    skill_contained = false;
                    break;
                }
            }
            if (!skill_contained) {
                continue;
            }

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
                if (std::ranges::find(skills_j, s) != skills_j.end()) {
                    continue;
                }
                if (needed_skills.find(s) != needed_skills.end()) {
                    auto it_cnt = processing.data_set.skill_holder_count.find(s);
                    if (it_cnt == processing.data_set.skill_holder_count.end() || it_cnt->second < 2) {
                        scarce_skill_blocked = true;
                        break;
                    }
                }
            }
            if (scarce_skill_blocked) {
                continue;
            }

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

// 对已经生成并筛选的分支评分，负荷越低、医生越常见，得分越高。
// scarcity 是持有人数，数值越小越稀有，因此在降序评分中使用正权重保护稀有医生。
void BranchBound::BranchManager::branch_sort(SingleNode& current_node, std::vector<SingleBranch>& sub_branches, PreProcessing& processing, Control& ctrl) {
    if (sub_branches.size() <= 1) {
        return;
    }
    // DR3 开启时计算评分；评分只改变遍历顺序，不改变分支的可行性。
    if (ctrl.domain_reduction_3_on == 1) {
        for (auto& sub_branch : sub_branches) {
            // 汇总分支负荷，并以最稀有成员的持有人数评价组合的稀缺风险。
            double w1 = -1; // 负荷越高得分越低。
            double workload = 0;
            double w2 = 1; // scarcity 越大越常见，正权重使同负荷下常见医生优先。
            int scarcity = 99; // 保留既有上限，超过 99 的持有人数按 99 计分。
            for (const auto& res_id : sub_branch.y_id_vec) {
                const auto& res = current_node.resource_map.at(res_id);
                const auto& res_info = processing.data_set.resources.at(res_id);
                workload += res.current_workload;
                // 复用静态缓存；组合中只要包含稀有医生，该最小值就会降低。
                scarcity = std::min(scarcity, res_info.scarcity);
            }

            // 两项加权折中，按得分降序遍历，同负荷时延迟使用 scarcity 较小的稀有医生。
            // 这是软排序偏好，不代表为未来任务保留人员的硬约束。
            sub_branch.branch_score = w1 * workload + w2 * scarcity;
        }
        // 按照得分从高到低排序
        std::sort(sub_branches.begin(), sub_branches.end(), [](const SingleBranch& a, const SingleBranch& b) {
            const auto return_value = a.branch_score > b.branch_score;
            return return_value;
        });
    }
    // 执行随机策略
    else {
        std::mt19937 g(ctrl.random_seed); // 固定种子，每次运行结果相同
        std::shuffle(sub_branches.begin(), sub_branches.end(), g);
    }
}


// 解析已有排程并建立只读指导映射，所有原任务槽位均必须被准确覆盖。
void BranchBound::NodeManager::load_guided_assignments(PreProcessing& processing, DataReader& reader, Control& ctrl) {
    const auto& table = reader.data_set.csv_files_dict.at("schedule");
    std::map<std::string, map_double_vec> originals;
    std::map<std::string, std::set<std::string>> used;
    for (const auto& row : table) {
        const auto& doctor = row.at("physician_id");
        const auto& original = row.at("shift_id");
        if (!processing.data_set.resources.contains(doctor)) {
            throw std::runtime_error("Guided schedule unknown physician: " + doctor);
        }
        // 用原输入的完整技能维度核对槽位，DR1 关闭时也不能混淆同名但不同维度的标签。
        int raw_matches = 0;
        for (const auto& raw : reader.data_set.csv_files_dict.at("shift")) {
            if (raw.at("id") != original) {
                continue;
            }
            const auto skills = PreProcessing::CommonUtils::string_split(raw.at("res_skill"), ';');
            const auto roles = PreProcessing::CommonUtils::string_split(raw.at("res_label"), ';');
            for (size_t index = 0; index < skills.size(); ++index) {
                if (skills[index] == row.at("required_skill") && roles.at(index) == row.at("role")) {
                    ++raw_matches;
                }
            }
        }
        if (raw_matches != 1) {
            throw std::runtime_error("Guided source slot missing or ambiguous: " + original + " / " + row.at("required_skill"));
        }
        // 技能沿用预处理的标签值顺序，DR1 标签同时核对完整维度前缀。
        std::vector<std::string> skill;
        for (const auto& item : PreProcessing::CommonUtils::string_split(row.at("required_skill"), '/')) {
            const auto parts = PreProcessing::CommonUtils::string_split(item, ':');
            if (parts.size() != 2) {
                throw std::runtime_error("Invalid guided required_skill: " + item);
            }
            skill.push_back(parts[1]);
        }
        std::vector<std::string> matches;
        for (const auto& [id, job] : processing.data_set.original_jobs) {
            if (job.original_id == original && job.resource_skill_map.contains(skill) &&
                job.resource_skill_label.at(skill) == row.at("role") &&
                (job.label.empty() || job.label == row.at("required_skill"))) {
                if (job.type != row.at("level") || job.begin_time_str != row.at("begin_time") || job.end_time_str != row.at("end_time")) {
                    throw std::runtime_error("Guided schedule input mismatch: " + original);
                }
                matches.push_back(id);
            }
        }
        if (matches.size() != 1) {
            throw std::runtime_error("Guided slot missing or ambiguous: " + original + " / " + row.at("required_skill"));
        }
        if (!used[original].insert(doctor).second) {
            throw std::runtime_error("Guided physician repeated in original shift: " + original + " / " + doctor);
        }
        originals[matches.front()][skill].push_back(doctor);
    }
    // 对原始槽位逐项校验人数，拒绝缺项、重复行和不完整排程。
    for (const auto& [id, job] : processing.data_set.original_jobs) {
        auto& slots = originals[id];
        for (const auto& [skill, required] : job.resource_skill_map) {
            auto& doctors = slots[skill];
            std::ranges::sort(doctors);
            if (doctors.size() != static_cast<size_t>(required)) {
                throw std::runtime_error("Guided slot demand mismatch: " + id);
            }
        }
    }
    // 组合任务必须在所有原成员中使用相同槽位人员，禁止以并集或交集静默改写方案。
    for (const auto& [id, job] : processing.data_set.jobs) {
        if (job.is_combined) {
            const auto& first = originals.at(job.member_job_ids.front());
            for (const auto& member : job.member_job_ids) {
                if (originals.at(member) != first) {
                    throw std::runtime_error("Guided association members assign different physicians: " + id);
                }
            }
            ctrl.guided_assignments[id] = first;
        }
        else {
            ctrl.guided_assignments[id] = originals.at(id);
        }
    }
    std::cout << "[guide] Mapped " << ctrl.guided_assignments.size() << " C++ tasks\n";
}

// 校验指定人员，完整复用实际指派的技能、父池、去重和时间窗逻辑，不产生状态变更。
bool BranchBound::NodeManager::guided_assignment(const SingleNode& node, const std::string& job_id,
                                                 PreProcessing& processing, const Control& ctrl, map_double_vec& assignments) {
    const auto& job = processing.data_set.jobs.at(job_id);
    const auto& expected = ctrl.guided_assignments.at(job_id);
    std::set<std::string> selected;
    for (const auto& [skill, doctors] : expected) {
        const auto& role = job.resource_skill_label.at(skill);
        const auto& pool = job.resource_pool.at(skill);
        for (const auto& doctor : doctors) {
            std::string reason;
            if (!selected.insert(doctor).second) {
                reason = "duplicate physician across slots";
            }
            else if (std::ranges::find(pool, doctor) == pool.end()) {
                reason = "not in static eligible pool";
            }
            else {
                // 子任务必须继承指定父池，随后检查实际剩余时间和原班次去重。
                std::string parent;
                if (job.type == "W") {
                    parent = job.monthly_project_id;
                }
                else if (job.type == "D") {
                    parent = job.weekly_project_id;
                }
                if (!parent.empty()) {
                    const auto it = node.assigned_resources_by_original_job.find(parent);
                    if (it == node.assigned_resources_by_original_job.end() || std::ranges::find(it->second, doctor) == it->second.end()) {
                        reason = "not inherited from parent pool " + parent;
                    }
                }
                if (reason.empty() && !candidate_available(node, job, doctor, role, processing)) {
                    const bool full = PreProcessing::CommonUtils::occupies_time(job, role);
                    const bool time_ok = BranchManager::interval_match_check(node.job_map.at(job_id), node.resource_map.at(doctor), node, processing, full);
                    if (!time_ok) {
                        reason = "remaining time window incompatible";
                    }
                    else {
                        reason = "physician already used by original shift";
                    }
                }
            }
            if (!reason.empty()) {
                std::cout << "[guide] REJECT task=" << job_id << " role=" << role << " doctor=" << doctor
                    << " time=" << job.begin_time_str << "-" << job.end_time_str << " reason=" << reason << "\n";
                // 输出实体占用来源，直接定位 solver 与 C++ 规则或执行顺序的差异。
                for (const auto& occupied_id : node.resource_map.at(doctor).job_record) {
                    const auto& occupied = processing.data_set.jobs.at(occupied_id);
                    std::cout << "[guide] occupied=" << occupied_id << " time=" << occupied.begin_time_str << "-" << occupied.end_time_str << "\n";
                }
                return false;
            }
        }
    }
    assignments = expected;
    return true;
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

    // 计算全局下界
    BoundManager::get_lower_bound(original_node, processing, ctrl);
    return original_node;
}

BranchBound::SingleNode BranchBound::NodeManager::sub_node_generation(SingleNode& current_node, SingleBranch& sub_branch, PreProcessing& processing) {
    // 生成子节点
    SingleNode sub_node;
    node_copy(current_node, sub_node);

    // 月层与子问题共享登记逻辑，避免去重、时间占用和目标计算采用不同口径。
    const auto& job = sub_node.job_map.at(current_node.current_job);
    const auto& job_info = processing.data_set.jobs.at(current_node.current_job);
    apply_assignment(sub_node, current_node.current_job, sub_branch.y_skill_map, processing);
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
    // 值复制使回溯节点、父节点和子问题临时节点的人员记录相互独立。
    copy_node.assigned_resources_by_original_job = original_node.assigned_resources_by_original_job;

    copy_node.project_map = original_node.project_map;
    copy_node.job_map = original_node.job_map;
    copy_node.resource_map = original_node.resource_map;
}


// 动态选择下一项月任务，先排实班次，再排虚班次，各类内部按开始时间升序。
// 实班次为含 MP 槽位的月任务，PP/SP 虚班次不因 _A 或组合预留而改变分类。
// 这里只调整选择顺序，实体占用和人员池继承仍由现有统一指派逻辑处理。
void BranchBound::NodeManager::job_sequence_adjust(SingleNode& current_node, PreProcessing& processing) {
    // 每个节点重新从剩余任务中选择，不修改预处理序列或父节点的任务池顺序。
    current_node.current_job.clear();
    int selected_priority = 2;
    int selected_begin_time = 0;
    for (const auto& job_id : current_node.job_pool) {
        const auto& job = processing.data_set.jobs.at(job_id);

        // 月层 MP 的职责与层级一致，优先完成其实体指派。
        // DR1 关闭时，同一任务含多个角色且无法拆选，含 MP 的完整任务仍优先处理。
        int priority = 1;
        if (job.type == "M") {
            for (const auto& [skill, role] : job.resource_skill_label) {
                if (role == "MP") {
                    priority = 0;
                    break;
                }
            }
        }

        // 分类优先于时间，确保全部月度实班次先于月度虚班次。
        // 同类且同一开始时刻保持原顺序，不增加稀缺性或负荷排序条件。
        bool select_job = false;
        if (priority < selected_priority) {
            select_job = true;
        }
        else if (priority == selected_priority && job.begin_time_int < selected_begin_time) {
            select_job = true;
        }
        if (select_job) {
            current_node.current_job = job_id;
            selected_priority = priority;
            selected_begin_time = job.begin_time_int;
        }
    }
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
                bool if_match = candidate_available(current_node, job_info, idx_res, res_label, processing);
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
                    const auto return_value = a.second < b.second;
                    return return_value;
                }
                if (sch[a.first].size() != sch[b.first].size()) {
                    const auto return_value = sch[a.first].size() < sch[b.first].size();
                    return return_value;
                }
                // 月层松弛分配在负荷和模拟次数相同时优先选较常见的医生。
                if (res[a.first].scarcity != res[b.first].scarcity) {
                    const auto return_value = res[a.first].scarcity > res[b.first].scarcity;
                    return return_value;
                }
                const auto return_value = res[a.first].index < res[b.first].index;
                return return_value;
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
                            const auto return_value = a.second < b.second;
                            return return_value;
                        }
                        // 周层松弛分配在负荷相同时按持有人数降序，延迟使用稀有医生。
                        if (res[a.first].scarcity != res[b.first].scarcity) {
                            const auto return_value = res[a.first].scarcity > res[b.first].scarcity;
                            return return_value;
                        }
                        const auto return_value = res[a.first].index < res[b.first].index;
                        return return_value;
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
                            const auto return_value = a.second < b.second;
                            return return_value; // 按 value 升序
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
            if (!PreProcessing::CommonUtils::occupies_time(job_info, job_info.resource_skill_label.at(skill_type))) {
                continue;
            }
            current_occupation.clear();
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
                for (int idx = 0; idx < required_num - available_count && idx < static_cast<int>(current_occupation.size()); idx++) {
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
        obj2 = 0.0;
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
    obj3 = ctrl.weight_obj_training * (1 - total_efficiency / processing.data_set.total_training_efficiency);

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
    bool week_feasible = subproblem_schedule(copied_node, processing, solution, week, "W", ctrl);
    if (!week_feasible) {
        current_node.benders_cut = 1;
        current_node.benders_cut_week = 1;
        return;
    }

    // 排当前周对应的日任务
    bool day_feasible = subproblem_schedule(copied_node, processing, solution, week, "D", ctrl);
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
                                                           const std::string& layer, const Control& ctrl) {
    // 字典直接限定对应父班次人员，不再通过跨层时间窗或医生最后一次标签推断身份。
    for (const auto& job_id : processing.data_set.job_week[week][layer]) {
        if (current_node.job_map.at(job_id).status == 1) {
            continue;
        }
        const auto& info = processing.data_set.jobs.at(job_id);
        map_double_vec assignments;
        // 周日验证使用与月层相同的指定方案，校验失败直接返回，不转入贪婪选择。
        if (ctrl.guided_schedule_on) {
            if (!NodeManager::guided_assignment(current_node, job_id, processing, ctrl, assignments)) {
                return false;
            }
            NodeManager::apply_assignment(current_node, job_id, assignments, processing);
            std::erase(current_node.job_pool_week[week][layer], job_id);
            continue;
        }
        std::set<std::string> selected; // DR1 关闭时也保证同一分支内部各槽位互异
        for (const auto& [skill, pool] : info.resource_pool) {
            std::vector<std::string> candidates;
            for (const auto& doctor : pool) {
                if (!selected.contains(doctor) && NodeManager::candidate_available(current_node, info,
                                                                                   doctor, info.resource_skill_label.at(skill), processing)) {
                    candidates.push_back(doctor);
                }
            }
            // 周日贪婪构造按 scarcity 降序选择，较常见的医生先用，较稀有的医生后用。
            std::ranges::sort(candidates, [&](const auto& a, const auto& b) {
                const bool before = processing.data_set.resources.at(a).scarcity > processing.data_set.resources.at(b).scarcity;
                return before;
            });
            const int required = info.resource_skill_map.at(skill);
            if (candidates.size() < static_cast<size_t>(required)) {
                if (ctrl.lbbd_cut_on == 1) {
                    add_benders_cut(current_node, processing, solution, job_id, skill);
                }
                return false;
            }
            for (int i = 0; i < required; ++i) {
                assignments[skill].push_back(candidates[i]);
                selected.insert(candidates[i]);
            }
        }
        NodeManager::apply_assignment(current_node, job_id, assignments, processing);
        std::erase(current_node.job_pool_week[week][layer], job_id);
    }
    return true;
}


// 所有割的验证和检查均排除可重排的周日贪婪结果。
// 重建统一日历及父池，不能仅清空下级状态后仍沿用其时间扣减。
BranchBound::SingleNode BranchBound::LogicBendersManager::monthly_projection(const SingleNode& node,
                                                                             PreProcessing& processing) {
    SingleNode monthly = node;
    monthly.assigned_resources_by_original_job.clear();
    for (auto& [id, resource] : monthly.resource_map) {
        resource.dynamic_intervals = processing.data_set.resources.at(id).intervals;
        resource.job_record.clear();
        resource.current_workload = 0.0;
        resource.current_holiday_occupation = 0.0;
    }
    for (auto& [id, decision] : monthly.job_map) {
        if (processing.data_set.jobs.at(id).type == "M" && decision.status == 1) {
            const auto assignments = decision.assigned_res_by_skill;
            NodeManager::apply_assignment(monthly, id, assignments, processing);
        }
        else {
            decision.status = 0;
            decision.assigned_res_vec.clear();
            decision.assigned_res_by_skill.clear();
        }
    }
    return monthly;
}

// 在月层投影上检查联合支持，保留父池继承、角色时间窗和组合预留的既有规则。
// 同一原班次的多个槽位共享医生容量，周日贪婪选择不作为证明中的固定条件。
bool BranchBound::LogicBendersManager::check_support(const SingleNode& monthly, const LogicBendersCut& cut,
                                                     PreProcessing& processing) {
    const auto& anchor = processing.data_set.jobs.at(cut.target_job_id);
    if (anchor.type != "W") {
        return true;
    }
    auto targets = cut.target_job_ids;
    if (targets.empty()) {
        targets.push_back(cut.target_job_id);
    }

    // 为各需求名额建立候选邻接表。父槽位未完成时取静态并集，避免低估未来支持。
    std::vector<std::vector<std::string>> slots;
    for (const auto& id : targets) {
        const auto& job = processing.data_set.jobs.at(id);
        // 医生容量为一只适用于同一原班次，禁止将整周非重叠任务混入本匹配。
        if (job.type != "W" || job.original_id != anchor.original_id) {
            return true;
        }
        std::set<std::string> possible;
        const auto pool = monthly.assigned_resources_by_original_job.find(job.monthly_project_id);
        if (pool != monthly.assigned_resources_by_original_job.end()) {
            possible.insert(pool->second.begin(), pool->second.end());
        }
        for (const auto& [parent_id, parent] : processing.data_set.jobs) {
            if (parent.type == "M" && parent.original_id == job.monthly_project_id && monthly.job_map.at(parent_id).status != 1) {
                for (const auto& [skill, doctors] : parent.resource_pool) {
                    possible.insert(doctors.begin(), doctors.end());
                }
            }
        }
        for (const auto& [skill, required] : job.resource_skill_map) {
            if (cut.target_job_ids.empty() && skill != cut.target_skill) {
                continue;
            }
            const bool full = PreProcessing::CommonUtils::occupies_time(job, job.resource_skill_label.at(skill));
            std::vector<std::string> candidates;
            for (const auto& doctor : job.resource_pool.at(skill)) {
                if (possible.contains(doctor) && BranchManager::interval_match_check(monthly.job_map.at(id),
                                                                                     monthly.resource_map.at(doctor), monthly, processing, full)) {
                    candidates.push_back(doctor);
                }
            }
            if (candidates.size() < static_cast<size_t>(required)) {
                return false;
            }
            for (int index = 0; index < required; ++index) {
                slots.push_back(candidates);
            }
        }
    }

    // 每个名额寻找增广路，匹配失败即证明至少一组槽位的联合候选不足。
    std::map<std::string, int> matched;
    for (int index = 0; index < static_cast<int>(slots.size()); ++index) {
        std::set<std::string> visited;
        if (!match_support_slot(slots, index, matched, visited)) {
            return false;
        }
    }
    return true;
}

// 查找增广路，医生已被匹配时尝试为其原槽位另找人选，再将医生交给当前槽位。
bool BranchBound::LogicBendersManager::match_support_slot(const std::vector<std::vector<std::string>>& slots,
                                                          const int slot, std::map<std::string, int>& matched, std::set<std::string>& visited) {
    // 单次增广中的已访问医生不再重复进入，保证递归终止。
    for (const auto& doctor : slots.at(slot)) {
        if (!visited.insert(doctor).second) {
            continue;
        }
        const auto previous = matched.find(doctor);
        if (previous == matched.end()) {
            matched[doctor] = slot;
            return true;
        }
        // 允许已有槽位重排，不依赖贪婪构造时的实际选人顺序。
        if (match_support_slot(slots, previous->second, matched, visited)) {
            matched[doctor] = slot;
            return true;
        }
    }
    return false;
}

// 比较完整槽位集合，未决定或已改变的条件都不能触发具体组合割。
bool BranchBound::LogicBendersManager::match_no_good_cut(const SingleNode& node, const LogicBendersCut& cut) {
    if (cut.forbidden_assignments.empty()) {
        return false;
    }
    for (const auto& [id, slots] : cut.forbidden_assignments) {
        const auto it = node.job_map.find(id);
        if (it == node.job_map.end() || it->second.status != 1) {
            return false;
        }
        auto actual = it->second.assigned_res_by_skill;
        for (auto& [skill, doctors] : actual) {
            std::ranges::sort(doctors);
        }
        if (actual != slots) {
            return false;
        }
    }
    return true;
}

BranchBound::LogicBendersCut BranchBound::LogicBendersManager::build_no_good_cut(const SingleNode& monthly,
                                                                                 const LogicBendersCut& support, PreProcessing& processing) {
    LogicBendersCut cut;
    cut.target_job_id = support.target_job_id;
    cut.target_skill = support.target_skill;
    cut.target_job_ids = support.target_job_ids;
    // 按任务逐项删除并重新验证支持条件。只有删除后仍被证明不可行的条件才可移除。
    // 未指派父槽位重新纳入静态候选，因此不会把“暂时未选入”误当成“永远不可选”。
    // 得到任务槽位集合上的删除不可约解释，不等同于人员级最小基数冲突集。
    SingleNode reduced = monthly;
    for (const auto& [id, decision] : monthly.job_map) {
        if (processing.data_set.jobs.at(id).type != "M" || decision.status != 1) {
            continue;
        }
        reduced.job_map.at(id).status = 0;
        auto relaxed = monthly_projection(reduced, processing);
        if (check_support(relaxed, support, processing)) {
            reduced.job_map.at(id).status = 1;
        }
        else {
            reduced = std::move(relaxed);
        }
    }
    for (const auto& [id, decision] : reduced.job_map) {
        if (processing.data_set.jobs.at(id).type == "M" && decision.status == 1) {
            cut.forbidden_assignments[id] = decision.assigned_res_by_skill;
            for (auto& [skill, doctors] : cut.forbidden_assignments[id]) {
                std::ranges::sort(doctors);
            }
        }
    }
    return cut;
}

bool BranchBound::LogicBendersManager::insert_cut(LogicBendersCut cut, Solution& solution) {
    for (const auto& previous : solution.logic_cuts) {
        // 联合割以槽位任务集合为身份，同一集合从不同失败槽位触发时仍只保留一次。
        bool same_target = previous.target_job_ids == cut.target_job_ids;
        if (previous.target_job_ids.empty() && cut.target_job_ids.empty()) {
            same_target = previous.target_job_id == cut.target_job_id && previous.target_skill == cut.target_skill;
        }
        if (previous.cut_type == cut.cut_type && same_target && previous.forbidden_assignments == cut.forbidden_assignments) {
            ++solution.cuts_duplicates;
            return false;
        }
    }
    if (cut.cut_type == 1) {
        ++solution.cuts_support_generated;
    }
    else {
        ++solution.cuts_no_good_generated;
    }
    solution.logic_cuts.push_back(cut);
    ++solution.benders_cuts_generated;
    return true;
}

void BranchBound::LogicBendersManager::add_benders_cut(SingleNode& current_node, PreProcessing& processing,
                                                       Solution& solution, const std::string& failed_job, const std::vector<std::string>& skill) {
    if (processing.data_set.jobs.at(failed_job).type != "W") {
        ++solution.cuts_unproved_failures;
        return;
    }
    LogicBendersCut support;
    support.cut_type = 1;
    support.target_job_id = failed_job;
    support.target_skill = skill;
    // 收集同一原周班次的全部槽位，包括已安排、失败及尚未处理的子任务。
    const auto& failed = processing.data_set.jobs.at(failed_job);
    for (const auto& [id, job] : processing.data_set.jobs) {
        if (job.type == "W" && job.original_id == failed.original_id) {
            support.target_job_ids.push_back(id);
        }
    }
    const auto monthly = monthly_projection(current_node, processing);
    if (check_support(monthly, support, processing)) {
        // 清除下级选择后联合匹配仍可行，不能据一次贪婪失败发布月层割。
        ++solution.cuts_unproved_failures;
        return;
    }
    ++solution.cuts_certified_failures;
    // 删除不必要的子任务并复验，保留导致联合匹配不足的任务集合。
    // DR1 关闭时以完整任务为单位缩减，不宣称获得技能槽位级最小冲突。
    const auto targets = support.target_job_ids;
    for (const auto& id : targets) {
        if (support.target_job_ids.size() <= 1) {
            break;
        }
        auto relaxed = support;
        std::erase(relaxed.target_job_ids, id);
        if (!check_support(monthly, relaxed, processing)) {
            support = std::move(relaxed);
        }
    }

    // 已有支持条件完整覆盖该类缺陷，不反复存储不同尾部的完整组合割。
    for (const auto& previous : solution.logic_cuts) {
        if (previous.cut_type == 1 && previous.target_job_ids == support.target_job_ids) {
            ++solution.cuts_duplicates;
            return;
        }
    }
    auto no_good = build_no_good_cut(monthly, support, processing);
    // 空前提表示静态数据已缺少支持，仅保留支持割，避免存储无法匹配的空组合。
    if (!no_good.forbidden_assignments.empty()) {
        insert_cut(no_good, solution);
    }
    insert_cut(support, solution);
}

void BranchBound::LogicBendersManager::benders_branch_cut(SingleNode& current_node, PreProcessing& processing,
                                                          std::vector<SingleBranch>& branches, Solution& solution, Control& ctrl) {
    if (ctrl.lbbd_cut_on != 1 || solution.logic_cuts.empty()) {
        return;
    }
    std::vector<SingleBranch> kept;
    for (auto& branch : branches) {
        // 使用现有复制与登记函数构造预期状态，不污染父节点的日历及人员字典。
        auto trial = NodeManager::sub_node_generation(current_node, branch, processing);
        SingleNode monthly;
        bool projected = false;
        bool rejected = false;
        for (auto& cut : solution.logic_cuts) {
            ++solution.cuts_checks;
            bool hit = false;
            if (cut.cut_type == 0) {
                hit = match_no_good_cut(trial, cut);
            }
            else if (cut.cut_type == 1) {
                if (!projected) {
                    monthly = monthly_projection(trial, processing);
                    projected = true;
                }
                hit = !check_support(monthly, cut, processing);
            }
            if (hit) {
                if (ctrl.guided_schedule_on) {
                    std::cout << "[guide] Branch rejected by cut: task=" << current_node.current_job
                        << " cut_type=" << cut.cut_type << " target=" << cut.target_job_id << "\n";
                }
                ++cut.hits;
                rejected = true;
                ++solution.cuts_pruned_branches;
                ++solution.pruned_by_infeasibility;
                break;
            }
        }
        if (!rejected) {
            kept.push_back(branch);
        }
    }
    branches = std::move(kept);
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
                  const auto return_value = a[0] < b[0];
                  return return_value;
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
