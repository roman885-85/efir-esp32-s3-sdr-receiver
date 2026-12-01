cmake_minimum_required(VERSION 3.13)
project(espsdr_source)
file(GLOB SRC "src/*.cpp")
include(${SDRPP_MODULE_CMAKE})
target_include_directories(espsdr_source PRIVATE "src/")

target_link_options(espsdr_source PRIVATE -undefined dynamic_lookup)
