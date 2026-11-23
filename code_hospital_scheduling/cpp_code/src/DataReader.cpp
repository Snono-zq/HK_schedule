#include "DataReader.h"
#include <stdexcept>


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
    read_rules();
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
                if (key == "csv_name_job") {
                    data_set.file_name["shift"] = value;
                }
                if (key == "csv_name_res") {
                    data_set.file_name["physician"] = value;
                }
                if (key == "csv_name_rules") {
                    data_set.file_name["rules"] = value;
                }
            }
        }
        ReadFile.close();
    }
}

void DataReader::read_rules() {
    data_set.rules_dict.clear();
    const auto rules_file = data_set.file_name.find("rules");
    if (rules_file == data_set.file_name.end() || rules_file->second.empty()) {
        return;
    }
    const auto path = std::filesystem::path(data_set.csv_path) / rules_file->second;
    std::ifstream file(path);
    if (!file.is_open()) {
        throw std::runtime_error("Failed to open rules file: " + path.string());
    }

    // Rule values can contain quoted commas and escaped double quotes.
    auto parse_row = [](const std::string& line) {
        std::vector<std::string> cells;
        std::string cell;
        bool quoted = false;
        for (size_t i = 0; i < line.size(); ++i) {
            const char ch = line[i];
            if (ch == '"') {
                if (quoted && i + 1 < line.size() && line[i + 1] == '"') {
                    cell += '"';
                    ++i;
                }
                else {
                    quoted = !quoted;
                }
            }
            else if (ch == ',' && !quoted) {
                cells.push_back(cell);
                cell.clear();
            }
            else {
                cell += ch;
            }
        }
        if (quoted) {
            throw std::runtime_error("Unclosed quote in rules CSV row");
        }
        cells.push_back(cell);
        for (auto& value : cells) {
            const auto begin = value.find_first_not_of(" \t\r\n");
            const auto end = value.find_last_not_of(" \t\r\n");
            value = begin == std::string::npos ? "" : value.substr(begin, end - begin + 1);
        }
        return cells;
    };

    std::string line;
    if (!std::getline(file, line)) {
        throw std::runtime_error("Empty rules file: " + path.string());
    }
    if (line.starts_with("\xEF\xBB\xBF")) {
        line.erase(0, 3);
    }
    const auto headers = parse_row(line);
    for (const auto& required : {"rule_id", "rule_type", "target_shift",
                                 "target_tag_or_physician", "is_enforced"}) {
        if (std::find(headers.begin(), headers.end(), required) == headers.end()) {
            throw std::runtime_error(std::string("Missing rules column: ") + required);
        }
    }
    std::set<std::string> rule_ids;
    while (std::getline(file, line)) {
        if (line.find_first_not_of(" \t\r\n") == std::string::npos) {
            continue;
        }
        auto cells = parse_row(line);
        if (cells.size() > headers.size()) {
            throw std::runtime_error("Too many fields in rules CSV row");
        }
        cells.resize(headers.size());
        std::map<std::string, std::string> rule;
        for (size_t i = 0; i < headers.size(); ++i) {
            rule[headers[i]] = cells[i];
        }
        const auto id = rule.at("rule_id");
        if (id.empty() || !rule_ids.insert(id).second) {
            throw std::runtime_error("Empty or duplicate rule_id: " + id);
        }
        data_set.rules_dict[rule.at("rule_type")].push_back(rule);
    }
    std::cout << std::format("[Info] Loaded {} rules from {}", rule_ids.size(), path.string()) << std::endl;
}


void DataReader::read_data_from_csv() {
    for (auto& [file_type,file_name]: data_set.file_name) {
        if (file_type == "rules") {
            continue; // 由 read_rules 解析并写入 rules_dict
        }
        std::vector<std::map<std::string, std::string>> table;
        std::string file_location = data_set.csv_path + file_name;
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
