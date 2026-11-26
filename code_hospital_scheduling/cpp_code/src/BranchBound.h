#ifndef BRANCHBOUND_H
#define BRANCHBOUND_H


#include "PreProcessing.h"
#include "tools.h"

class BranchBound {
public:
    class Control {
    public:
        int print_on_branch_info = 0; // 控制是否打印分支信息
        int domain_reduction_1_on = 0; // 控制DR1策略
        int domain_reduction_2_on = 0; // 控制DR2策略
        int domain_reduction_3_on = 0; // 控制DR3策略
        int lbbd_cut_on = 0; // 控制割策略
        // 指定排程是只读的全局验证输入，不随 SingleNode 复制。
        bool guided_schedule_on = false;
        std::map<std::string, map_double_vec> guided_assignments;
        int branch_maximum = 0; // 控制分支数量

        double weight_obj_workload = 0.7; // 目标权重
        double weight_obj_training = -0.2;
        double weight_obj_holiday = 0.1;
        int weight_uncover = 1;

        int random_seed = 1; // 随机种子

        bool searching_end = false; // 搜索进度控制

        double searching_time = 10.0; // 超出之后如果已有可行解则停止，没有的话继续搜索
        double max_searching_time = 20.0; // 超出之后必须停止
        double total_efficiency = 10.0;

        std::chrono::steady_clock::time_point start_time = {};

        static Control initialization(PreProcessing& processing, DataReader& reader);
    };

    class JobDecision {
    public:
        int index = 0;
        std::string id;

        int status = 0; // 0:未指派，1:已指派实际资源，2:指派虚拟资源
        std::vector<std::string> assigned_res_vec = {};
        int sequence_id = -1;

        map_double_vec dynamic_resource_pool = {};
        map_double_vec assigned_res_by_skill; // 当前任务的实际槽位指派，角色不再存放于医生全局状态
    };

    class ProjectDecision {
    public:
        int index = 0;
        std::string id;
        int status = 0;
        int hook_num = -1;
        int assigned_res2 = -1;
    };

    class ResourceDecision {
    public:
        int index = 0;
        std::string id;

        int status = 0;
        int assigned_res3 = -1;
        int current_weight = 0;
        int current_length = 0;

        double current_workload = 0.0;
        double current_holiday_occupation = 0.0;

        std::vector<std::string> job_record; // 已实际占用时间的任务，含组合预留和下级实体任务
        std::vector<std::vector<int>> dynamic_intervals; // 三层共用的实际剩余可用时间

    };

    class SingleNode {
    public:
        int benders_cut = 0; // 节点是否被逻辑benders剪枝
        int benders_cut_week = 0; // 节点是否被逻辑benders剪枝
        int benders_cut_day = 0; // 节点是否被逻辑benders剪枝

        double upper_bound = 0;
        double lower_bound = 0;

        std::vector<double> partial_lower_bound = {};

        std::string current_job; // 当前节点处理的任务索引
        std::string node_type; // 当前节点类型 root/leaf

        std::vector<std::string> job_pool = {}; // 当前节点未完成的任务池
        std::vector<std::string> resource_pool = {}; // 当前节点可用的任务资源池
        double_map_vec job_pool_week; // 当前节点未完成的任务池按周分类
        // 原班次实例对应的已选医生，同时用于兄弟槽位去重和父班次人员池继承。
        // 普通人员池登记不扣减时间，故不能用时间窗替代本字典。
        map_vec assigned_resources_by_original_job;

        std::map<std::string, JobDecision> job_map = {};
        std::map<std::string, ProjectDecision> project_map = {};
        std::map<std::string, ResourceDecision> resource_map = {};
    };

    class SingleBranch {
    public:
        int x_index = 0;
        int y_index = 0;
        std::string x_id;
        std::vector<std::string> y_id_vec;
        std::map<std::vector<std::string>, std::vector<std::string>> y_skill_map; // 记录选择的资源来自哪个资源池
        double branch_score = 0.0;
    };

    // 逻辑割的结构
    class LogicBendersCut {
    public:
        int cut_type = 0; // 0 为具体指派组合，1 为周层技能与时间支持条件
        std::string target_job_id;
        std::vector<std::string> target_skill;
        // 联合支持涉及的同一原周班次子任务，检查其全部技能槽位；空集合兼容旧单槽位割。
        std::vector<std::string> target_job_ids;
        std::map<std::string, map_double_vec> forbidden_assignments; // 经删除验证缩减的月层指派条件
        int hits = 0; // 实际过滤分支次数，不把未命中检查计为使用

    };

