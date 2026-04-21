cmake_minimum_required(VERSION 3.28)
project(AdapterPriority LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_subdirectory(src/Helper)

# WinUI 3 target is intentionally represented as source scaffold only.
# Use Visual Studio WinUI tooling to generate final project glue and MSIX packaging targets.
