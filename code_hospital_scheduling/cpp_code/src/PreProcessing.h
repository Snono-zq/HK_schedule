#ifndef PREPROCESSING_H
#define PREPROCESSING_H

#include "DataReader.h"
#include "tools.h"

class PreProcessing {
public:
    // 所需的数据结构
    // 项目类
    class Project {
    public:
        int index = 0;
        std::string id;
    };

    // 任务类
    class Job {
    public:
        int index = 0; // 拆分任务按生成顺序从 1 开始的数字编号，用于任务排序和决策记录。
        int begin_time_int = 0; // 开始时刻相对 20260401_080000 的秒数，不晚于基准时刻时记为 0(20260401_090000 对应 3600)。
        int end_time_int = 0; // 结束时刻相对 20260401_080000 的秒数，不晚于基准时刻时记为 0。
        int duration = 0; // 任务持续秒数，等于 end_time_int 减去 begin_time_int。
        int min_res_pool_size = 999; // 静态候选池规模的最小记录值，初值 999 与实际池大小取较小值，用于任务排序。
        int max_res_pool_size = 0; // 静态候选池规模的最大记录值，初值 0 与实际池大小取较大值。
        int resource_num = 1; // 拆分任务所需医生人数，实任务用于实际指派，虚任务用于候选登记名额。

        double skill_scarcity = 0.0; // 任务排序分值，需求标签数减去最少标签持有计数除以 100，持有计数按 999 封顶(需求标签数为 2，最少标签持有计数为 10 时，分值为 1.90)。
        double workload = 0.0; // 每名医生承担该实任务时累计的工作负荷值，来自输入 workload 字段。
        double training_efficiency = 0.0; // 任务培训收益值，用于日任务排序及规培医生参与日任务时的培训目标计算。

        std::string id; // 任务唯一字符串编号，原任务使用输入 id，拆分任务在原编号后拼接下划线和 skill_label(COORD_20260401_role:Third_line)。
        std::string project_id; // 拆分前的同层班次实例编号，取自输入 id，用于归组并关联 original_jobs(DC_260401/CR1_20260401)。
        std::string monthly_project_id; // 所属月层班次实例编号，月任务填写自身原实例编号，周日任务据此关联月层人员池(CR1_20260401 对应 DC_20260401)。
        std::string weekly_project_id; // 所属周层班次实例编号，周任务填写自身原实例编号，日任务据此关联周层人员池，月任务为空(CR1_20260401 及其下属日任务均对应 CR1_20260401)。
        std::string class_id; // 未拆分、且未按照日期展开的任务编号（DC/NC）

        std::string skill_label; // 拆分任务的完整技能需求字符串，保留标签维度前缀及斜杠分隔的组合要求(identity:first_line)。
        std::string type_label; // 实虚属性，real 表示产生实际占用的任务，virtual 表示登记下层候选医生的任务。
        std::string layer_type; // 排班层级，M 表示月任务，W 表示周任务，D 表示日任务。
        std::string duty_model; // 记录拆分前全部同类班次(DC_260401,DC_260407，...)被指定的排班模式(DDP或CDP)
        std::string begin_time_str; // 输入开始时间字符串，格式为 YYYYMMDD_HHMMSS。
        std::string end_time_str; // 输入结束时间字符串，格式为 YYYYMMDD_HHMMSS。
        std::string date_time_str; // 从开始时间提取的 YYYYMMDD 日期，用于任务按日归类及排程输出。
        std::string upper_job; // 输入 upper_shift 保存的上层基础班次编号，区别于带日期的父班次实例编号(CR1_20260401 的上层基础班次为 DC，月层实例编号则为 DC_20260401)。
        std::string week_id; // 排程周期内的周序号字符串，用于周任务池分类和子问题入口定位。
        std::string resource_label; // 任务职责类别，MP 为管理职责，PP 为临床实施职责，SP 为支持职责。

