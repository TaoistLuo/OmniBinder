# tests/CMakeLists.txt
#
# 测试可执行文件输出到 target/test
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/target/test)

# 公共测试头文件路径
include_directories(${CMAKE_CURRENT_SOURCE_DIR})

# ============================================================
# 单元测试（使用 GTest）
# ============================================================

add_executable(test_buffer test_buffer.cpp)
target_link_libraries(test_buffer PRIVATE omnibinder_static gtest gtest_main)
add_test(NAME test_buffer COMMAND test_buffer)

add_executable(test_buffer_view test_buffer_view.cpp)
target_link_libraries(test_buffer_view PRIVATE omnibinder_static gtest gtest_main)
add_test(NAME test_buffer_view COMMAND test_buffer_view)

add_executable(test_message test_message.cpp)
target_link_libraries(test_message PRIVATE omnibinder_static gtest gtest_main)
add_test(NAME test_message COMMAND test_message)

add_executable(test_frame_integrity test_frame_integrity.cpp)
target_include_directories(test_frame_integrity PRIVATE
    ${CMAKE_SOURCE_DIR}/src
    ${CMAKE_SOURCE_DIR}/include
)
target_link_libraries(test_frame_integrity PRIVATE omnibinder_static gtest gtest_main)
add_test(NAME test_frame_integrity COMMAND test_frame_integrity)

add_executable(test_topic_runtime test_topic_runtime.cpp)
target_include_directories(test_topic_runtime PRIVATE
    ${CMAKE_SOURCE_DIR}/src
    ${CMAKE_SOURCE_DIR}/include
)
target_link_libraries(test_topic_runtime PRIVATE omnibinder_static gtest gtest_main)
add_test(NAME test_topic_runtime COMMAND test_topic_runtime)

add_executable(test_transport_crc test_transport_crc.cpp)
target_include_directories(test_transport_crc PRIVATE
    ${CMAKE_SOURCE_DIR}/src
    ${CMAKE_SOURCE_DIR}/include
)
target_link_libraries(test_transport_crc PRIVATE omnibinder_static gtest gtest_main)
add_dependencies(test_transport_crc service_manager)
add_test(NAME test_transport_crc COMMAND test_transport_crc WORKING_DIRECTORY ${CMAKE_BINARY_DIR})
set_tests_properties(test_transport_crc PROPERTIES TIMEOUT 60 RESOURCE_LOCK sm_port_lock)

add_executable(test_error_compatibility test_error_compatibility.cpp)
target_link_libraries(test_error_compatibility PRIVATE omnibinder_static gtest gtest_main)
add_test(NAME test_error_compatibility COMMAND test_error_compatibility)

add_executable(test_event_loop test_event_loop.cpp)
target_link_libraries(test_event_loop PRIVATE omnibinder_static gtest gtest_main)
add_test(NAME test_event_loop COMMAND test_event_loop)

add_executable(test_owner_thread_executor test_owner_thread_executor.cpp)
target_include_directories(test_owner_thread_executor PRIVATE
    ${CMAKE_SOURCE_DIR}/src
    ${CMAKE_SOURCE_DIR}/include
)
target_link_libraries(test_owner_thread_executor PRIVATE omnibinder_static gtest gtest_main)
if(CMAKE_USE_PTHREADS_INIT)
    target_link_libraries(test_owner_thread_executor PRIVATE Threads::Threads)
endif()
add_test(NAME test_owner_thread_executor COMMAND test_owner_thread_executor)

add_executable(test_transport test_transport.cpp)
target_link_libraries(test_transport PRIVATE omnibinder_static gtest gtest_main)
add_test(NAME test_transport COMMAND test_transport)

add_executable(test_service_registry
    test_service_registry.cpp
    ${CMAKE_SOURCE_DIR}/service_manager/service_registry.cpp
)
target_include_directories(test_service_registry PRIVATE ${CMAKE_SOURCE_DIR}/service_manager)
target_link_libraries(test_service_registry PRIVATE omnibinder_static gtest gtest_main)
add_test(NAME test_service_registry COMMAND test_service_registry)

