#include "DataReader.h"


void DataReader::main_data_reader(int argc, char* argv[]) {
    std::cout << "[Info] Start Model: DataReader" << std::endl;
    if (argc > 1) {
        data_set.parameter_path = argv[1];
    }
    else {
        data_set.parameter_path = "../config.txt";
    }
    read_config_from_txt();
    read_data_from_csv();
    std::cout << "[Info] Finish Model: DataReader\n" << std::endl;
}


void DataReader::read_config_from_txt() {
    auto parameter_path = data_set.parameter_path;
    std::ifstream ReadFile(parameter_path);
    if (!ReadFile.is_open()) {
        std::cout << "[Error] Failed to open file:" << parameter_path << std::endl;
    }
    else {
        std::cout << "[Info] Open file successfully:" << parameter_path << std::endl;
        std::string line;
        while (std::getline(ReadFile, line)) {
            if (line.find("//") == 0 || line.find("\"") == 0) {
                continue;
            }
            size_t equal_pos = line.find('=');
            if (equal_pos != std::string::npos) {
                std::string key = line.substr(0, equal_pos);
                std::string value = line.substr(equal_pos + 1);
                data_set.global_parameter_dict[key] = value;
                // 单独处理数据路径和文件名
                if (key == "csv_path") {
                    data_set.csv_path = value;
                }
                if (key == "schedule_path") {
                    data_set.schedule_path = value;
                }
                if (key == "example_size") {
                    data_set.file_name["shift"] = std::format("shift_N{}.csv", std::stoi(value));
                    data_set.file_name["physician"] = std::format("physician_N{}.csv", std::stoi(value));
                    data_set.file_name["rules"] = std::format("rules_N{}.csv", std::stoi(value));
                    data_set.file_name["schedule"] = std::format("N{}_schedule_match_rules_off.csv", std::stoi(value));
                }
            }
        }
        ReadFile.close();
    }
}


void DataReader::read_data_from_csv() {
    for (auto& [file_type,file_name]: data_set.file_name) {
        std::vector<std::map<std::string, std::string>> table;
        std::string file_location;
        if (file_type == "schedule") {
            file_location = data_set.schedule_path + file_name;
        }else {
            file_location = data_set.csv_path + file_name;
        }
        std::ifstream file(file_location);
        if (!file.is_open()) {
            std::cout << "[Error] Failed to open file: " << file_name << std::endl;
            continue;
        }
        std::cout << "[Info] open file successfully: " << file_name << std::endl;

        std::string line;
        std::vector<std::string> headers;

        if (std::getline(file, line)) {
            if (line.size() >= 3 && line[0] == '\xEF' && line[1] == '\xBB' && line[2] == '\xBF') {
                line = line.substr(3);
            }
            std::stringstream ss(line);
            std::string header;
            while (std::getline(ss, header, ',')) {
                headers.push_back(header);
            }
        }

        while (std::getline(file, line)) {
            std::map<std::string, std::string> row;
            std::stringstream ss(line);
            std::string cell;
            size_t i = 0;
            while (std::getline(ss, cell, ',') && i < headers.size()) {
                if (!cell.empty()) {
                    row[headers[i]] = cell;
                }
                else {
                    row[headers[i]] = "";
                }
                i++;
            }

            // 2. 防御性兜底：如果该行列数少于表头，补齐空字符串，应对最后的列为空导致少读
            while (i < headers.size()) {
                row[headers[i]] = "";
                i++;
            }

            table.push_back(row);
        }
        file.close();
        data_set.csv_files_dict[file_type] = table;
        std::cout << "[Info] load file completely: " << file_name << std::endl;
    }
}
