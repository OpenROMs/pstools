cmake_minimum_required(VERSION 3.20)
project(pstools VERSION 1.0.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

find_package(Python3 COMPONENTS Interpreter REQUIRED)

set(GENERATED_DIR "${CMAKE_BINARY_DIR}/generated")
set(RESOURCES_HEADER "${GENERATED_DIR}/resources_psx.h")
add_custom_command(
  OUTPUT "${RESOURCES_HEADER}"
  COMMAND ${CMAKE_COMMAND} -E make_directory "${GENERATED_DIR}"
  COMMAND ${Python3_EXECUTABLE} "${CMAKE_SOURCE_DIR}/scripts/embed_resources.py"
          "${RESOURCES_HEADER}"
          "${CMAKE_SOURCE_DIR}/resources/psx/DATA.PSP"
          "${CMAKE_SOURCE_DIR}/resources/psx/startdat.png"
  DEPENDS "${CMAKE_SOURCE_DIR}/resources/psx/DATA.PSP"
          "${CMAKE_SOURCE_DIR}/resources/psx/startdat.png"
          "${CMAKE_SOURCE_DIR}/scripts/embed_resources.py"
  VERBATIM)
add_custom_target(pstools_resources DEPENDS "${RESOURCES_HEADER}")

add_library(pstools_core STATIC
  src/common.cpp
  src/crypto.cpp
  src/sfo.cpp
  src/iso9660.cpp
  src/ps3.cpp
  src/pkg.cpp
  src/pbp.cpp
  third_party/tiny-aes-c/aes.c
  third_party/miniz/miniz.c
  third_party/miniz/miniz_tdef.c
  third_party/miniz/miniz_tinfl.c
)
target_include_directories(pstools_core PUBLIC
  "${CMAKE_SOURCE_DIR}/include"
  "${CMAKE_SOURCE_DIR}/third_party/tiny-aes-c"
  "${CMAKE_SOURCE_DIR}/third_party/miniz"
  "${CMAKE_SOURCE_DIR}/third_party"
  "${CMAKE_SOURCE_DIR}/third_party/nlohmann"
  "${GENERATED_DIR}"
)
target_compile_definitions(pstools_core PRIVATE MINIZ_NO_STDIO MINIZ_NO_ARCHIVE_APIS)
if(MSVC)
  target_compile_options(pstools_core PRIVATE /W4)
else()
  target_compile_options(pstools_core PRIVATE -Wall -Wextra -Wpedantic)
endif()
add_dependencies(pstools_core pstools_resources)

add_executable(pstools src/main.cpp)
target_link_libraries(pstools PRIVATE pstools_core)
if(NOT MSVC)
  target_compile_options(pstools PRIVATE -Wall -Wextra -Wpedantic)
endif()

include(CTest)
if(BUILD_TESTING)
  add_executable(pstools_tests
    tests/test_main.cpp
    third_party/catch2/catch_amalgamated.cpp
  )
  target_include_directories(pstools_tests PRIVATE
    "${CMAKE_SOURCE_DIR}/third_party/catch2"
    "${CMAKE_SOURCE_DIR}/include"
    "${CMAKE_SOURCE_DIR}/third_party"
  "${CMAKE_SOURCE_DIR}/third_party/nlohmann"
  )
  target_link_libraries(pstools_tests PRIVATE pstools_core)
  if(NOT MSVC)
    target_compile_options(pstools_tests PRIVATE -Wall -Wextra -Wpedantic)
  endif()
  add_test(NAME pstools_tests COMMAND pstools_tests)
endif()

install(TARGETS pstools RUNTIME DESTINATION bin)
