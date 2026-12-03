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
        int index = 0; // 唯一数字索引
        int begin_time_int = 0;
        int end_time_int = 0;
        int duration = 0;
        int min_res_pool_size = 999; // 最小最大的资源池数量
        int max_res_pool_size = 0;
        int resource_num = 1; // 所需的资源数量，适用于拆分后任务

        double skill_scarcity = 0.0; // 所需要技能的稀缺程度 = 需满足的标签种类数 - 满足的资源数/100
        double workload = 0.0; // 班次的负荷
        double training_efficiency = 0.0; // 班次的培训价值

        std::string id; // 唯一字符串索引
        std::string label; // 任务拆分后会得到的标签
        std::string label_type; // real 为实任务，virtual 为虚任务，适用于拆分任务。
        std::string project_id; // 拆分前的同层任务编号。
        std::string monthly_project_id;
        std::string weekly_project_id;
        std::string type; // 月排班和周排班标识符（M/W）
        std::string duty_model; // 连续值班和分散值班标识符（C/S）
        std::string begin_time_str;
        std::string end_time_str;
        std::string date_time_str; // 班次所属的日期
        std::string upper_job; // 上层班次
        std::string week_id; // 属于第几周; // 上层班次
        std::string resource_label; // 所需要的技能标签，适用于拆分后任务

        std::vector<std::string> resource_skill; // 所需要的技能类型，适用于拆分后任务
        std::vector<std::string> resource_pool_vec; // 所需要的技能类型，适用于拆分后任务

        std::map<std::vector<std::string>, int> resource_skill_map = {}; // 所需要的技能类型
        std::map<std::vector<std::string>, std::string> resource_skill_label = {}; // 所需要的技能标签
        map_duo_vec resource_pool = {}; // 待选资源池
    };

    // 资源类
    class Resource {
    public:
        int index = 0; // 唯一数字索引
        std::string id; // 唯一字符串索引

        int scarcity = 0; // 资源拥有的最稀有的标签，其在所有资源中出现的次数，代表稀缺程度，数字越小越稀有

        std::vector<std::string> identity = {};
        std::vector<std::string> role = {};
        std::vector<std::string> title = {};
        std::vector<std::string> position = {};
        std::vector<std::string> department = {};
        std::vector<std::string> all_tags = {};

        std::vector<std::vector<int>> intervals = {};
        std::vector<std::string> interval_date = {};
        std::vector<std::vector<int>> holiday_intervals = {};
        std::vector<std::string> holiday_intervals_date = {};
    };

    // 类内数据
    class DataSet {
    public:
        // 原始的一级信息，以及参数
        std::map<std::string, Project> projects;
        std::map<std::string, Job> jobs;
        std::map<std::string, Resource> resources;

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
        double total_training_efficiency = 0.0; // 本次任务的总训练收益
        double total_workload = 0.0; // 本次任务的总负荷
        double total_achievable_holiday_hours = 0.0; // 理论最大可占用假期时长（小时）

        // 任务类
        // 全部任务
        tri_map_vec job_dict; // 全任务的结构
        map_vec job_structure; // 以月班次组id为索引，记录所有的下属实班次
        duo_map_vec job_week; // 按照周分类后的任务id
        std::vector<std::string> real_job = {};

        // 月度任务单独排序
        std::vector<std::string> monthly_job_comprehensive_ranking = {}; // 综合评价的任务执行序列
        std::vector<std::string> monthly_job_sorted_by_pool = {}; // 按照资源池大小排序
        std::vector<std::string> daily_job_sorted_by_training = {}; // 按照规培的效果排序

        std::vector<std::string> monthly_job = {}; // 任务集合
        std::vector<std::string> weekly_job = {};
        std::vector<std::string> daily_job = {};

        std::vector<std::string> monthly_job_sorted_by_workload = {}; // 按照工作量排序
        std::vector<std::string> weekly_job_sorted_by_workload = {};
        std::vector<std::string> daily_job_sorted_by_workload = {};

        std::vector<std::string> monthly_job_sorted_by_scarcity = {}; // 按技能紧缺程度排序
        std::vector<std::string> weekly_job_sorted_by_scarcity = {};
        std::vector<std::string> daily_job_sorted_by_scarcity = {};

        map_vec monthly_job_date; // 按照日期分类后的任务id
        map_vec monthly_job_class; // 按照未拆分的所属组别分类
        map_vec weekly_job_date;
        map_vec daily_job_date;

        // 资源类
        std::vector<std::string> STR_vec = {}; // 规培生名单

        map_vec resource_date_structure; // 按照日期分类
        map_vec resource_holiday_date_structure; // 按照休假日期分类
        map_vec resource_skill_structure; // 按照技能分类

        std::map<std::string, int> skill_holder_count; // 按照所掌握的技能统计资源数量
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
        // 未拆分任务预处理。
        static void job_preprocessing_mp(DataReader& reader, DataSet& data_set);
    };

    // 资源预处理函数
    class ResourcePreprocessing {
    public:
        static void resource_preprocessing(DataReader& reader, DataSet& data_set);
    };

    // 项目预处理函数
    class ProjectPreprocessing {
    public:
        static void project_preprocessing(DataReader& reader, DataSet& data_set);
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
    class CommonUtils {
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
