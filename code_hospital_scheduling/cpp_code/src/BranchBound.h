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
        bool guide_on = false; // 按求解器排程选择唯一人员方案。
        std::map<std::string, map_duo_vec> guide_assignments; // 任务、技能对应指定医生。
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

        map_duo_vec dynamic_resource_pool = {};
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

        int covered_job_num = 0; // 时间窗能覆盖的任务数

        double current_workload = 0.0;
        double current_holiday_occupation = 0.0;

        duo_vec job_record = {}; // 每条记录为 {执行任务ID, 班次内身份MP/PP/SP}。

        std::vector<std::vector<int>> dynamic_intervals = {}; // 可用的时间窗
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

        duo_map_vec job_pool_week; // 当前节点未完成的任务池按周分类
        duo_map_vec res_pool_week; // 当前节点可用的任务资源池按周分类

        map_vec job_pool_by_class; // 当前节点未完成任务按拆分前所属类别分类（DC_0401_identity:first_line,DC_0401_identity:second_line同属DC_0401类）
        map_vec res_pool_by_class; // 当前节点可用的任务资源池按所属的月任务分类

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

    // 子问题冲突证据。所有结论均限定在本次子问题入口，不直接作为月层局部割。
    struct SubConflict {
        std::string reason; // empty_domain、weekly_pool_* 或 branches_exhausted。
        std::string week; // 入口周编号，入口月池及历史时间窗仍是证明的必要上下文。
        std::set<std::string> tasks; // 失败涉及的实任务或周班次。
        std::set<std::pair<std::string, std::string>> decisions; // 仍需保留的具体指派条件 {任务,医生}。
        duo_vec exclusions; // 叶节点证据 {失败任务,候选医生,阻塞任务,原因,决策深度}，深度 0 表示入口条件。
    };

    class Solution {
    public:
        double lower_bound = 0.0;
        double upper_bound = 9999.0;

        std::vector<double> partial_lower_bound = {};
        std::vector<double> partial_upper_bound = {};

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

        double optimality_gap_percent = 100.0; // 最优性间隙 (%)
        int benders_subproblem_calls = 0; // 子问题调用次数
        size_t subproblem_nodes = 0; // 子 DFS 访问的节点数。
        size_t subproblem_empty_domains = 0; // 前向检查发现空池的次数。
        SubConflict last_subproblem_conflict; // 最近一次已证明不可行的入口冲突，不包含超时结果。
        SubConflict last_subproblem_blocker; // 最近一次局部失败的候选排除证据，不能视为整周不可行。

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
        // 同组校验
        static bool class_match_check(SingleNode& current_node, JobDecision& job, ResourceDecision& res, PreProcessing& processing);
        // 相似分支筛选，保留差异化的分支
        static void branch_filter(SingleNode& current_node, std::vector<SingleBranch>& sub_branches, PreProcessing& processing, Control& ctrl);
        // 分支排序
        static void branch_sort(SingleNode& current_node, std::vector<SingleBranch>& sub_branches, PreProcessing& processing, Control& ctrl);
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

    // 子问题专属搜索器，主 DFS 通过入口调用周层和日层联合搜索。
    class SubSearching {
    public:
        // 检查当周月任务完成条件，并将求解结果提交给主 DFS。
        static void subproblem_alg(SingleNode& node, PreProcessing& processing, Solution& solution, Control& ctrl);
        // 独立求解接口。返回 1 可行、0 穷尽不可行、-1 超时，失败时不修改入口节点。
        static int subproblem_schedule(SingleNode& node, PreProcessing& processing, Solution& solution,
                                       const std::string& week, Control& ctrl);
        // 预检查单个月任务的可行性（当一组月任务完成后，预先查看子任务是否均有至少一个可用的医生，如果没有则可以剪枝）
        static void subproblem_precheck(SingleNode& node, PreProcessing& processing);
        // 分支独占的可变状态，复制后只修改子节点，父层候选及用人记录不受影响。
        struct SearchState {
            SingleNode node; // 复用现有任务、资源与动态池结构，保留主任务 current_job。
            std::map<std::string, std::set<std::string>> used; // 同一原班次已使用的医生。
            std::map<std::string, std::map<std::string, int>> daily_use; // 周池内各医生的日实职责次数。
            std::vector<std::pair<std::string, std::string>> path; // 本次搜索决策路径，位置加一为深度。
        };
        PreProcessing& processing;
        Solution& solution;
        Control& ctrl;
        std::string week;
        std::vector<std::string> real_tasks; // 当周实任务，跨月组统一选择。
        map_vec base_pools; // 静态池与月池交集，整次调用内不变，按医生编号规范排序。
        map_vec weekly_slots; // 周虚职责名额，每个需求人数对应一个任务编号。
        map_vec fixed_virtual; // 入口已固定的虚职责，临时匹配不能被误当成固定方案。

        // 绑定本次调用上下文，不跨周或跨入口复用可变状态。
        SubSearching(PreProcessing& processing, Solution& solution, Control& ctrl, const std::string& week);
        // 按实任务均为单人的数据约定初始化基础候选与入口用人状态，不自动切换版本。
        void subproblem_preprocessing(SearchState& state);
        // 检查全局预算，超时只能返回未判定。
        bool time_expired();
        // 全量刷新未完成实任务动态池，并提取首个空池冲突。
        bool refresh_domains(SearchState& state, SubConflict& conflict);
        // 最小池优先，同大小时优先同池任务多的组，再按周任务及编号打破平局。
        std::string select_task(const SearchState& state);
        // 复制父状态并登记一项单人实职责，复用时间扣减和负荷计算。
        SearchState create_child(const SearchState& parent, const std::string& task, const std::string& doctor);
        // 检查周虚职责匹配，优先覆盖日任务已用医生，再补齐技能名额。
        bool complete_weekly_pools(SearchState& state, SubConflict& conflict);
        // 周池匹配的增广路径，不在函数内部定义临时递归函数。
        bool augment(const std::string& doctor, const std::map<std::string, std::vector<size_t>>& edges,
                     std::vector<std::string>& owner, std::vector<bool>& visited);
        // 提取一个被排除候选的直接阻塞决策，无法归因的剩余时间限制保留为入口条件。
        void explain_exclusion(const SearchState& state, const std::string& task,
                               const std::string& doctor, SubConflict& conflict);
        // 对周池等集合失败保守记录完整决策前缀，不生成未经证明的局部解释。
        void prefix_conflict(const SearchState& state, const std::string& reason,
                             const std::string& task, SubConflict& conflict);
        // 合并失败分支的依赖与涉及任务，叶节点详细证据另存，不随搜索树无限累计。
        void merge_conflict(SubConflict& target, const SubConflict& source);
        // 节点复制 DFS，完整失败后消除本层已穷尽的选择条件。
        int search(SearchState& state, SubConflict& conflict);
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
