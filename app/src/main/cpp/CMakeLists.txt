cmake_minimum_required(VERSION 3.22.1)

project("gabbakickparty")

add_library(
        native-lib
        SHARED
        native-lib.cpp
)

find_package(
        oboe
        REQUIRED
        CONFIG
)

find_library(
        log-lib
        log
)

target_link_libraries(
        native-lib
        oboe::oboe
        ${log-lib}
)
