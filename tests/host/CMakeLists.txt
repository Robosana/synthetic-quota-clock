cmake_minimum_required(VERSION 3.16)
project(quota_core_host_tests C)

set(CORE_DIR "${CMAKE_CURRENT_LIST_DIR}/../../components/quota_core")
set(CJSON_DIR "${CMAKE_CURRENT_LIST_DIR}/../../managed_components/espressif__cjson/cJSON")

if(NOT EXISTS "${CJSON_DIR}/cJSON.c")
    message(FATAL_ERROR
        "Managed cJSON is missing. Run 'idf.py reconfigure' (or build) once to fetch "
        "managed_components before building host tests.")
endif()

add_executable(test_quota_core
    test_quota_core.c
    "${CORE_DIR}/quota_parse.c"
    "${CORE_DIR}/backoff.c"
    "${CJSON_DIR}/cJSON.c"
)
target_include_directories(test_quota_core PRIVATE
    "${CORE_DIR}/include"
    "${CJSON_DIR}"
)
target_compile_options(test_quota_core PRIVATE -Wall -Wextra -Werror)
target_link_libraries(test_quota_core PRIVATE m)

enable_testing()
add_test(NAME quota_core COMMAND test_quota_core)