add_executable(test_service_watch_notifier
    test_service_watch_notifier.cpp
    ${CMAKE_SOURCE_DIR}/service_manager/service_watch_notifier.cpp
)
target_include_directories(test_service_watch_notifier PRIVATE ${CMAKE_SOURCE_DIR}/service_manager)
target_link_libraries(test_service_watch_notifier PRIVATE omnibinder_static gtest gtest_main)
add_test(NAME test_service_watch_notifier COMMAND test_service_watch_notifier)

add_executable(test_topic_manager
    test_topic_manager.cpp
    ${CMAKE_SOURCE_DIR}/service_manager/topic_manager.cpp
)
target_include_directories(test_topic_manager PRIVATE ${CMAKE_SOURCE_DIR}/service_manager)
target_link_libraries(test_topic_manager PRIVATE omnibinder_static gtest gtest_main)
add_test(NAME test_topic_manager COMMAND test_topic_manager)

add_executable(test_shm_transport test_shm_transport.cpp)
target_link_libraries(test_shm_transport PRIVATE omnibinder_static gtest gtest_main)
add_test(NAME test_shm_transport COMMAND test_shm_transport)
set_tests_properties(test_shm_transport PROPERTIES TIMEOUT 30)

# test_idl_compiler / test_omni_cli_type_codec 依赖 POSIX 文件系统与 shell 语义，
# 移入下方 if(NOT WIN32) 统一构建（见「依赖 POSIX 的测试」段）。

add_executable(test_omni_cli_info_formatter
    test_omni_cli_info_formatter.cpp
    ${CMAKE_SOURCE_DIR}/tools/omni_cli/info_formatter.cpp
)
target_include_directories(test_omni_cli_info_formatter PRIVATE
    ${CMAKE_SOURCE_DIR}/tools/omni_cli
)
target_link_libraries(test_omni_cli_info_formatter PRIVATE gtest gtest_main)
add_test(NAME test_omni_cli_info_formatter COMMAND test_omni_cli_info_formatter)

# ============================================================
# 集成测试 — pthread 已替换为 std::thread，Windows 可编译
# ============================================================

# test_stats 的覆盖（成功/失败计数、reset）已并入 test_runtime_stats，不再单独构建。

add_executable(test_runtime_lifecycle test_runtime_lifecycle.cpp)
target_link_libraries(test_runtime_lifecycle PRIVATE omnibinder_static gtest gtest_main)
add_dependencies(test_runtime_lifecycle service_manager)
add_test(NAME test_runtime_lifecycle COMMAND test_runtime_lifecycle WORKING_DIRECTORY ${CMAKE_BINARY_DIR})
set_tests_properties(test_runtime_lifecycle PROPERTIES TIMEOUT 120)

add_executable(test_c_api test_c_api.cpp)
target_link_libraries(test_c_api PRIVATE omnibinder_static gtest gtest_main)
add_dependencies(test_c_api service_manager)
add_test(NAME test_c_api COMMAND test_c_api WORKING_DIRECTORY ${CMAKE_BINARY_DIR})
set_tests_properties(test_c_api PROPERTIES TIMEOUT 120)

# test_integration 的独有覆盖（list/lookup/queryInterfaces/publishedTopics/多次调用）
# 已并入 test_full_integration，不再单独构建。

add_executable(test_threadsafe_client_and_reconnect test_threadsafe_client_and_reconnect.cpp)
target_link_libraries(test_threadsafe_client_and_reconnect PRIVATE omnibinder_static gtest gtest_main)
add_dependencies(test_threadsafe_client_and_reconnect service_manager)
add_test(NAME test_threadsafe_client_and_reconnect COMMAND test_threadsafe_client_and_reconnect WORKING_DIRECTORY ${CMAKE_BINARY_DIR})
set_tests_properties(test_threadsafe_client_and_reconnect PROPERTIES TIMEOUT 120)

