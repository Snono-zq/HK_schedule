cmake_minimum_required(VERSION 3.12)
project(solver)

set(CMAKE_CXX_STANDARD 20)


#add_executable(solver
#        Solver_main.cpp
#        DataReader.cpp
#        PreProcessing.cpp
#        BranchBound.cpp
#        SaveOutput.cpp
#)

# 1. 自动搜索 src 目录下所有的 .cpp 文件，存入变量 SOURCES
file(GLOB SOURCES CONFIGURE_DEPENDS "src/*.cpp")

# 2. 直接把变量传给 add_executable
add_executable(solver ${SOURCES})

target_include_directories(solver PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
