# OmniBinderIDL.cmake - omnic_generate() CMake 函数
#
# 用法:
#   omnic_generate(
#       TARGET <target_name>
#       LANGUAGE <cpp|c|all>
#       FILES <file1.bidl> [file2.bidl ...]
#       OUTPUT_DIR <output_directory>
#   )
# TARGET 可传入多个目标，IDL 只生成一次并复用到全部目标，避免重复 custom command。

if(DEFINED OMNIBINDER_IDL_CMAKE_INCLUDED)
    return()
endif()
set(OMNIBINDER_IDL_CMAKE_INCLUDED TRUE)

function(omnic_generate)
    cmake_parse_arguments(BIDL "" "LANGUAGE;OUTPUT_DIR" "TARGET;FILES" ${ARGN})

    if(NOT BIDL_TARGET)
        message(FATAL_ERROR "omnic_generate: TARGET is required")
    endif()
    if(NOT BIDL_LANGUAGE)
        set(BIDL_LANGUAGE "cpp")
    endif()
    if(NOT BIDL_OUTPUT_DIR)
        set(BIDL_OUTPUT_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated")
    endif()
    if(NOT BIDL_FILES)
        message(FATAL_ERROR "omnic_generate: FILES is required")
    endif()

    # 确保输出目录存在
    file(MAKE_DIRECTORY ${BIDL_OUTPUT_DIR})

    set(OMNIC_GENERATOR_TARGET "")
    set(OMNIC_GENERATOR_DEPENDS "")

    if(OMNIBINDER_HOST_IDLC)
        set(BINDERC_EXECUTABLE "${OMNIBINDER_HOST_IDLC}")
    elseif(CMAKE_CROSSCOMPILING OR OMNIBINDER_BUILD_CONTEXT STREQUAL "cross")
        find_program(BINDERC_EXECUTABLE NAMES omni-idlc)
        if(NOT BINDERC_EXECUTABLE)
            message(FATAL_ERROR
                "Cross-compiling requires a host omni-idlc. "
                "Set OMNIBINDER_HOST_IDLC to a runnable host executable path.")
        endif()
    elseif(TARGET omni-idlc)
        set(BINDERC_EXECUTABLE $<TARGET_FILE:omni-idlc>)
        set(OMNIC_GENERATOR_TARGET omni-idlc)
        set(OMNIC_GENERATOR_DEPENDS omni-idlc)
    else()
        find_program(BINDERC_EXECUTABLE NAMES omni-idlc)
        if(NOT BINDERC_EXECUTABLE)
            message(FATAL_ERROR "omni-idlc not found")
        endif()
    endif()

    # 同一 package 可拆成多个 .bidl 文件：按 package 分组，组内只调用一次 omni-idlc。
    # package 声明在配置期读取；源文件变化会触发 CMake 重新配置并刷新分组。
    set(_group_keys "")
    foreach(BIDL_FILE ${BIDL_FILES})
        get_filename_component(BIDL_ABS "${BIDL_FILE}" ABSOLUTE)
        get_filename_component(BIDL_NAME "${BIDL_ABS}" NAME)
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${BIDL_ABS}")
        set(_pkg "")
        if(EXISTS "${BIDL_ABS}")
            file(STRINGS "${BIDL_ABS}" _package_lines
                 REGEX "^[ \t]*package[ \t]+[A-Za-z_][A-Za-z0-9_]*[ \t]*;")
            if(_package_lines)
                list(GET _package_lines 0 _pkg_line)
                string(REGEX REPLACE
                    "^.*package[ \t]+([A-Za-z_][A-Za-z0-9_]*)[ \t]*;.*$"
                    "\\1" _pkg "${_pkg_line}")
            endif()
        endif()
        set(_key "${_pkg}")
        if(_key STREQUAL "")
            set(_key "__file__${BIDL_ABS}")
        endif()
        list(FIND _group_keys "${_key}" _gi)
        if(_gi EQUAL -1)
            list(LENGTH _group_keys _gi)
            list(APPEND _group_keys "${_key}")
            set(_group_package_${_gi} "${_pkg}")
            set(_group_files_${_gi} "${BIDL_ABS}")
            set(_group_display_${_gi} "${BIDL_NAME}")
        else()
            list(APPEND _group_files_${_gi} "${BIDL_ABS}")
        endif()
    endforeach()

    set(GENERATED_SOURCES "")
    set(GENERATED_HEADERS "")

    list(LENGTH _group_keys _group_count)
    if(_group_count GREATER 0)
        math(EXPR _last_group "${_group_count} - 1")
        foreach(_gi RANGE ${_last_group})
            set(_pkg "${_group_package_${_gi}}")
            set(_files "${_group_files_${_gi}}")
            list(LENGTH _files _file_count)
            if(_file_count GREATER 1 AND NOT _pkg STREQUAL "")
                set(_BIDL_OUTPUT_BASE "${_pkg}.bidl")
                set(_group_label "package ${_pkg} (${_file_count} files)")
            else()
                list(GET _files 0 _first)
                get_filename_component(_BIDL_OUTPUT_BASE "${_first}" NAME)
                set(_group_label "${_group_display_${_gi}}")
            endif()

            if(BIDL_LANGUAGE STREQUAL "cpp" OR BIDL_LANGUAGE STREQUAL "all")
                set(GEN_HEADER "${BIDL_OUTPUT_DIR}/${_BIDL_OUTPUT_BASE}.h")
                set(GEN_SOURCE "${BIDL_OUTPUT_DIR}/${_BIDL_OUTPUT_BASE}.cpp")
                set(DEP_FILE "${BIDL_OUTPUT_DIR}/${_BIDL_OUTPUT_BASE}.cpp.d")
                list(APPEND GENERATED_HEADERS ${GEN_HEADER})
                list(APPEND GENERATED_SOURCES ${GEN_SOURCE})

                add_custom_command(
                    OUTPUT ${GEN_HEADER} ${GEN_SOURCE}
                    COMMAND ${BINDERC_EXECUTABLE}
                        --lang=cpp
                        --output=${BIDL_OUTPUT_DIR}
                        --output-basename=${_BIDL_OUTPUT_BASE}
                        --no-import-generation
                        --dep-file=${DEP_FILE}
                        ${_files}
                    DEPENDS ${_files} ${OMNIC_GENERATOR_DEPENDS}
                    DEPFILE ${DEP_FILE}
                    COMMENT "Generating C++ code from ${_group_label}"
                    VERBATIM
                )
            endif()

            if(BIDL_LANGUAGE STREQUAL "c" OR BIDL_LANGUAGE STREQUAL "all")
                set(GEN_C_HEADER "${BIDL_OUTPUT_DIR}/${_BIDL_OUTPUT_BASE}_c.h")
                set(GEN_C_SOURCE "${BIDL_OUTPUT_DIR}/${_BIDL_OUTPUT_BASE}.c")
                set(DEP_C_FILE "${BIDL_OUTPUT_DIR}/${_BIDL_OUTPUT_BASE}.c.d")
                list(APPEND GENERATED_HEADERS ${GEN_C_HEADER})
                list(APPEND GENERATED_SOURCES ${GEN_C_SOURCE})

                add_custom_command(
                    OUTPUT ${GEN_C_HEADER} ${GEN_C_SOURCE}
                    COMMAND ${BINDERC_EXECUTABLE}
                        --lang=c
                        --output=${BIDL_OUTPUT_DIR}
                        --output-basename=${_BIDL_OUTPUT_BASE}
                        --no-import-generation
                        --dep-file=${DEP_C_FILE}
                        ${_files}
                    DEPENDS ${_files} ${OMNIC_GENERATOR_DEPENDS}
                    DEPFILE ${DEP_C_FILE}
                    COMMENT "Generating C code from ${_group_label}"
                    VERBATIM
                )
            endif()
        endforeach()
    endif()

    # 将生成的源文件复用到全部目标
    foreach(BIDL_TGT ${BIDL_TARGET})
        target_sources(${BIDL_TGT} PRIVATE ${GENERATED_SOURCES} ${GENERATED_HEADERS})
        target_include_directories(${BIDL_TGT} PRIVATE ${BIDL_OUTPUT_DIR})

        if(OMNIC_GENERATOR_TARGET)
            add_dependencies(${BIDL_TGT} ${OMNIC_GENERATOR_TARGET})
        endif()
    endforeach()
endfunction()