add_executable(test_runtime_stats test_runtime_stats.cpp)
target_link_libraries(test_runtime_stats PRIVATE omnibinder_static gtest gtest_main)
add_dependencies(test_runtime_stats service_manager)
add_test(NAME test_runtime_stats COMMAND test_runtime_stats WORKING_DIRECTORY ${CMAKE_BINARY_DIR})
set_tests_properties(test_runtime_stats PROPERTIES TIMEOUT 120)

add_executable(test_error_logging test_error_logging.cpp)
target_link_libraries(test_error_logging PRIVATE omnibinder_static gtest gtest_main)
add_dependencies(test_error_logging service_manager)
add_test(NAME test_error_logging COMMAND test_error_logging WORKING_DIRECTORY ${CMAKE_BINARY_DIR})
set_tests_properties(test_error_logging PROPERTIES TIMEOUT 120)

add_executable(test_thread_safety test_thread_safety.cpp)
target_link_libraries(test_thread_safety PRIVATE omnibinder_static gtest gtest_main)
add_dependencies(test_thread_safety service_manager)
add_test(NAME test_thread_safety COMMAND test_thread_safety WORKING_DIRECTORY ${CMAKE_BINARY_DIR})
set_tests_properties(test_thread_safety PROPERTIES TIMEOUT 600)

if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/test_sm_reconnect.cpp)
    add_executable(test_sm_reconnect test_sm_reconnect.cpp)
    target_link_libraries(test_sm_reconnect PRIVATE omnibinder_static gtest gtest_main)
    add_dependencies(test_sm_reconnect service_manager)
    add_test(NAME test_sm_reconnect COMMAND test_sm_reconnect WORKING_DIRECTORY ${CMAKE_BINARY_DIR})
    set_tests_properties(test_sm_reconnect PROPERTIES TIMEOUT 120)
endif()

add_executable(test_control_plane_and_fallback test_control_plane_and_fallback.cpp)
target_link_libraries(test_control_plane_and_fallback PRIVATE omnibinder_static gtest gtest_main)
add_dependencies(test_control_plane_and_fallback service_manager)
add_test(NAME test_control_plane_and_fallback COMMAND test_control_plane_and_fallback WORKING_DIRECTORY ${CMAKE_BINARY_DIR})
set_tests_properties(test_control_plane_and_fallback PROPERTIES TIMEOUT 600)

if(NOT WIN32)
    add_executable(test_diagnostics_watch test_diagnostics_watch.cpp)
    target_link_libraries(test_diagnostics_watch PRIVATE omnibinder_static gtest gtest_main)
    add_dependencies(test_diagnostics_watch service_manager)
    add_test(NAME test_diagnostics_watch COMMAND test_diagnostics_watch WORKING_DIRECTORY ${CMAKE_BINARY_DIR})
    set_tests_properties(test_diagnostics_watch PROPERTIES TIMEOUT 120)
endif()

add_executable(test_full_integration test_full_integration.cpp)
target_link_libraries(test_full_integration PRIVATE omnibinder_static gtest gtest_main)
add_dependencies(test_full_integration service_manager)
add_test(NAME test_full_integration COMMAND test_full_integration WORKING_DIRECTORY ${CMAKE_BINARY_DIR})
set_tests_properties(test_full_integration PROPERTIES TIMEOUT 90)

add_executable(test_heartbeat_reconnect test_heartbeat_reconnect.cpp)
target_link_libraries(test_heartbeat_reconnect PRIVATE omnibinder_static gtest gtest_main)
add_dependencies(test_heartbeat_reconnect service_manager)
add_test(NAME test_heartbeat_reconnect COMMAND test_heartbeat_reconnect WORKING_DIRECTORY ${CMAKE_BINARY_DIR})
set_tests_properties(test_heartbeat_reconnect PROPERTIES TIMEOUT 120)

# keyed topic（无独立 state）低层运行时集成测试
add_executable(test_keyed_topic test_keyed_topic.cpp)
target_link_libraries(test_keyed_topic PRIVATE omnibinder_static gtest gtest_main)
add_dependencies(test_keyed_topic service_manager)
add_test(NAME test_keyed_topic COMMAND test_keyed_topic WORKING_DIRECTORY ${CMAKE_BINARY_DIR})
set_tests_properties(test_keyed_topic PROPERTIES TIMEOUT 60 RESOURCE_LOCK sm_port_lock)