    class Solution {
    public:
        double lower_bound = 0.0;
        double upper_bound = 9999.0;

        std::vector<double> partial_lower_bound = {};
        std::vector<double> partial_upper_bound = {};

        // 全局割记录
        std::vector<LogicBendersCut> logic_cuts = {};

        // 最优解记录
        SingleNode best_solution = {};
        std::vector<SingleNode> best_solution_record = {};

        // 算法性能记录
        int solution_count = 0; // 找到的可行解数量
        int solution_update_time = 0; // 解更新次数
        double total_time_seconds = 0.0; // 总运行时间
        int total_nodes = 0; // 搜索树总节点数

        int pruned_by_bound = 0; // 界剪枝次数，依托bb常规的上下界
        int pruned_by_infeasibility = 0; // 不可行剪枝次数，依托逻辑benders割
        int pruned_by_infeasibility_week = 0; // 不可行剪枝次数，依托逻辑benders割
        int pruned_by_infeasibility_day = 0; // 不可行剪枝次数，依托逻辑benders割

        double optimality_gap_percent = 100.0; // 最优性间隙 (%)
        int benders_cuts_generated = 0; // 生成的逻辑割总数
        int benders_subproblem_calls = 0; // 子问题调用次数
        // 割专用统计与子问题直接失败计数分开，命中只统计实际移除的候选分支。
        int cuts_support_generated = 0;
        int cuts_no_good_generated = 0;
        int cuts_duplicates = 0;
        int cuts_checks = 0;
        int cuts_pruned_branches = 0;
        int cuts_certified_failures = 0;
        int cuts_unproved_failures = 0;

        static Solution initialization(DataReader& reader, SingleNode& current_node);
        static void get_final_solution(Solution& original_solution, Solution& final_solution, Control& ctrl);
    };

    Solution bb_solution; // 搜索最终的结果记录

    // 主接口函数
    void main_branch_bound(PreProcessing& processing, DataReader& reader);
    // 搜索框架主函数
    SingleNode bb_searching(SingleNode& current_node, Solution& solution, Control& ctrl, PreProcessing& processing);


    // 分支管理相关函数
    class BranchManager {
    public:
        // 生成分支主函数
        static std::vector<SingleBranch> branch_generation(SingleNode& current_node, PreProcessing& processing, Control& ctrl);
        // 匹配统一剩余时间窗，覆盖强度由 candidate_available 的任务角色策略决定。
        // 不扣减时间，组合父任务的首成员授权在内部按当前节点临时还原。
        static bool interval_match_check(const JobDecision& job, const ResourceDecision& res,
                                         const SingleNode& node, const PreProcessing& processing,
                                         bool requires_full_coverage);
        // 相似分支筛选，保留差异化的分支
        static void branch_filter(SingleNode& current_node, std::vector<SingleBranch>& sub_branches, PreProcessing& processing, Control& ctrl);
        // 分支按得分降序，负荷取负权重、scarcity 持有人数取正权重，延迟使用稀有医生。
        static void branch_sort(SingleNode& current_node, std::vector<SingleBranch>& sub_branches, PreProcessing& processing, Control& ctrl);
    };

    // 特殊规则动态筛选，后续接入分支筛选之后、分支打分之前
    class RuleManager {
    public:
    };

    // 节点相关的所有处理函数
    class NodeManager {
    public:
        // 将 solver 原任务槽位映射至 DR1 子任务或组合任务，校验完整性和唯一性。
        static void load_guided_assignments(PreProcessing& processing, DataReader& reader, Control& ctrl);
        // 月、周、日共用的指定人员校验，不通过时输出原因且不替换人员。
        static bool guided_assignment(const SingleNode& node, const std::string& job_id,
                                      PreProcessing& processing, const Control& ctrl, map_double_vec& assignments);
        // 生成初始节点
        static SingleNode original_node_generation(PreProcessing& processing, Control& ctrl);
        // 根据父节点生成子节点
        static SingleNode sub_node_generation(SingleNode& current_node, SingleBranch& sub_branch, PreProcessing& processing);
        // 三层统一入口，检查同班次去重、父班次人员池和实际时间冲突。
        static bool candidate_available(const SingleNode& node, const PreProcessing::Job& job,
                                        const std::string& doctor, const std::string& role,
                                        const PreProcessing& processing);
        // 接受分支后统一登记槽位、原班次已选医生、实际时间、负荷和假期。
        static void apply_assignment(SingleNode& node, const std::string& job_id,
                                     const map_double_vec& assignments, PreProcessing& processing);
        // 节点之间复制
        static void node_copy(SingleNode& original_node, SingleNode& copy_node);
        // 选择下一项月任务，MP 实班次优先于 PP/SP 虚班次，各类内部按开始时间升序。
        static void job_sequence_adjust(SingleNode& current_node, PreProcessing& processing);
        // 动态更新当前任务的可用资源池（并非更新所有任务的资源池）
        static void resource_pool_adjust(SingleNode& current_node, PreProcessing& processing, Control& ctrl);
    };

