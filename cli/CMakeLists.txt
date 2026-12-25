add_executable(chronovault_cli
    src/main.cpp
    src/CliApp.cpp
)

set_target_properties(chronovault_cli PROPERTIES OUTPUT_NAME chronovault)

target_include_directories(chronovault_cli
    PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

target_link_libraries(chronovault_cli
    PRIVATE
        chronovault::engine
)

chronovault_apply_warnings(chronovault_cli)
