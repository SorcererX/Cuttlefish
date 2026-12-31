project(Demosaic)

# Bayer demosaicking for the programs here: GBTF, RI and MLRI (residual interpolation, ported from the BSD-licensed
# reference code of IPOL article 358; its licence is in LICENSE-IPOL358.txt, which must go with binaries) and
# Malvar-He-Cutler and VNG (ported from dcraw, whose non-Foveon code is "free for all uses"; see src/vng.cpp). A
# static library: see defs/demosaic.h.
find_package(OpenCV REQUIRED COMPONENTS core imgproc)

add_library(${PROJECT_NAME} STATIC
    src/demosaic.cpp src/vng.cpp src/vngdcraw.h
    defs/demosaic.h)
set_target_properties(${PROJECT_NAME} PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(${PROJECT_NAME} PUBLIC defs PRIVATE ${OpenCV_INCLUDE_DIRS})
target_link_libraries(${PROJECT_NAME} PUBLIC ${OpenCV_LIBS})
