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
        bool initial_on = false; // 初始解总开关，关闭时生成、验证、上界和分支引导均停用。
        std::string initial_failure; // 初始解搜索首次拒绝的具体任务或标签证据。
        int initial_schedule_mode = 0; // 0 关闭分支引导，1 优先初始解，2 固定部分初始解。
        double initial_fixed_ratio = 0.5; // 模式 2 按月班次组固定的比例。
        std::map<std::string, map_duo_vec> initial_assignments;
        std::set<std::string> initial_fixed_tasks;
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
        int index = 0; // 对应 PreProcessing::Job 的数字编号。
        std::string id; // 对应拆分任务的唯一编号(COORD_20260401_role:Third_line)。

        int status = 0; // 任务完成状态，0 为未完成，1 为已完成，实任务和虚任务均使用 1。
        std::vector<std::string> assigned_res_vec = {}; // 当前已选医生编号，实任务记录执行人员，虚任务记录供下层使用的人员。
        std::vector<std::string> dynamic_resource_pool_vec = {}; // 当前候选医生编号列表，由静态池初始化，随搜索筛选和排序。

        // 原始班次
        map_vec dynamic_assigned_res_map = {}; // 原始班次按 skill_label 记录当前实际占用的资源id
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
        int index = 0; // 对应 PreProcessing::Resource 的数字编号，用于候选排序。
        std::string id; // 医生唯一编号，与静态资源表中的 id 一致(ChanShuFat)。

        int covered_job_num = 0; // 临时变量，记录医生被指派给某个月虚班次时，能覆盖其下属的子任务数量，仅作估计

        double current_workload = 0.0; // 该医生在当前节点已承担实任务的累计工作负荷。
        double current_holiday_occupation = 0.0; // 该医生已承担实任务占用的休假秒数(3600 表示占用 1 小时)。

        duo_vec job_record = {}; // 已承担实任务的记录，每项保存任务编号和职责类别({"CR1_20260401_identity:Core_Member", "PP"})。
        duo_map_vec job_record_by_date = {}; // 按日期和检查类别保存任务编号，当前只写入 full_check(["20260401"]["full_check"] 为当日实任务列表)。
        std::map<std::string, int> job_record_by_class = {}; // 按任务的类别（DC、NC）记录，{DC:3}指已经承担了3次DC班次

        std::vector<std::vector<int>> dynamic_intervals = {}; // 扣除已指派实任务后的剩余可用时间窗，沿用静态池的秒数基准({{0, 3600}, {7200, 32400}})。
        std::map<std::string, std::vector<std::vector<int>>> dynamic_intervals_class = {}; // 针对班次作业间隔，动态修正的时间窗
    };

    class SingleNode {
    public:
        int benders_cut = 0; // 节点不可行标记，0 为未标记，1 为候选不足或子问题失败等原因导致无法继续。

        double upper_bound = 0;
        double lower_bound = 0; // 当前节点的目标下界，用于剪枝，完整排程时作为该方案的目标值。

        std::vector<double> partial_lower_bound = {}; // 下界的三个加权分项，依次为工作负荷不均衡、假期占用和培训损失。

        std::string current_job; // 主 DFS 当前处理的月层拆分任务编号，子 DFS 不覆盖它。
        std::string node_type; // 主搜索节点标记，初始化为 root，月任务池清空后设为 leaf，中间节点沿用父节点标记。

        std::vector<std::string> job_pool = {}; // 主 DFS 尚未完成的月层拆分任务编号列表，首项为下一项待处理任务。

        duo_map_vec job_pool_week; // 按周号和层级保存任务编号，主搜索完成月任务后将其移除(["1"]["M"] 为第 1 周剩余月任务)。
        duo_map_vec res_pool_week; // 按周号保存下层医生池，W 来自月虚任务，D 来自已完成的周虚任务(["1"]["W"])。

        map_vec job_pool_by_class; // 按原月班次实例归组的未完成拆分任务，用于判断该实例是否已排完(DC_20260401 对应其剩余拆分任务)。
        map_vec res_pool_by_class; // 按月班次实例汇总虚任务登记的医生，供下层任务使用(DC_20260401 对应该月班次的 PP、SP 医生)。

        std::map<std::string, JobDecision> job_map = {}; // 拆分任务(DC_20260401_identity:Core_Member)决策，包括完成状态、已选医生和动态候选池。
        std::map<std::string, JobDecision> original_job_map = {}; // 未拆分的任务(DC_20260401)对应的决策变量
        std::map<std::string, ProjectDecision> project_map = {}; // 按项目编号保存项目决策，当前仅在根节点从 projects 初始化。
        std::map<std::string, ResourceDecision> resource_map = {}; // 按医生编号保存资源决策，包括累计负荷、任务记录和剩余时间窗。

        tri_map_int rank_balance_record = {}; // 分班次记录当前人员承担的任务数

        // 子 DFS 的入口上下文与分支状态，均随节点复制，提交主问题前清理。
        std::string sub_week; // 本次子 DFS 求解的周号，与 Job::week_id 一致("1" 表示第 1 周)。
        std::vector<std::string> sub_real_tasks; // 本次子 DFS 涉及的周、日实任务编号，包含入口时已经指派的任务。
        map_vec sub_base_pools; // 各实任务与入口月池取交集后的候选医生，指引模式限于指定人员，子搜索中保持不变。
        map_vec sub_weekly_slots; // 按周班次实例保存周虚任务名额，同一任务编号出现两次表示需要 2 名医生。
        map_vec sub_fixed_virtual; // 子搜索入口已固定的周虚任务及其医生列表，匹配时不能换人。
        std::map<std::string, std::set<std::string>> sub_used; // 按原班次实例记录实任务已用医生，防止同一班次的多个职责重复选人。
        std::map<std::string, std::map<std::string, int>> sub_daily_use; // 按周班次实例和医生编号统计日实任务次数，用于周池匹配和优先复用(某医生承担 2 个日任务则计为 2)。
        std::vector<std::pair<std::string, std::string>> sub_path; // 本次子 DFS 新增的指派顺序，每项为任务编号和医生编号，第一项的决策深度为 1。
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
        int total_nodes = 0; // 搜索树总节点数
        int pruned_by_bound = 0; // 界剪枝次数，依托bb常规的上下界
        int pruned_by_infeasibility = 0; // 不可行剪枝次数，依托逻辑benders割
        int subproblem_calls = 0; // 子问题调用次数

        double optimality_gap_percent = 100.0; // 最优性间隙 (%)
        double total_time_seconds = 0.0; // 总运行时间
    };

    Solution bb_solution; // 搜索最终的结果记录

    // 主接口函数
    void main_branch_bound(PreProcessing& processing, DataReader& reader);

    // 构建完整初始解
    class InitialSchedule {
    public:
        // 构建实班次并补全虚班次，指引验证成功后保存完整初始解。
        static SingleNode main_initial_schedule(const SingleNode& root_node, PreProcessing& processing, Control& ctrl);
        // 获取下一个待作业任务
        static void get_next_job(SingleNode& node, PreProcessing& processing);
        // 资源使用顺序排序
        static void dynamic_resource_sorted(SingleNode& node, PreProcessing& processing, Control& ctrl);
        // 遍历资源池
        static std::string enumerate_resource(std::vector<SingleNode>& current_nodes, PreProcessing& processing, size_t position, std::vector<size_t>& next_doctor);
        // 按虚任务自身技能补足月层名额，保留实任务确定的登记身份，失败不修改输入节点。
        static bool virtual_job_assign(SingleNode& node, PreProcessing& processing, Control& ctrl);
    };

    // 分支管理相关函数
    class BranchManager {
    public:
        // 搜索框架主函数
        static SingleNode bb_searching(SingleNode& current_node, Solution& solution, Control& ctrl, PreProcessing& processing);
        // 生成分支主函数
        static std::vector<SingleBranch> branch_generation(SingleNode& current_node, PreProcessing& processing, Control& ctrl);
        // 时间窗可行性检验
        static bool interval_match_check(JobDecision& job, ResourceDecision& res, PreProcessing& processing, const std::string& res_label = "MP");
        // 按指定月任务和医生的剩余时间窗计算下层覆盖数量。
        static int count_covered_subjobs(const SingleNode& node, const std::string& task_id,
                                         const std::string& doctor_id, const PreProcessing& processing);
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
        static SingleNode root_node_generation(PreProcessing& processing, Control& ctrl);
        // 根据父节点生成子节点
        static SingleNode sub_node_generation(SingleNode& current_node, SingleBranch& sub_branch, PreProcessing& processing);
        // 节点之间复制
        static void node_copy(const SingleNode& original_node, SingleNode& copy_node);
        // 登记一名医生的实职责占用，供主子节点生成共同调用。
        static void real_resource_assignment(SingleNode& node, const std::string& job_id, const std::string& resource_id, PreProcessing& processing);
        // 动态更新任务序列，并选取当前任务
        static void job_sequence_adjust(SingleNode& current_node, PreProcessing& processing);
        // 共用批量刷新入口，按模式检查全部未完成月任务或当前周实任务。
        static bool resource_pool_adjust(SingleNode& node, PreProcessing& processing, Control& ctrl, bool is_subproblem = false);
    };

    class SolutionManager {
    public:
        // 检验当前节点是否到达叶子节点，是否要更新最优解
        static bool check_solution(SingleNode& current_node, Solution& solution);
        // 解初始化
        static Solution initialization(SingleNode& root_node, SingleNode& feasible_node);
        // 最终解提取
        static void get_final_solution(Solution& original_solution, Solution& final_solution, Control& ctrl);
    };

    // 上下界管理器
    class BoundManager {
    public:
        // 计算某个节点的松弛下界
        static void get_lower_bound(SingleNode& node, PreProcessing& processing, Control& ctrl);
        static double lb_workload(SingleNode& node, PreProcessing& processing, Control& ctrl);
        static double lb_holiday(SingleNode& node, PreProcessing& processing, Control& ctrl);
        static double lb_training(SingleNode& node, PreProcessing& processing, Control& ctrl);
    };

    // 子问题静态搜索函数集合，不实例化搜索器，节点状态统一由 SingleNode 持有。
    class SubSearching {
    public:
        // 检查当周月任务完成条件，并将求解结果提交给主 DFS。
        static void subproblem_alg(SingleNode& node, PreProcessing& processing, Solution& solution, Control& ctrl);
        // 独立求解接口。返回 1 可行、0 穷尽不可行、-1 超时，失败时不修改入口节点。
        static int subproblem_schedule(SingleNode& node, PreProcessing& processing, Solution& solution,
                                       const std::string& week, Control& ctrl);
        // 预检查单个月任务的可行性（当一组月任务完成后，预先查看子任务是否均有至少一个可用的医生，如果没有则可以剪枝）
        static void subproblem_precheck(SingleNode& node, PreProcessing& processing);
        // 初始化当周任务与入口状态，保留主问题任务游标及月任务池。
        static void original_node_generation(SingleNode& node, PreProcessing& processing,
                                             const std::string& week, Control& ctrl);
        // 清理本次子搜索辅助属性，不改变已完成的任务和资源决策。
        static void subproblem_state_clear(SingleNode& node);
        // 最小动态池优先，返回子任务编号而不覆盖主问题 current_job。
        static std::string job_sequence_adjust(const SingleNode& node, PreProcessing& processing);
        // 每名候选医生对应一个 SingleBranch，不截断子问题候选。
        static std::vector<SingleBranch> branch_generation(const SingleNode& node,
                                                           const std::string& task, PreProcessing& processing);
        // 保留日任务复用、人员稀缺度和编号的原排序顺序。
        static void branch_sort(const SingleNode& node, std::vector<SingleBranch>& branches,
                                PreProcessing& processing);
        // 复制节点并登记单人实职责，主子 DFS 使用相同节点与分支类型。
        static SingleNode sub_node_generation(const SingleNode& parent, const SingleBranch& branch,
                                              PreProcessing& processing);
        // 检查周虚职责匹配，优先覆盖日任务已用医生，再补齐技能名额。
        static bool complete_weekly_pools(SingleNode& node, SubConflict& conflict,
                                          PreProcessing& processing, Solution& solution, Control& ctrl);
        // 周池匹配增广路径，保持超时中断及可重新分配语义。
        static bool augment(const std::string& doctor, const std::map<std::string, std::vector<size_t>>& edges,
                            std::vector<std::string>& owner, std::vector<bool>& visited,
                            Solution& solution, Control& ctrl);
        // 提取候选排除证据，入口已有占用保持深度零。
        static void explain_exclusion(const SingleNode& node, const std::string& task,
                                      const std::string& doctor, SubConflict& conflict, PreProcessing& processing);
        // 周池集合失败保守记录完整决策前缀，不生成月层局部割。
        static void prefix_conflict(const SingleNode& node, const std::string& reason,
                                    const std::string& task, SubConflict& conflict);
        // 合并失败分支证据，不累计叶节点详细记录。
        static void merge_conflict(SubConflict& target, const SubConflict& source);
        // 与主 DFS 同名，保留可行、穷尽不可行和超时三态返回。
        static int bb_searching(SingleNode& node, Solution& solution, Control& ctrl,
                                PreProcessing& processing, SubConflict& conflict);
    };


    // 通用功能函数
    class ToolUtils {
    public:
        // 打印功能
        static void print_local(const std::string& str, int print_on = 1);
        // 计算任务区间与一组时间窗的交集，返回代表交集总时长的区间 [0, total_duration]
        static int calculate_overlap_interval(const std::vector<int>& task_interval, std::vector<std::vector<int>>& time_windows);
        // 集合扣减,包含全扣减与仅交集段扣减
        static std::vector<std::vector<int>> intervals_minus(std::vector<std::vector<int>>& intervals, const std::vector<int>& occupied);
        // 时间判断
        static bool time_expired(Control& ctrl);
    };
};

#endif