        // 拆分后的班次属性
        std::vector<std::string> resource_skill; // 从 skill_label 提取并去掉维度前缀的标签值列表，候选医生须同时满足全部标签(role:Third_line 转为 {"Third_line"})。
        std::vector<std::string> resource_pool_vec; // 满足全部需求标签的静态医生编号列表，预处理时仅筛选技能，供动态池初始化和重建。

        // 原始班次属性
        std::vector<std::string> job_class;
        // 原始班次实例拆分得到的全部任务编号，仅在 original_jobs 中填充(COORD_20260401 对应 {"COORD_20260401_position:Senior_Medical_Officer", "COORD_20260401_role:Third_line"})。
        duo_vec resource_info_vec = {}; // 原始班次的需求项列表，每项依次保存完整技能字符串、人数数字串和职责类别(单项为 {"role:Third_line", "1", "PP"})。
        std::map<std::string, int> resource_num_map = {}; // 原始班次按 skill_label 记录的需求人数，用于检查对应需求项的登记人数及剩余名额({"role:Third_line", 1} 表示该技能需求项需要 1 名医生)。
        map_vec resource_pool_map = {}; // 原始班次每个标签对应的静态资源池

        // 特殊约束信息
        map_str mandatory_resource = {};
        map_str avoidance_resource = {};
        // 补班次的信息
        int append_begin_time_int = 0; // 特殊约束中触发补班次后，更新该值，位于原班次后但间隔时间最小
        int append_end_time_int = 0; //
    };

    // 资源类
    class Resource {
    public:
        int index = 0; // 医生按输入顺序从 1 开始的数字编号，用于决策记录及候选排序的平局处理。
        std::string id; // 输入 id 字段中的医生唯一编号，用于候选池、指派记录和资源映射。

        int scarcity = 0; // 医生所持标签中最小的资源列表计数，值越小表示拥有越稀缺的标签，用于分支筛选和排序(某医生两个标签的资源计数分别为 3 和 20，其 scarcity 为 3)。

        std::vector<std::string> identity = {}; // 人员身份标签列表，由输入 identity 按斜杠拆分(Team_Leader、Core_Member)。
        std::vector<std::string> role = {}; // 人员角色及值班线别标签列表，由输入 role 按斜杠拆分(Fifth_line、Fourth_line)。
        std::vector<std::string> title = {}; // 专业职称标签列表，由输入 title 按斜杠拆分(Chief_Physician、Associate_Chief_Physician)。
        std::vector<std::string> position = {}; // 任职岗位标签列表，由输入 position 按斜杠拆分(Consultant、Senior_Medical_Officer)。
        std::vector<std::string> department = {}; // 科室及专业方向标签列表，由输入 department 按斜杠拆分。
        std::vector<std::string> all_tags = {}; // 依次合并身份、角色、职称、岗位和科室标签，原始数据已避免重复，用于技能匹配和标签统计。

        std::vector<std::vector<int>> intervals = {}; // 输入 free_intervals 转换的静态可用时间窗，每项为起止秒数，基准为 20260401_080000({{0, 32400}} 表示 20260401 当天 08:00 至 17:00 可用)。
        std::vector<std::string> interval_date = {}; // 由可用时间窗提取的 YYYYMMDD 日期列表，按日建立资源索引前另行去重。
        std::vector<std::vector<int>> holiday_intervals = {}; // 输入 holiday_intervals 转换的休假时间窗，每项为同一基准下的起止秒数，用于计算假期占用。
        std::vector<std::string> holiday_intervals_date = {}; // 由休假时间窗提取的 YYYYMMDD 日期列表，按日建立休假资源索引前另行去重。

        // 特殊约束信息
        std::map<std::string, int> assignment_limit = {}; // 针对某一类任务（DC），在整个周期中只能被指派n次{DC:n}
        std::map<std::string, std::vector<std::vector<int>>> intervals_class = {}; // 针对班次作业间隔，专门使用的静态修正时间窗{"COORD":{{0, 32400}}}
        std::map<std::string, int> intervals_offset = {}; // 班次作业间隔的偏移量，等于两次间隔的时间
    };