# keyed topic 多实例：同服务名不同 instance_id 的来源隔离（C++/C 生成 Proxy）
add_executable(test_keyed_topic_multi_instance test_keyed_topic_multi_instance.cpp)
target_link_libraries(test_keyed_topic_multi_instance PRIVATE omnibinder_static gtest gtest_main)
add_dependencies(test_keyed_topic_multi_instance service_manager)
omnic_generate(
    TARGET test_keyed_topic_multi_instance
    LANGUAGE all
    FILES ${CMAKE_CURRENT_SOURCE_DIR}/keyed_topic_multi_instance.bidl
    OUTPUT_DIR ${CMAKE_CURRENT_BINARY_DIR}/keyed_multi_generated
)
add_test(NAME test_keyed_topic_multi_instance COMMAND test_keyed_topic_multi_instance
         WORKING_DIRECTORY ${CMAKE_BINARY_DIR})
set_tests_properties(test_keyed_topic_multi_instance PROPERTIES TIMEOUT 60 RESOURCE_LOCK sm_port_lock)

add_executable(test_multi_file_package test_multi_file_package.cpp)
target_link_libraries(test_multi_file_package PRIVATE omnibinder_static gtest gtest_main)
add_dependencies(test_multi_file_package service_manager)
omnic_generate(
    TARGET test_multi_file_package
    LANGUAGE all
    FILES
        ${CMAKE_CURRENT_SOURCE_DIR}/multi_file_package/common_types.bidl
        ${CMAKE_CURRENT_SOURCE_DIR}/multi_file_package/sensor_service.bidl
        ${CMAKE_CURRENT_SOURCE_DIR}/multi_file_package/control_service.bidl
        ${CMAKE_CURRENT_SOURCE_DIR}/multi_file_package/demo_mf.bidl
    OUTPUT_DIR ${CMAKE_CURRENT_BINARY_DIR}/multi_file_generated
)
add_test(NAME test_multi_file_package COMMAND test_multi_file_package
         WORKING_DIRECTORY ${CMAKE_BINARY_DIR})
set_tests_properties(test_multi_file_package PROPERTIES TIMEOUT 60 RESOURCE_LOCK sm_port_lock)

# 固定共享服务 worker 线程池集成测试
add_executable(test_service_worker_pool test_service_worker_pool.cpp)
target_link_libraries(test_service_worker_pool PRIVATE omnibinder_static gtest gtest_main)
add_dependencies(test_service_worker_pool service_manager)
omnic_generate(
    TARGET test_service_worker_pool
    LANGUAGE cpp
    FILES
        ${CMAKE_CURRENT_SOURCE_DIR}/multi_file_package/common_types.bidl
        ${CMAKE_CURRENT_SOURCE_DIR}/multi_file_package/sensor_service.bidl
        ${CMAKE_CURRENT_SOURCE_DIR}/multi_file_package/control_service.bidl
        ${CMAKE_CURRENT_SOURCE_DIR}/multi_file_package/demo_mf.bidl
    OUTPUT_DIR ${CMAKE_CURRENT_BINARY_DIR}/worker_generated
)
add_test(NAME test_service_worker_pool COMMAND test_service_worker_pool
         WORKING_DIRECTORY ${CMAKE_BINARY_DIR})
set_tests_properties(test_service_worker_pool PROPERTIES TIMEOUT 60 RESOURCE_LOCK sm_port_lock)

# ============================================================
# 集成测试 — 依赖 POSIX fork() 的测试，仅 Linux 编译
# ============================================================
if(NOT WIN32)

