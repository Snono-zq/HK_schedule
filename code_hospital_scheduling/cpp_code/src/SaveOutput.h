//
// Created by cf_lab on 2026/4/9.
//

#ifndef SAVEOUTPUT_H
#define SAVEOUTPUT_H

#include "BranchBound.h"
#include "PreProcessing.h"
#include "tools.h"

class SaveOutput {
public:
    // 输出文件的位置
    std::string save_file_path = "../output/";

    // 主函数
    void main_save_output(BranchBound& bb, PreProcessing& processing, DataReader& reader);

    // 输出计算结果
    void schedule_date_output(BranchBound& bb, PreProcessing& processing, DataReader& reader);

    // 按原班次汇总全部实虚任务指派，输出与 solver 相同的七列排班信息。
    void schedule_shift_output(const BranchBound& bb, const PreProcessing& processing, const DataReader& reader);

    // 按医生与需求项输出匹配明细，列顺序及 STR 判定与 solver 一致。
    void schedule_match_output(const BranchBound& bb, const PreProcessing& processing, const DataReader& reader);

    // 输出算法性能的统计情况
    static void algorithm_performance(BranchBound& bb);
    void save_algorithm_performance_csv(const BranchBound& bb, const DataReader& reader);
};


#endif //SAVEOUTPUT_H