    // 类内数据
    class DataSet {
    public:
        // 原始的一级信息，以及参数
        std::map<std::string, Project> projects;
        std::map<std::string, Job> original_jobs; // 按原班次实例编号保存拆分前的需求及拆分任务列表(DC_20260401)。
        std::map<std::string, Job> jobs; // 按拆分任务编号保存任务信息，每个任务对应一组技能需求(DC_20260401_role:Third_line)。
        std::map<std::string, Resource> resources; // 按医生编号保存静态信息，包括人员标签、可用时间和休假时间。

        // 遍历和输出排班使用的日期列表，格式为 YYYYMMDD，当前固定为 20260401 至 20260520。
        std::vector<std::string> scheduling_horizon = {
            "20260401", "20260402", "20260403", "20260404", "20260405",
            "20260406", "20260407", "20260408", "20260409", "20260410",
            "20260411", "20260412", "20260413", "20260414", "20260415",
            "20260416", "20260417", "20260418", "20260419", "20260420",
            "20260421", "20260422", "20260423", "20260424", "20260425",
            "20260426", "20260427", "20260428", "20260429", "20260430",
            "20260501", "20260502", "20260503", "20260504", "20260505",
            "20260506", "20260507", "20260508", "20260509", "20260510",
            "20260511", "20260512", "20260513", "20260514", "20260515",
            "20260516", "20260517", "20260518", "20260519", "20260520",
        };

        // 任务和资源相关的统计后的二级信息
        double total_training_efficiency = 0.0; // 全部日层拆分任务的培训收益之和，不乘需求人数，用于培训目标归一化。
        double total_workload = 0.0; // 全部实任务的总工作负荷，逐项累加 workload 乘以 resource_num。
        double total_achievable_holiday_hours = 0.0; // 假期目标的归一化基准，按各拆分任务需求人数选取最大的候选休假重叠时长后求和，单位小时。

        // 任务类
        // 全部任务
        tri_map_vec job_dict; // 按日期、月拆分任务、周拆分任务组织日任务列表，用于分层模拟排班(["20260401"][月任务编号][周任务编号])。
        map_vec job_structure; // 按原月班次实例编号汇总下属周实任务和日实任务编号(DC_20260401 对应其下属 PP、SP 实任务)。
        duo_map_vec job_week; // 按周号和层级保存全部拆分任务编号(["1"]["W"] 为第 1 周的周层任务)。
        std::vector<std::string> real_job = {}; // 全部实任务编号，按静态候选人数从少到多排序，同人数时按编号排序，用于初始解搜索。

        // 按不同标准排序的任务编号
        std::vector<std::string> monthly_job_comprehensive_ranking = {}; // 主搜索的月任务初始顺序，依次按实任务优先、日期升序、技能稀缺分值降序、数字编号升序排列。
        std::vector<std::string> monthly_job_sorted_by_pool = {}; // 按 min_res_pool_size 从小到大排列的月层拆分任务编号。
        std::vector<std::string> daily_job_sorted_by_training = {}; // 按 training_efficiency 从高到低排列的日层拆分任务编号。

        std::vector<std::string> monthly_job = {}; // 全部月层拆分任务编号，包含实任务和虚任务。
        std::vector<std::string> weekly_job = {}; // 全部周层拆分任务编号，包含实任务和虚任务。
        std::vector<std::string> daily_job = {}; // 全部日层拆分任务编号。

        std::vector<std::string> monthly_job_sorted_by_workload = {}; // 按单人工作负荷 workload 从高到低排列的月任务编号，用于下界计算。
        std::vector<std::string> weekly_job_sorted_by_workload = {}; // 按单人工作负荷 workload 从高到低排列的周任务编号，用于下界计算。
        std::vector<std::string> daily_job_sorted_by_workload = {}; // 按单人工作负荷 workload 从高到低排列的日任务编号，用于下界计算。

        std::vector<std::string> monthly_job_sorted_by_scarcity = {}; // 按 skill_scarcity 分值从高到低排列的月层拆分任务编号。
        std::vector<std::string> weekly_job_sorted_by_scarcity = {}; // 按 skill_scarcity 分值从高到低排列的周层拆分任务编号。
        std::vector<std::string> daily_job_sorted_by_scarcity = {}; // 按 skill_scarcity 分值从高到低排列的日层拆分任务编号。

