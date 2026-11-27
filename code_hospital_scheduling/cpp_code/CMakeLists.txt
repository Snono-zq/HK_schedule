cmake_minimum_required(VERSION 3.10)
project(solver)

set(CMAKE_CXX_STANDARD 20)

add_executable(solver
        src/Solver_main.cpp
        src/DataReader.cpp
        src/PreProcessing.cpp
        src/BranchBound.cpp
        src/SaveOutput.cpp
)
