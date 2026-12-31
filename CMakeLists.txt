cmake_minimum_required( VERSION 3.16.3 )
project(Cuttlefish CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -march=native -O3 -fopenmp")

add_subdirectory(Demosaic)
add_subdirectory(Merge)
add_subdirectory(Cuttlefish)
