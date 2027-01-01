project(Cuttlefish)

# Shows the images of a SepiaStream with Dear ImGui; the frames are converted in this process. Also the settings of
# the cameras SensorInterface opens (any interface that answers camera_msgs.proto: ASI, ARAVIS), over SepiaComm.
find_package(glfw3 3.3 REQUIRED)
find_package(OpenGL REQUIRED)
find_package(Threads REQUIRED)
find_package(Protobuf REQUIRED)
# camera_msgs.proto is imported from its own folder: CMake's FindProtobuf does so by default, Conan's protobuf not.
set(PROTOBUF_GENERATE_CPP_APPEND_PATH TRUE)
find_package(cppzmq REQUIRED)
find_package(yaml-cpp REQUIRED)
find_package(flatbuffers CONFIG REQUIRED)

# Dear ImGui from Conan's CMake files, with its backends as sources in res/bindings; or Debian's libimgui-dev, which
# has them as sources only.
find_package(imgui CONFIG QUIET)
if(imgui_FOUND)
    set(IMGUI_BACKENDS_DIR ${imgui_PACKAGE_FOLDER_RELEASE}/res/bindings CACHE PATH "Folder with imgui_impl_glfw.cpp and imgui_impl_opengl3.cpp")
    set(IMGUI_BACKENDS_INCLUDE_DIR ${IMGUI_BACKENDS_DIR})
    # imgui_stdlib (InputText with std::string) is a source there too; Debian's library has it built in.
    set(IMGUI_STDLIB_SOURCES ${imgui_PACKAGE_FOLDER_RELEASE}/res/misc/cpp/imgui_stdlib.cpp)
    set(IMGUI_STDLIB_INCLUDE_DIR ${imgui_PACKAGE_FOLDER_RELEASE}/res/misc/cpp)
else()
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(IMGUI REQUIRED IMPORTED_TARGET imgui)
    add_library(imgui::imgui ALIAS PkgConfig::IMGUI)
    set(IMGUI_BACKENDS_DIR /usr/share/doc/libimgui-dev/examples/backends CACHE PATH "Folder with imgui_impl_glfw.cpp and imgui_impl_opengl3.cpp")
    find_path(IMGUI_BACKENDS_INCLUDE_DIR imgui_impl_glfw.h HINTS ${IMGUI_INCLUDE_DIRS} PATH_SUFFIXES backends REQUIRED)
endif()
set(SEPIA_PREFIX /usr/local CACHE PATH "Install prefix of SepiaStream, SepiaComm and SepiaCore")

# SepiaStream and SepiaComm are installed as static libraries without CMake files: Sepia::Stream and Sepia::Comm add
# their headers and the libraries they need.
add_library(Sepia::Stream INTERFACE IMPORTED)
target_include_directories(Sepia::Stream INTERFACE ${SEPIA_PREFIX}/include)
target_link_libraries(Sepia::Stream INTERFACE ${SEPIA_PREFIX}/lib/libSepiaStream.a Threads::Threads)
if(WIN32)
    target_link_libraries(Sepia::Stream INTERFACE ws2_32)
elseif(NOT APPLE)
    target_link_libraries(Sepia::Stream INTERFACE rt)
endif()
add_library(Sepia::Comm INTERFACE IMPORTED)
target_link_libraries(Sepia::Comm INTERFACE ${SEPIA_PREFIX}/lib/libSepiaComm.a cppzmq yaml-cpp::yaml-cpp protobuf::libprotobuf flatbuffers::flatbuffers Sepia::Stream)
if(MINGW)
    # ZeroMQ built with MinGW uses winpthread; as a link option, so the compiler adds it after ZeroMQ.
    target_link_options(Sepia::Comm INTERFACE -pthread)
endif()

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
    ${IMGUI_BACKENDS_DIR}/imgui_impl_opengl3.cpp
    ${IMGUI_STDLIB_SOURCES})
target_include_directories(${PROJECT_NAME} PRIVATE
    defs
    ${CMAKE_CURRENT_BINARY_DIR}
    ${IMGUI_BACKENDS_INCLUDE_DIR}
    ${IMGUI_STDLIB_INCLUDE_DIR})
if(MINGW)
    # localtime_r and gmtime_r: MinGW's time.h declares them only with this.
    target_compile_definitions(${PROJECT_NAME} PRIVATE _POSIX_THREAD_SAFE_FUNCTIONS=200112L)
endif()
target_link_libraries(${PROJECT_NAME} PRIVATE
    Sepia::Comm
    imgui::imgui
    ${OpenCV_LIBS}
    Demosaic
    Merge
    glfw
    OpenGL::GL)

install(TARGETS ${PROJECT_NAME} RUNTIME DESTINATION bin)
if(UNIX AND NOT APPLE)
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
endif()
