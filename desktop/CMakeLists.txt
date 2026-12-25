find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets Svg)

set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

add_library(chronovault_desktop STATIC
    include/chronovault/desktop/MainWindow.hpp
    include/chronovault/desktop/controllers/VaultController.hpp
    include/chronovault/desktop/models/VaultModels.hpp
    include/chronovault/desktop/widgets/EngineeringWidgets.hpp
    include/chronovault/desktop/pages/AllPages.hpp
    src/MainWindow.cpp
    src/controllers/VaultController.cpp
    src/models/VaultModels.cpp
    src/widgets/EngineeringWidgets.cpp
    src/pages/OverviewPage.cpp
    src/pages/SourcesPage.cpp
    src/pages/ExplorerPage.cpp
    src/pages/TimelinePage.cpp
    src/pages/InspectorPage.cpp
    src/pages/IntegrityPage.cpp
    src/pages/RestorePage.cpp
    src/pages/SettingsPage.cpp
    resources/resources.qrc
)

add_library(chronovault::desktop ALIAS chronovault_desktop)

target_include_directories(chronovault_desktop
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

target_link_libraries(chronovault_desktop
    PUBLIC
        chronovault::engine
        Qt6::Core
        Qt6::Gui
        Qt6::Widgets
        Qt6::Svg
)

chronovault_apply_warnings(chronovault_desktop)
