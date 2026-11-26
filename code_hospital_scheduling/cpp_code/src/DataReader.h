//
// Created by cf_lab on 2026/4/9.
//

#ifndef DATAREADER_H
#define DATAREADER_H

#include "tools.h"

class DataReader {
public:
    class DataSet {
    public:
        std::string parameter_path = "../config.txt";
        std::string csv_path = "../input/";
        std::map<std::string, std::string> file_name = {
            {"shift", ""},
            {"physician", ""},
            {"rules", ""},
            {"schedule", ""},
        };
        std::map<std::string, std::string> global_parameter_dict;
        cmap csv_files_dict;
        cmap rules_dict; // 按 rule_type 分类存储规则行
    };

    DataSet data_set;
    void main_data_reader(int argc, char* argv[]);
    void read_config_from_txt();
    void read_data_from_csv();
    void read_rules();
    // 仅在验证模式开启时读取 solver 行级排程明细。
    void read_schedule();
};

#endif
