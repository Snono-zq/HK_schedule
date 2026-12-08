//
// Created by cf_lab on 2026/4/9.
//

#ifndef TOOLS_H
#define TOOLS_H


#include <fstream>
#include <algorithm>
#include <vector>
#include <sstream>
#include <set>
#include <string>
#include <iostream>
#include <map>
#include <filesystem>
#include <chrono>
#include <format>
#include <random>
#include <functional>


using duo_vec = std::vector<std::vector<std::string>>;
using tri_map_int = std::map<std::string, std::map<std::string, std::map<std::string, int>>>;
using map_str = std::map<std::string, std::string>;

using cmap = std::map<std::string, std::vector<std::map<std::string, std::string>>>;
using map_vec = std::map<std::string, std::vector<std::string>>;
using duo_map_vec = std::map<std::string, std::map<std::string, std::vector<std::string>>>;
using tri_map_vec = std::map<std::string, std::map<std::string, std::map<std::string, std::vector<std::string>>>>;
using map_duo_vec = std::map<std::vector<std::string>, std::vector<std::string>>;

#endif //TOOLS_H
