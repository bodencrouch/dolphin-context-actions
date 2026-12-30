cmake_minimum_required(VERSION 3.20)
project(dolphin-context-actions VERSION 0.2.1 LANGUAGES CXX) # x-release-please-version

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
include(CTest)

add_subdirectory(helper)
