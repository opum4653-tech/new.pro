cmake_minimum_required(VERSION 3.22.1)
project(helper_services CXX)

set(CPP_INCLUDE_DIRS
    ${CMAKE_CURRENT_SOURCE_DIR}/engine
    ${CMAKE_CURRENT_SOURCE_DIR}/memory
    ${CMAKE_CURRENT_SOURCE_DIR}/aim
    ${CMAKE_CURRENT_SOURCE_DIR}/bridge
)

# Shared JNI library for App (produces libhelper_services.so)
add_library(helper_services SHARED
    bridge/jni.cpp
)

target_include_directories(helper_services PRIVATE ${CPP_INCLUDE_DIRS})

target_compile_options(helper_services PRIVATE
    -std=c++17
    -O3
    -fno-rtti
    -Wall
    -Wextra
    -ffunction-sections
    -fdata-sections
    -fvisibility=hidden
)

target_link_libraries(helper_services PRIVATE
    log
)

target_link_options(helper_services PRIVATE
    -Wl,--gc-sections
    -Wl,--strip-all
    -Wl,-z,relro
    -Wl,-z,now
    -Wl,-z,noexecstack
    -Wl,-z,max-page-size=16384
)

# Standalone Root Service (Packaged as libhelper.services.so in APK)
add_executable(helper_services_bin
    engine/googlemain.cpp
    engine/core.cpp
)

target_include_directories(helper_services_bin PRIVATE ${CPP_INCLUDE_DIRS})

set_target_properties(helper_services_bin PROPERTIES
    OUTPUT_NAME "helper.services"
    PREFIX "lib"
    SUFFIX ".so"
)

target_compile_options(helper_services_bin PRIVATE
    -std=c++17
    -O3
    -fno-rtti
    -Wall
    -Wextra
    -ffunction-sections
    -fdata-sections
    -fvisibility=hidden
)

target_link_libraries(helper_services_bin PRIVATE
    log
)

target_link_options(helper_services_bin PRIVATE
    -Wl,--gc-sections
    -Wl,--strip-all
    -Wl,-z,relro
    -Wl,-z,now
    -Wl,-z,noexecstack
    -Wl,-z,max-page-size=16384
    -pie
)