    class SolutionManager {
    public:
        // 检验当前节点是否到达叶子节点，是否要更新最优解
        static bool check_solution(SingleNode& current_node, Solution& solution);
    };

    // 上下界管理器
    class BoundManager {
    public:
        // 计算某个节点的松弛下界
        static void get_lower_bound(SingleNode& node, PreProcessing& processing, Control& ctrl);
        // 计算某个节点的上界
        static double get_upper_bound();
    };

    // 逻辑 Benders 管理器
    class LogicBendersManager {
    public:
        // bender逻辑的主函数，调用类内其余函数
        static void subproblem_alg(SingleNode& current_node, PreProcessing& processing, Solution& solution, Control& ctrl);

        // 子问题子函数：推算周以及日排班
        static bool subproblem_schedule(SingleNode& current_node, PreProcessing& processing, Solution& solution, const std::string& week, const std::string& layer, const Control& ctrl);

        // 子问题主入口：校验并在不可行时生成割并加入割池
        static void add_benders_cut(SingleNode& current_node, PreProcessing& processing, Solution& solution,
                                     const std::string& failed_job, const std::vector<std::string>& skill);
        // 去除所有周日贪婪指派，只保留固定月层决策，作为割的验证依据。
        static SingleNode monthly_projection(const SingleNode& node, PreProcessing& processing);
        // 联合匹配同一原周班次的需求名额，每名医生最多承担一个槽位。
        // 父池未完成时包含仍可选的静态候选，允许高估，禁止因低估而误剪。
        static bool check_support(const SingleNode& monthly_node, const LogicBendersCut& cut,
                                  PreProcessing& processing);
        // 增广路允许重排已有匹配，避免把一次贪婪选择失败当成联合不可行。
        static bool match_support_slot(const std::vector<std::vector<std::string>>& slots, int slot,
                                       std::map<std::string, int>& matched, std::set<std::string>& visited);
        // 所有固定任务及其槽位集合同时匹配时，才禁止该具体指派组合。
        static bool match_no_good_cut(const SingleNode& node, const LogicBendersCut& cut);
        // 删除月层条件并复验支持不足，提取可证明的冲突解释。
        static LogicBendersCut build_no_good_cut(const SingleNode& monthly_node, const LogicBendersCut& support,
                                                PreProcessing& processing);
        // 按目标、技能和条件去重，成功入池时更新生成统计。
        static bool insert_cut(LogicBendersCut cut, Solution& solution);

        // 检查分支是否违反割池中的任何割
        static void benders_branch_cut(SingleNode& current_node, PreProcessing& processing, std::vector<SingleBranch>& sub_branches, Solution& solution, Control& ctrl);
    };

    // 集合运算的部分
    class IntervalCalculator {
    public:
        // 集合增加元素,并检验合并
        static void intervals_plus(std::vector<std::vector<int>>& intervals, const std::vector<std::vector<int>>& new_intervals);
        // 集合扣减,包含全扣减与仅交集段扣减
        static std::vector<std::vector<int>> intervals_minus(std::vector<std::vector<int>>& intervals, const std::vector<int>& occupied);
    };

    // 通用功能函数
    class CommonUtils {
    public:
        // 打印功能
        static void print_local(const std::string& str, int print_on);
        // 计算任务区间与一组时间窗的交集，返回代表交集总时长的区间 [0, total_duration]
        // static std::vector<int> calculate_overlap_interval(const std::vector<int>& task_interval, std::vector<std::vector<int>>& time_windows);
        static int calculate_overlap_interval(const std::vector<int>& task_interval, std::vector<std::vector<int>>& time_windows);
    };
};

#endif
