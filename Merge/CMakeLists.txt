project(Merge)

# Merging aligned frames straight from the camera's pixels (Bayer frames without debayering): drizzle, a Gaussian
# kernel merge with outlier rejection, and (with SEPIA_WRONSKI) Wronski et al.'s handheld super-resolution merge.
# A static library: see defs/merge.h.
#
# SEPIA_WRONSKI: Wronski's method is the subject of US patent 12,182,967 (Google LLC, to 2 December 2040) and related
# patents in other countries; turn this off for builds distributed where that matters.
option(SEPIA_WRONSKI "Build Wronski et al.'s merge (patented: US 12,182,967)" ON)
find_package(OpenCV REQUIRED COMPONENTS core imgproc)

add_library(${PROJECT_NAME} STATIC
    src/merge.cpp src/wronski.cpp src/mergeimpl.h
    defs/merge.h)
set_target_properties(${PROJECT_NAME} PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(${PROJECT_NAME} PUBLIC defs PRIVATE ${OpenCV_INCLUDE_DIRS})
target_link_libraries(${PROJECT_NAME} PUBLIC ${OpenCV_LIBS})
if(SEPIA_WRONSKI)
    target_compile_definitions(${PROJECT_NAME} PRIVATE SEPIA_WRONSKI)
endif()
