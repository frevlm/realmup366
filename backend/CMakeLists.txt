cmake_minimum_required(VERSION 3.25)
project(up366_server VERSION 2.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

include(FetchContent)

# Database framework: frevlm/libpg (C++20 on libpq pipeline mode, writeback cache, migrate, tablegen)
set(LIBPG_TESTS OFF CACHE BOOL "" FORCE)
set(LIBPG_BENCH OFF CACHE BOOL "" FORCE)
FetchContent_Declare(
  libpg
  URL https://github.com/frevlm/libpg/archive/refs/tags/v0.4.0.tar.gz
)
FetchContent_MakeAvailable(libpg)

# Header-only HTTP & JSON dependencies
FetchContent_Declare(
  httplib
  URL https://raw.githubusercontent.com/yhirose/cpp-httplib/v0.18.3/httplib.h
  DOWNLOAD_NO_EXTRACT TRUE
)
FetchContent_Declare(
  nlohmann_json
  URL https://raw.githubusercontent.com/nlohmann/json/v3.11.3/single_include/nlohmann/json.hpp
  DOWNLOAD_NO_EXTRACT TRUE
)
FetchContent_MakeAvailable(httplib nlohmann_json)

find_package(Threads REQUIRED)
find_package(CURL REQUIRED)
find_package(OpenSSL REQUIRED COMPONENTS Crypto)
find_package(PkgConfig REQUIRED)
pkg_check_modules(SODIUM REQUIRED IMPORTED_TARGET libsodium)

add_executable(up366-server
  src/main.cpp
  src/accounts.cpp
  src/db.cpp
  src/formatter.cpp
  src/upstream.cpp
  src/xml_parser.cpp
)

# Generated headers from pg_tablegen live under src/generated (or CMAKE_BINARY_DIR/generated)
set(UP366_GENERATED_DIR "${CMAKE_CURRENT_SOURCE_DIR}/src/generated" CACHE PATH "Directory containing db_tables.hpp and db_queries.hpp")

target_include_directories(up366-server PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/src"
  "${UP366_GENERATED_DIR}"
  "${httplib_SOURCE_DIR}"
  "${nlohmann_json_SOURCE_DIR}"
)

target_link_libraries(up366-server PRIVATE
  pg
  pg_writeback
  Threads::Threads
  CURL::libcurl
  OpenSSL::Crypto
  PkgConfig::SODIUM
)

target_compile_options(up366-server PRIVATE -Wall -Wextra -O2)

# Embed immutable migrations as C++ raw string headers for pg::migrate (SHA-256 checked)
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/db/schema.sql" UP366_SCHEMA_SQL)
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/db/0002_system_stats.sql" UP366_MIGRATION_0002_SQL)
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/db/0003_sync_progress.sql" UP366_MIGRATION_0003_SQL)
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/db/0004_hardening.sql" UP366_MIGRATION_0004_SQL)
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/db/0005_assignment_cache.sql" UP366_MIGRATION_0005_SQL)
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/db/0006_accounts.sql" UP366_MIGRATION_0006_SQL)
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/db/0007_up366_login.sql" UP366_MIGRATION_0007_SQL)
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/db/0008_up366_bindings.sql" UP366_MIGRATION_0008_SQL)
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/db/0009_account_admin.sql" UP366_MIGRATION_0009_SQL)
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/db/0010_up366_users.sql" UP366_MIGRATION_0010_SQL)
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/db/0011_realtudy_accounts.sql" UP366_MIGRATION_0011_SQL)
configure_file(
  "${CMAKE_CURRENT_SOURCE_DIR}/src/schema_sql.hpp.in"
  "${CMAKE_CURRENT_BINARY_DIR}/generated/schema_sql.hpp"
  @ONLY
)
target_include_directories(up366-server PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")

enable_testing()
add_executable(up366-parser-test tests/test_xml_parser.cpp src/xml_parser.cpp src/formatter.cpp)
target_include_directories(up366-parser-test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src" "${nlohmann_json_SOURCE_DIR}")
target_compile_options(up366-parser-test PRIVATE -Wall -Wextra)
add_test(NAME xml_parser_tests COMMAND up366-parser-test)

add_executable(up366-request-test tests/test_web_request.cpp src/upstream.cpp src/xml_parser.cpp)
target_include_directories(up366-request-test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src" "${nlohmann_json_SOURCE_DIR}")
target_link_libraries(up366-request-test PRIVATE CURL::libcurl OpenSSL::Crypto Threads::Threads)
if(WIN32)
  target_link_libraries(up366-request-test PRIVATE ws2_32)
endif()
target_compile_options(up366-request-test PRIVATE -Wall -Wextra)
add_test(NAME web_request_tests COMMAND up366-request-test)
