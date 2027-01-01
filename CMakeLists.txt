cmake_minimum_required( VERSION 3.16.3 )
project(Cuttlefish CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
# -march=native only when building for this machine: a cross-build runs on another.
if(CMAKE_CROSSCOMPILING)
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -O3 -fopenmp")
else()
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -march=native -O3 -fopenmp")
endif()
if(MINGW)
    # Without MinGW's runtime DLLs to ship alongside.
    set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} -static")
endif()

# OpenCV's own CMake files give OpenCV_LIBS, Conan's the opencv::opencv target.
find_package(OpenCV REQUIRED COMPONENTS core imgproc video)
if(NOT OpenCV_LIBS)
    set(OpenCV_LIBS opencv::opencv)
endif()

add_subdirectory(Demosaic)
add_subdirectory(Merge)
add_subdirectory(Cuttlefish)
