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
        duo_map_vec job_record_by_date = {}; // 第一层索引是日期，第二层索引是 "full check"/"partial check"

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


        // 子 DFS 的入口上下文与分支状态，均随节点复制，提交主问题前清理。
        std::string sub_week;
        std::vector<std::string> sub_real_tasks;
        map_vec sub_base_pools; // 静态候选与入口月池交集，递归中只读。
        map_vec sub_weekly_slots; // 周虚职责名额，重复任务编号代表多个名额。
        map_vec sub_fixed_virtual; // 仅记录入口已固定的虚职责。
        std::map<std::string, std::set<std::string>> sub_used; // 同一原班次的实职责已用医生。
        std::map<std::string, std::map<std::string, int>> sub_daily_use; // 各周池内医生的日实职责次数。
        std::vector<std::pair<std::string, std::string>> sub_path; // 本次入口新增决策，位置加一为深度。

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

    // 底向上构建完整初始解，结果仅用于提供上界，不覆盖主 DFS 根节点。
    class InitialSchedule {
    public:
        // 构建实班次并补全虚班次，指引验证成功后保存完整初始解。
        void main_initial_schedule(const SingleNode& root_node, PreProcessing& processing, Control& ctrl);
        // 将通过指引验证的完整初始解写入解记录和全局上界。
        void solution_update(Solution& solution, const Control& ctrl) const;
        // 读取初始解分支控制参数，缺省关闭分支引导。
        static void configure(Control& ctrl, DataReader& reader);
        // 排序和筛选之后恢复初始解分支，模式 2 对固定任务仅保留该分支。
        static void branch_adjust(const SingleNode& node, std::vector<SingleBranch>& branches,
                                  const std::string& task, PreProcessing& processing, Control& ctrl);
        // 为模式 2 固定组内的周虚职责，子 DFS 不得重新匹配这些指派。
        static void subproblem_prepare(SingleNode& node, PreProcessing& processing, Control& ctrl);
        // 虚任务跳过医生时间窗校验，实任务继续使用原校验。
        static bool resource_time_check(JobDecision& job, ResourceDecision& res, PreProcessing& processing, const Control& ctrl);

    private:
        bool solution_found = false;
        SingleNode initial_node;
        // 用当前生成的完整初始解作为指引重放主子 DFS，成功后采用重放节点。
        static bool guide_validation(const SingleNode& root, SingleNode& candidate, PreProcessing& processing, Control& ctrl);
        // 按完整初始解建立优先分支和固定月班次组。
        static void prepare_branches(const SingleNode& candidate, PreProcessing& processing, Control& ctrl);

        // 指派日实班次，检查技能、时间及上层继承资格。
        static bool daily_real_schedule(SingleNode& node, PreProcessing& processing, Control& ctrl);
        // 检查日层已用医生能否联合匹配对应周层标签及人数名额。
        static bool weekly_label_check(SingleNode& node, PreProcessing& processing, Control& ctrl);
        // 指派周实班次，与已指派日实班次统一核算实际占用。
        static bool weekly_real_schedule(SingleNode& node, PreProcessing& processing, Control& ctrl);
        // 检查周日层所需医生集合能否联合匹配月层标签及人数名额。
        static bool monthly_label_check(SingleNode& node, PreProcessing& processing, Control& ctrl);
        // 指派月实班次，保留上下层实际职责及候选池之间的兼容性。
        static bool monthly_real_schedule(SingleNode& node, PreProcessing& processing, Control& ctrl);
        // 补全周、月虚班次人数，只登记候选池，不产生实际占用。
        static bool virtual_schedule_completion(SingleNode& node, PreProcessing& processing, Control& ctrl);
        // 检查三层实班次人数、技能、时间、同班次去重及周月标签继承。
        static bool check_solution(SingleNode& node, PreProcessing& processing, Control& ctrl);
        // 在全部任务完成后计算目标值，供初始解上界使用。
        static bool objective_evaluation(SingleNode& node, PreProcessing& processing, Control& ctrl);
        // 分层实班次搜索，后续层失败时回退到前层，保留全部候选。
        static bool real_schedule_search(SingleNode& node, PreProcessing& processing, Control& ctrl,
                                         const std::string& layer);
        // 初始解阶段只使用全局最大时限，不使用已有完整解的软时限。
        static bool time_expired(Control& ctrl);
        // 对已用医生与周或月虚职责名额执行标签匹配，不补全或提交虚班次。
        static bool label_match_check(SingleNode& node, PreProcessing& processing, Control& ctrl,
                                      const std::string& layer);
        // 通过增广路径检查必须覆盖的医生集合能否匹配全部所需名额。
        static bool label_match_augment(const std::string& doctor,
                                        const std::map<std::string, std::vector<size_t>>& edges,
                                        std::vector<std::string>& owner, std::vector<bool>& visited, Control& ctrl);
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
        static SingleNode original_node_generation(PreProcessing& processing, Control& ctrl,
                                                   InitialSchedule& initial_schedule);
        // 根据父节点生成子节点
        static SingleNode sub_node_generation(SingleNode& current_node, SingleBranch& sub_branch, PreProcessing& processing);
        // 节点之间复制
        static void node_copy(const SingleNode& original_node, SingleNode& copy_node);
        // 登记一名医生的实职责占用，供主子节点生成共同调用。
        static void real_resource_assignment(SingleNode& node, const std::string& task,
                                             const std::string& doctor, PreProcessing& processing);
        // 动态更新任务序列，并选取当前任务
        static void job_sequence_adjust(SingleNode& current_node, PreProcessing& processing);
        // 共用批量刷新入口，按模式检查全部未完成月任务或当前周实任务。
        static bool resource_pool_adjust(SingleNode& node, PreProcessing& processing, Control& ctrl,
                                         bool is_subproblem, SubConflict& conflict);
        // 保留原单任务刷新实现，正常搜索不再调用。
        static void resource_pool_adjust_old(SingleNode& current_node, PreProcessing& processing, Control& ctrl);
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
        // 检查全局预算，超时只能返回未判定。
        static bool time_expired(Solution& solution, Control& ctrl);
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