# test_idl_compiler：用例依赖 POSIX 文件系统（mkdir/unlink/mkdtemp）与 shell 语义，
# Windows 无等价行为，故仅在非 Windows 构建（CMake 层守卫，见 AGENTS 原则 3/7）。
add_executable(test_idl_compiler
    test_idl_compiler.cpp
    ${CMAKE_SOURCE_DIR}/tools/omni_idlc/lexer.cpp
    ${CMAKE_SOURCE_DIR}/tools/omni_idlc/parser.cpp
    ${CMAKE_SOURCE_DIR}/tools/omni_idlc/semantic_validator.cpp
    ${CMAKE_SOURCE_DIR}/tools/omni_idlc/codegen_cpp.cpp
    ${CMAKE_SOURCE_DIR}/tools/omni_idlc/codegen_c_common.cpp
    ${CMAKE_SOURCE_DIR}/tools/omni_idlc/codegen_c_header.cpp
    ${CMAKE_SOURCE_DIR}/tools/omni_idlc/codegen_c_source.cpp
)
target_include_directories(test_idl_compiler PRIVATE
    ${CMAKE_SOURCE_DIR}/tools/omni_idlc
    ${CMAKE_SOURCE_DIR}/include
)
target_link_libraries(test_idl_compiler PRIVATE gtest gtest_main)
target_compile_definitions(test_idl_compiler PRIVATE
    OMNI_SOURCE_DIR="${CMAKE_SOURCE_DIR}"
    OMNI_TEST_CC="${CMAKE_C_COMPILER}"
    OMNI_TEST_CXX="${CMAKE_CXX_COMPILER}"
)
if(TARGET omni-idlc)
    target_compile_definitions(test_idl_compiler PRIVATE
        OMNI_IDLC_PATH="$<TARGET_FILE:omni-idlc>"
    )
    add_dependencies(test_idl_compiler omni-idlc)
endif()
add_test(NAME test_idl_compiler COMMAND test_idl_compiler)
if(TARGET omni-idlc)
    add_test(NAME test_omni_idlc_invalid_language
        COMMAND $<TARGET_FILE:omni-idlc> --lang=invalid ${CMAKE_SOURCE_DIR}/tests/perf_service.bidl)
    set_tests_properties(test_omni_idlc_invalid_language PROPERTIES WILL_FAIL TRUE)
endif()

# test_omni_cli_type_codec：依赖 POSIX 临时目录（mkdtemp），同样仅非 Windows 构建。
add_executable(test_omni_cli_type_codec
    test_omni_tool_type_codec.cpp
    ${CMAKE_SOURCE_DIR}/tools/omni_cli/simple_json.cpp
    ${CMAKE_SOURCE_DIR}/tools/omni_cli/type_resolver.cpp
    ${CMAKE_SOURCE_DIR}/tools/omni_cli/type_codec.cpp
    ${CMAKE_SOURCE_DIR}/tools/omni_idlc/lexer.cpp
    ${CMAKE_SOURCE_DIR}/tools/omni_idlc/parser.cpp
    ${CMAKE_SOURCE_DIR}/tools/omni_idlc/semantic_validator.cpp
)
target_include_directories(test_omni_cli_type_codec PRIVATE
    ${CMAKE_SOURCE_DIR}/tools/omni_cli
    ${CMAKE_SOURCE_DIR}/tools/omni_idlc
    ${CMAKE_SOURCE_DIR}/include
)
target_link_libraries(test_omni_cli_type_codec PRIVATE omnibinder_static)
if(MSVC)
    target_compile_options(test_omni_cli_type_codec PRIVATE /UNDEBUG)
else()
    target_compile_options(test_omni_cli_type_codec PRIVATE -UNDEBUG)
endif()
add_test(NAME test_omni_cli_type_codec COMMAND test_omni_cli_type_codec)

# pre-code 模板生成与调用命令拼接单元测试（纯内存，不依赖文件系统/平台 API）。
add_executable(test_omni_cli_pre_code
    test_omni_cli_pre_code.cpp
    ${CMAKE_SOURCE_DIR}/tools/omni_cli/pre_code.cpp
    ${CMAKE_SOURCE_DIR}/tools/omni_cli/simple_json.cpp
    ${CMAKE_SOURCE_DIR}/tools/omni_cli/type_resolver.cpp
    ${CMAKE_SOURCE_DIR}/tools/omni_idlc/lexer.cpp
    ${CMAKE_SOURCE_DIR}/tools/omni_idlc/parser.cpp
    ${CMAKE_SOURCE_DIR}/tools/omni_idlc/semantic_validator.cpp
)
target_include_directories(test_omni_cli_pre_code PRIVATE
    ${CMAKE_SOURCE_DIR}/tools/omni_cli
    ${CMAKE_SOURCE_DIR}/tools/omni_idlc
    ${CMAKE_SOURCE_DIR}/include
)
target_link_libraries(test_omni_cli_pre_code PRIVATE gtest gtest_main)
add_test(NAME test_omni_cli_pre_code COMMAND test_omni_cli_pre_code)

