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
        std::string schedule_path = "../input/";
        std::map<std::string, std::string> file_name = {
            {"shift", ""},
            {"physician", ""},
            {"rules", ""},
            {"schedule", ""},
        };
        std::map<std::string, std::string> global_parameter_dict;
        cmap csv_files_dict;
    };

    DataSet data_set;
    void main_data_reader(int argc, char* argv[]);
    void read_config_from_txt();
    void read_data_from_csv();
};

#endif
