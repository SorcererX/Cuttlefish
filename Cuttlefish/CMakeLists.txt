project(Cuttlefish)

# Shows the images of a SepiaStream with Dear ImGui; the frames are converted in this process. Also the settings of
# the cameras SensorInterface opens (any interface that answers camera_msgs.proto: ASI, ARAVIS), over SepiaComm.
find_package(OpenCV REQUIRED COMPONENTS core imgproc video)
find_package(glfw3 3.3 REQUIRED)
find_package(OpenGL REQUIRED)
find_package(Threads REQUIRED)
find_package(Protobuf REQUIRED)
find_package(yaml-cpp REQUIRED)
find_package(PkgConfig REQUIRED)
pkg_check_modules(IMGUI REQUIRED imgui)
# Debian's libimgui-dev has the backends as sources only.
set(IMGUI_BACKENDS_DIR /usr/share/doc/libimgui-dev/examples/backends CACHE PATH "Folder with imgui_impl_glfw.cpp and imgui_impl_opengl3.cpp")
find_path(IMGUI_BACKENDS_INCLUDE_DIR imgui_impl_glfw.h HINTS ${IMGUI_INCLUDE_DIRS} PATH_SUFFIXES backends REQUIRED)
set(SEPIA_PREFIX /usr/local CACHE PATH "Install prefix of SepiaStream, SepiaComm and SepiaCore")

# The camera protocol SensorInterface speaks, installed by SepiaCore.
set(CAMERA_MSGS_PROTO ${SEPIA_PREFIX}/share/sepia/camera_msgs.proto CACHE FILEPATH "SepiaCore's camera_msgs.proto")
if(NOT EXISTS ${CAMERA_MSGS_PROTO})
    message(FATAL_ERROR "Cuttlefish: no camera_msgs.proto at ${CAMERA_MSGS_PROTO}: install SepiaCore, or set CAMERA_MSGS_PROTO")
endif()
PROTOBUF_GENERATE_CPP(PROTO_SRCS PROTO_HDRS ${CAMERA_MSGS_PROTO})
add_executable(${PROJECT_NAME}
    src/main.cpp
    src/framesource.cpp
    src/cameracontrol.cpp
    src/cameraui.cpp
    src/capture.cpp
    src/stacker.cpp
    defs/framesource.h
    defs/cameracontrol.h
    defs/cameraui.h
    defs/capture.h
    defs/stacker.h
    ${PROTO_SRCS}
    ${PROTO_HDRS}
    ${IMGUI_BACKENDS_DIR}/imgui_impl_glfw.cpp
    ${IMGUI_BACKENDS_DIR}/imgui_impl_opengl3.cpp)
target_include_directories(${PROJECT_NAME} PRIVATE
    defs
    ${CMAKE_CURRENT_BINARY_DIR}
    ${SEPIA_PREFIX}/include
    ${PROTOBUF_INCLUDE_DIRS}
    ${IMGUI_INCLUDE_DIRS}
    ${IMGUI_BACKENDS_INCLUDE_DIR}
    ${OpenCV_INCLUDE_DIRS})
target_link_libraries(${PROJECT_NAME} PRIVATE
    -L${SEPIA_PREFIX}/lib -lSepiaStream -lSepiaComm -lzmq yaml-cpp
    ${PROTOBUF_LIBRARIES}
    ${IMGUI_LIBRARIES}
    ${OpenCV_LIBS}
    Demosaic
    Merge
    glfw
    OpenGL::GL
    Threads::Threads
    -lrt)

install(TARGETS ${PROJECT_NAME} RUNTIME DESTINATION bin)
# The menu entry and icon; the window's app ID (sepia-cuttlefish) makes the task bar and title bar use them. Not
# plain "cuttlefish": Breeze has an icon of that name (KDE's icon browser), which would win over ours.
configure_file(sepia-cuttlefish.desktop.in ${CMAKE_CURRENT_BINARY_DIR}/sepia-cuttlefish.desktop @ONLY)
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/sepia-cuttlefish.desktop DESTINATION share/applications)
install(FILES icons/sepia-cuttlefish.svg DESTINATION share/icons/hicolor/scalable/apps)
# 16-64 px get drawings made for each size (bolder parts, mosaic on the pixel grid), as SVGs in the fixed-size
# folders, which Plasma prefers to the scalable one near those sizes; see icons/make_logo.py.
foreach(size 16 22 24 32 48 64)
    install(FILES icons/sepia-cuttlefish-${size}.svg DESTINATION share/icons/hicolor/${size}x${size}/apps RENAME sepia-cuttlefish.svg)
endforeach()