add_executable(test_idl_enum_union test_idl_enum_union.cpp)
target_link_libraries(test_idl_enum_union PRIVATE omnibinder_static gtest gtest_main)
omnic_generate(
    TARGET test_idl_enum_union
    LANGUAGE all
    FILES ${CMAKE_CURRENT_SOURCE_DIR}/enum_union.bidl
    OUTPUT_DIR ${CMAKE_CURRENT_BINARY_DIR}/enum_union_generated
)
add_test(NAME test_idl_enum_union COMMAND test_idl_enum_union WORKING_DIRECTORY ${CMAKE_BINARY_DIR})

add_executable(test_idl_mismatch test_idl_mismatch.cpp)
target_link_libraries(test_idl_mismatch PRIVATE omnibinder_static gtest gtest_main)
add_dependencies(test_idl_mismatch service_manager)
add_test(NAME test_idl_mismatch COMMAND test_idl_mismatch WORKING_DIRECTORY ${CMAKE_BINARY_DIR})
set_tests_properties(test_idl_mismatch PROPERTIES TIMEOUT 60)

add_executable(test_generated_runtime_integration
    test_generated_runtime_integration.cpp
    ${CMAKE_SOURCE_DIR}/tools/omni_idlc/lexer.cpp
    ${CMAKE_SOURCE_DIR}/tools/omni_idlc/parser.cpp
    ${CMAKE_SOURCE_DIR}/tools/omni_idlc/semantic_validator.cpp
    ${CMAKE_SOURCE_DIR}/tools/omni_idlc/codegen_cpp.cpp
    ${CMAKE_SOURCE_DIR}/tools/omni_idlc/codegen_c_common.cpp
    ${CMAKE_SOURCE_DIR}/tools/omni_idlc/codegen_c_header.cpp
    ${CMAKE_SOURCE_DIR}/tools/omni_idlc/codegen_c_source.cpp
)
target_include_directories(test_generated_runtime_integration PRIVATE
    ${CMAKE_SOURCE_DIR}/tools/omni_idlc
    ${CMAKE_SOURCE_DIR}/include
    ${CMAKE_SOURCE_DIR}/src
)
target_compile_definitions(test_generated_runtime_integration PRIVATE
    OMNI_SOURCE_DIR="${CMAKE_SOURCE_DIR}"
    OMNI_BUILD_DIR="${CMAKE_BINARY_DIR}"
    OMNI_VERSION_FULL="${PROJECT_VERSION}"
    OMNI_VERSION_MAJOR="${PROJECT_VERSION_MAJOR}"
    OMNI_VERSION_MINOR="${PROJECT_VERSION_MINOR}"
    OMNI_VERSION_PATCH="${PROJECT_VERSION_PATCH}"
)
target_link_libraries(test_generated_runtime_integration PRIVATE omnibinder_static gtest gtest_main)
add_dependencies(test_generated_runtime_integration service_manager)
add_test(NAME test_generated_runtime_integration COMMAND test_generated_runtime_integration WORKING_DIRECTORY ${CMAKE_BINARY_DIR})
set_tests_properties(test_generated_runtime_integration PROPERTIES
    TIMEOUT 300
    ENVIRONMENT "OMNI_TEST_CXX=${CMAKE_CXX_COMPILER};OMNI_TEST_CC=${CMAKE_C_COMPILER};OMNI_TEST_CXX_FLAGS=${CMAKE_CXX_FLAGS};OMNI_TEST_C_FLAGS=${CMAKE_C_FLAGS}")

