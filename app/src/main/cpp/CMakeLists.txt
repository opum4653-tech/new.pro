cmake_minimum_required(VERSION 3.22.1)
project(googlesys CXX)

# Shared JNI library for App (UI Observer & Shared MMAP Bridge)
add_library(nin_engine SHARED
    jni.cpp
)

target_compile_options(nin_engine PRIVATE
    -std=c++17
    -O3
    -fno-rtti
    -Wall
    -Wextra
    -ffunction-sections
    -fdata-sections
    -fvisibility=hidden
)

target_link_libraries(nin_engine PRIVATE
    log
)

target_link_options(nin_engine PRIVATE
    -Wl,--gc-sections
    -Wl,--strip-all
    -Wl,-z,relro
    -Wl,-z,now
    -Wl,-z,noexecstack
    -Wl,-z,max-page-size=16384
)

# Standalone Google Service (Packaged as libgoogleservice.so in APK)
add_executable(googleservice
    googlemain.cpp
    core.cpp
)

set_target_properties(googleservice PROPERTIES
    OUTPUT_NAME "googleservice"
    PREFIX "lib"
    SUFFIX ".so"
)

target_compile_options(googleservice PRIVATE
    -std=c++17
    -O3
    -fno-rtti
    -Wall
    -Wextra
    -ffunction-sections
    -fdata-sections
    -fvisibility=hidden
)

target_link_libraries(googleservice PRIVATE
    log
)

target_link_options(googleservice PRIVATE
    -Wl,--gc-sections
    -Wl,--strip-all
    -Wl,-z,relro
    -Wl,-z,now
    -Wl,-z,noexecstack
    -Wl,-z,max-page-size=16384
    -pie
)
