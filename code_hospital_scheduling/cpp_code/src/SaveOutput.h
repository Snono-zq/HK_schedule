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
    void monthly_schedule_output(BranchBound& bb, PreProcessing& processing, DataReader& reader);

    // 输出算法性能的统计情况
    static void algorithm_performance(BranchBound& bb);
    void save_algorithm_performance_csv(const BranchBound& bb);
};


#endif //SAVEOUTPUT_H