        map_vec monthly_job_date; // 按开始日期归组的月层拆分任务编号(["20260401"] 为当天开始的月任务)。
        map_vec monthly_job_class; // 按原月班次实例归组的全部拆分任务编号(DC_20260401 对应该实例的各技能需求任务)。
        map_vec weekly_job_date; // 按开始日期归组的周层拆分任务编号。
        map_vec daily_job_date; // 按开始日期归组的日层拆分任务编号。

        // 资源类
        std::vector<std::string> STR_vec = {}; // 具有 Resident_(Standardized_Training) 标签的医生编号列表，用于识别规培医生。

        map_vec resource_date_structure; // 按可用日期归组的医生编号，同一日期内不重复(["20260401"] 为该日有可用时间的医生)。
        map_vec resource_holiday_date_structure; // 按休假日期归组的医生编号，同一日期内不重复，不表示全天休假。
        map_vec resource_skill_structure; // 按单个标签值归组的医生编号列表(["Third_line"] 为具有该标签的医生，不带 role 前缀)。

        std::map<std::string, int> skill_holder_count; // 各标签在医生 all_tags 中的出现次数，用于稀缺度计算及稀缺技能保护(["Third_line"] 为该标签的计数)。
        duo_map_vec rank_balance; // 特殊规则，根据职位决定值班数量大小，用班次的class id索引，再索引"larger","smaller"
        std::map<std::string, std::vector<int>> append_job_info = {};
    };

    DataSet data_set;

    // 功能函数部分
    // 主函数，存储中间数据，调用其它父类函数实现类功能
    void main_preprocessing(DataReader& reader);

    // 任务预处理函数
    class JobPreprocessing {
    public:
        // 拆分任务预处理。
        static void job_preprocessing(DataReader& reader, DataSet& data_set);
    };

    // 资源预处理函数
    class ResourcePreprocessing {
    public:
        static void resource_preprocessing(DataReader& reader, DataSet& data_set);
    };

    // 特殊约束处理
    class RulePreprocessing {
    public:
        // 特殊约束的接口
        static void rule_analysis(DataReader& reader, DataSet& data_set);
        static void load_rule_mandatory(map_str& info, DataSet& data_set);
        static void load_rule_association(map_str& info, DataSet& data_set);
        static void load_rule_duty_pattern(map_str& info, DataSet& data_set);
        static void load_rule_avoided(map_str& info, DataSet& data_set);
        static void load_rule_shift_interval(map_str& info, DataSet& data_set);
        static void load_rule_workload_limit(map_str& info, DataSet& data_set);
        static void load_rule_rank_balance(map_str& info, DataSet& data_set);
    };

    // 高级预处理函数，得出二级信息
    class AdvancedPreprocessing {
    public:
        // 解析任务与资源的基本类
        static void job_resource_analysis(DataSet& data_set);
        // 任务部分的统计、分类
        static void job_analysis(DataSet& data_set);
        // 资源部分的统计、分类
        static void resource_analysis(DataSet& data_set);
        // 计算理论最大可占用假期时长（与指派无关的常数上界）
        static void holiday_analysis(DataSet& data_set);
        // 功能函数：判断任务和资源技能是否匹配
        static bool match_check(const std::vector<std::string>& skills_vec, Resource& res);
    };

    // 通用功能函数
    class ToolUtils {
    public:
        static std::vector<std::string> string_split(const std::string& str, char split);
        static int string_to_int(const std::string& str, const std::string& column_name);
        // 将任意时间字符串转换为整数，如果给了基准时间则转换为相对于基准时间的整数
        static int string_to_timestamp(const std::string& str, std::string standard_time = "20260401_080000");
        // 给定开始结束时间的字符串，识别出这段时间内的所有date
        static std::vector<std::string> get_days_in_interval(const std::string& begin_str, const std::string& end_str);
    };
};

#endif
