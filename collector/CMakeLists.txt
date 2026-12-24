cmake_minimum_required(VERSION 3.25)
project(up366_collector VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

include(FetchContent)

FetchContent_Declare(
  nlohmann_json
  URL https://raw.githubusercontent.com/nlohmann/json/v3.11.3/single_include/nlohmann/json.hpp
  URL_HASH SHA256=9bea4c8066ef4a1c206b2be5a36302f8926f7fdc6087af5d20b417d0cf103ea6
  DOWNLOAD_NO_EXTRACT TRUE
)
FetchContent_MakeAvailable(nlohmann_json)

find_package(CURL REQUIRED)

add_library(up366_xml_parser STATIC src/xml_parser.cpp)
target_include_directories(up366_xml_parser PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}/src"
  "${nlohmann_json_SOURCE_DIR}"
)
target_compile_options(up366_xml_parser PRIVATE -Wall -Wextra -Werror)

add_executable(up366-collector src/main.cpp)
target_link_libraries(up366-collector PRIVATE up366_xml_parser CURL::libcurl)
target_compile_options(up366-collector PRIVATE -Wall -Wextra -Werror)

enable_testing()
add_executable(up366-collector-test tests/test_xml_parser.cpp)
target_link_libraries(up366-collector-test PRIVATE up366_xml_parser)
target_compile_options(up366-collector-test PRIVATE -Wall -Wextra -Werror)
add_test(NAME xml_parser_tests COMMAND up366-collector-test)
