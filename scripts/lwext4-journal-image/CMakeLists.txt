cmake_minimum_required(VERSION 3.10)
project(OSLwext4JournalImage C)

set(BLOCKDEV_TYPE windows)
set(INSTALL_LIB 1)
add_subdirectory(${CMAKE_CURRENT_LIST_DIR}/../../third_party/lwext4
                 ${CMAKE_CURRENT_BINARY_DIR}/lwext4)

add_executable(lwext4-journal-image main.c)
target_include_directories(lwext4-journal-image PRIVATE
    ${CMAKE_CURRENT_BINARY_DIR}/lwext4/examples/include
    ${CMAKE_CURRENT_BINARY_DIR}/lwext4/include
    ${CMAKE_CURRENT_LIST_DIR}/../../third_party/lwext4/include
    ${CMAKE_CURRENT_LIST_DIR}/../../third_party/lwext4/blockdev/linux)
target_link_libraries(lwext4-journal-image PRIVATE blockdev lwext4)
