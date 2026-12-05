cmake_minimum_required(VERSION 3.20)
project(kredis VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

add_compile_options(-Wall -Wextra)

add_library(kredis_core STATIC
  src/resp.cpp
  src/hashtable.cpp
  src/store.cpp
  src/commands.cpp
)
target_include_directories(kredis_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)

# The network server needs epoll (Linux) or poll() (POSIX); it is not built on
# plain Windows/MinGW, where only the portable core + tests are compiled.
if(UNIX)
  add_executable(kredis-server
    src/main.cpp
    src/server.cpp
  )
  target_link_libraries(kredis-server PRIVATE kredis_core)
endif()

enable_testing()
add_subdirectory(tests)