endif()

# ============================================================
# 性能测试与稳定性测试
# ============================================================

if(TARGET omni-idlc OR OMNIBINDER_HOST_IDLC)
    add_executable(test_performance test_performance.cpp)
    target_link_libraries(test_performance PRIVATE omnibinder_static)
    target_include_directories(test_performance PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/perf_idl)
    add_dependencies(test_performance service_manager)

    add_executable(test_performance_server
        test_performance_server.cpp
        ${CMAKE_CURRENT_BINARY_DIR}/perf_idl/perf_service.bidl.cpp
    )
    target_link_libraries(test_performance_server PRIVATE omnibinder_static)
    target_include_directories(test_performance_server PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/perf_idl)
    add_dependencies(test_performance_server service_manager test_performance)

    omnic_generate(TARGET test_performance LANGUAGE cpp
        FILES ${CMAKE_CURRENT_SOURCE_DIR}/perf_service.bidl
        OUTPUT_DIR ${CMAKE_CURRENT_BINARY_DIR}/perf_idl)

    add_test(NAME test_performance COMMAND test_performance
        -o ${CMAKE_BINARY_DIR}/performance-report.md
        WORKING_DIRECTORY ${CMAKE_BINARY_DIR}
    )
    set_tests_properties(test_performance PROPERTIES TIMEOUT 120)

    add_executable(test_soak_runner test_soak_runner.cpp)
    target_link_libraries(test_soak_runner PRIVATE omnibinder_static)
    add_dependencies(test_soak_runner
        test_performance_server
        test_full_integration
        test_control_plane_and_fallback
        test_threadsafe_client_and_reconnect
    )
    add_test(NAME test_soak_runner COMMAND test_soak_runner 2 WORKING_DIRECTORY ${CMAKE_BINARY_DIR})
    set_tests_properties(test_soak_runner PROPERTIES TIMEOUT 900)
else()
    message(STATUS "Skipping performance/soak tests: no runnable host omni-idlc")
endif()

add_executable(test_transient_disconnect_recovery test_transient_disconnect_recovery.cpp)
target_link_libraries(test_transient_disconnect_recovery PRIVATE omnibinder_static)
add_dependencies(test_transient_disconnect_recovery service_manager)
add_test(NAME test_transient_disconnect_recovery COMMAND test_transient_disconnect_recovery WORKING_DIRECTORY ${CMAKE_BINARY_DIR})
set_tests_properties(test_transient_disconnect_recovery PROPERTIES TIMEOUT 180)

# 系统级场景测试（自带 main：同一二进制兼作子进程服务端，见文件内 --child-instance）
add_executable(test_system_scenarios test_system_scenarios.cpp)
target_link_libraries(test_system_scenarios PRIVATE omnibinder_static gtest)
add_dependencies(test_system_scenarios service_manager)
add_test(NAME test_system_scenarios COMMAND test_system_scenarios WORKING_DIRECTORY ${CMAKE_BINARY_DIR})
set_tests_properties(test_system_scenarios PROPERTIES TIMEOUT 300)
if(TARGET test_soak_runner)
    add_dependencies(test_soak_runner test_system_scenarios)
endif()

set_tests_properties(test_transient_disconnect_recovery PROPERTIES RESOURCE_LOCK sm_port_lock)
if(TARGET test_performance)
    set_tests_properties(test_performance test_soak_runner
        PROPERTIES RESOURCE_LOCK sm_port_lock)
endif()
if(NOT WIN32)
set_tests_properties(
    test_full_integration
    test_control_plane_and_fallback
    test_error_logging
    test_threadsafe_client_and_reconnect
    PROPERTIES RESOURCE_LOCK sm_port_lock
)
endif()

# ============================================================
# Python 测试
# ============================================================

find_package(Python3 COMPONENTS Interpreter)
if(Python3_Interpreter_FOUND)
    add_test(NAME test_longrun_tools
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/test_longrun_tools.py
        WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
    )
    set_tests_properties(test_longrun_tools PROPERTIES TIMEOUT 30)
endif()
