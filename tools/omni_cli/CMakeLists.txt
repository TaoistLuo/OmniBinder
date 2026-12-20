# tools/omni_cli/CMakeLists.txt

add_executable(omni-cli
    main.cpp
    info_formatter.cpp
    simple_json.cpp
    type_resolver.cpp
    type_codec.cpp
    pre_code.cpp
    watch_monitor.cpp
)

target_link_libraries(omni-cli PRIVATE
    omnibinder_static
    omni_idlc_parser
)

target_include_directories(omni-cli PRIVATE
    ${CMAKE_SOURCE_DIR}/include
    ${CMAKE_SOURCE_DIR}/tools/omni_idlc
)

install(TARGETS omni-cli
    RUNTIME DESTINATION ${OMNIBINDER_INSTALL_RUNTIME_BINDIR}
)
