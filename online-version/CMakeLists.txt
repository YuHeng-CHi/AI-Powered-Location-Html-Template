cmake_minimum_required(VERSION 3.21)

project(class-checkin-online VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

if(NOT CMAKE_PREFIX_PATH AND DEFINED ENV{CMAKE_PREFIX_PATH})
    set(CMAKE_PREFIX_PATH "$ENV{CMAKE_PREFIX_PATH}")
endif()
find_package(Qt6 6.5 REQUIRED COMPONENTS Core Network Sql)

# MSVC + Ninja 使用 /showIncludes 探测依赖；中文本地化时 Ninja 需要匹配的前缀，否则日志刷屏
if(MSVC)
    set(CMAKE_CL_SHOWINCLUDES_PREFIX "注意: 包含文件: ")
    # 源码统一 UTF-8（无 BOM）：必须显式告诉 MSVC，否则中文提示与 u8"" 字面量会按系统代码页解析成乱码
    add_compile_options(/utf-8)
endif()

file(GLOB_RECURSE OV_SERVER_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/server/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/server/*.h")

add_executable(attendance_server ${OV_SERVER_SOURCES})
target_include_directories(attendance_server PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/server")
target_link_libraries(attendance_server PRIVATE Qt6::Core Qt6::Network Qt6::Sql)
target_compile_definitions(attendance_server PRIVATE QT_DISABLE_DEPRECATED_BEFORE=0x060000)

set_target_properties(attendance_server PROPERTIES WIN32_EXECUTABLE OFF)
