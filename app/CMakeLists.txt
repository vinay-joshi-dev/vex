add_executable(chronovault_app WIN32
    main.cpp
)

set_target_properties(chronovault_app PROPERTIES OUTPUT_NAME chronovault-desktop)

target_link_libraries(chronovault_app
    PRIVATE
        chronovault::desktop
)

chronovault_apply_warnings(chronovault_app)

if(WIN32)
    get_target_property(_qt_qmake Qt6::qmake IMPORTED_LOCATION)
    if(_qt_qmake)
        get_filename_component(_qt_bin_dir "${_qt_qmake}" DIRECTORY)
        find_program(CHRONOVAULT_WINDEPLOYQT windeployqt HINTS "${_qt_bin_dir}" NO_DEFAULT_PATH)
        if(CHRONOVAULT_WINDEPLOYQT)
            add_custom_command(TARGET chronovault_app POST_BUILD
                COMMAND "${CHRONOVAULT_WINDEPLOYQT}" --no-translations --no-opengl-sw "$<TARGET_FILE:chronovault_app>"
                COMMENT "Deploying Qt 6 runtime libraries for chronovault-desktop"
            )
        endif()
    endif()
endif()
