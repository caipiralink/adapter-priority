add_executable(AdapterPriority.Helper WIN32
  main.cpp
  NetPriorityService.cpp
  ../App/NetApiCore.cpp
)

target_include_directories(AdapterPriority.Helper PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}
  ${CMAKE_CURRENT_SOURCE_DIR}/..
)

target_compile_definitions(AdapterPriority.Helper PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
target_link_libraries(AdapterPriority.Helper PRIVATE iphlpapi ws2_32 advapi32)
