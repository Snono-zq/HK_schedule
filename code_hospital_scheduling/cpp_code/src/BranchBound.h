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

        std::string identity_label; // 标记该资源是以何种身份被指派的（MP,PP,SP）
        std::string skill_label; // 标记该资源是为满足哪种技能（identity:Team_Leader）

        std::vector<std::string> job_record = {};

        // std::vector<std::vector<int>> dynamic_intervals = {}; // 可用的时间窗
        std::vector<std::vector<int>> dynamic_monthly_intervals = {}; // 月度计划中可用的时间窗
        std::vector<std::vector<int>> dynamic_weekly_intervals = {}; // 周计划中可用的时间窗
        std::vector<std::vector<int>> dynamic_daily_intervals = {}; // 日计划中可用的时间窗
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
        double_map_vec resource_pool_week; // 当前节点可用的任务资源池按周分类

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
        std::vector<std::string> forbidden_resources; // 禁止同时出现的医生 ID 集合
        std::string trigger_context; // 触发割的上下文（如 "周三白班手术室不可行"）
        int trigger_date = 0; // 触发割的日期（如 20260402）
        int cut_type = 0; // 0 = No-good cut, 保留扩展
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
        // 时间窗可行性检验
        static bool interval_match_check(JobDecision& job, ResourceDecision& res, PreProcessing& processing, const std::string& res_label = "MP");
        // 相似分支筛选，保留差异化的分支
        static void branch_filter(SingleNode& current_node, std::vector<SingleBranch>& sub_branches, PreProcessing& processing, Control& ctrl);
        // 分支排序
        static void branch_sort(SingleNode& current_node, std::vector<SingleBranch>& sub_branches, PreProcessing& processing, Control& ctrl);
    };

    // 特殊规则动态筛选，后续接入分支筛选之后、分支打分之前
    class RuleManager {
    public:
    };

    // 节点相关的所有处理函数
    class NodeManager {
    public:
        // 生成初始节点
        static SingleNode original_node_generation(PreProcessing& processing, Control& ctrl);
        // 根据父节点生成子节点
        static SingleNode sub_node_generation(SingleNode& current_node, SingleBranch& sub_branch, PreProcessing& processing);
        // 节点之间复制
        static void node_copy(SingleNode& original_node, SingleNode& copy_node);
        // 动态更新任务序列，并选取当前任务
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
        static bool subproblem_schedule(SingleNode& current_node, PreProcessing& processing, Solution& solution, const std::string& week, const std::string& layer);

        // 子问题主入口：校验并在不可行时生成割并加入割池
        static void add_benders_cut(SingleNode& current_node, PreProcessing& processing, Solution& solution);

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
