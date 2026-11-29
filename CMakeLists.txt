cmake_minimum_required(VERSION 3.21)

# Keep in sync with installer/EccLogViewer.iss
project(EccLogViewer VERSION 1.1.0 DESCRIPTION "ECC Memory Error Log Viewer" LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(WIN32)
    find_package(Qt6 6.5 REQUIRED COMPONENTS Widgets)
else()
    find_package(Qt6 6.5 REQUIRED COMPONENTS Widgets Sql)   # Sql: rasdaemon's SQLite database
endif()
qt_standard_project_setup()

set(SOURCES
    src/main.cpp
    src/eccevent.h src/eccevent.cpp
    src/source.h
    src/eventmodel.h src/eventmodel.cpp
    src/chartwidget.h src/chartwidget.cpp
    src/mainwindow.h src/mainwindow.cpp
)

if(WIN32)
    configure_file(EccLogViewer.rc.in ${CMAKE_CURRENT_BINARY_DIR}/EccLogViewer.rc @ONLY)
    list(APPEND SOURCES src/source_windows.cpp ${CMAKE_CURRENT_BINARY_DIR}/EccLogViewer.rc)
else()
    list(APPEND SOURCES src/source_linux.cpp)
endif()

qt_add_executable(EccLogViewer ${SOURCES})
target_compile_definitions(EccLogViewer PRIVATE APP_VERSION="${PROJECT_VERSION}")
target_link_libraries(EccLogViewer PRIVATE Qt6::Widgets)
if(NOT WIN32)
    target_link_libraries(EccLogViewer PRIVATE Qt6::Sql)
endif()

if(MSVC)
    target_compile_options(EccLogViewer PRIVATE /W4 /permissive-)
else()
    target_compile_options(EccLogViewer PRIVATE -Wall -Wextra)
endif()

if(WIN32)
    set_target_properties(EccLogViewer PROPERTIES WIN32_EXECUTABLE ON)
    target_compile_definitions(EccLogViewer PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
    target_link_libraries(EccLogViewer PRIVATE wevtapi)
    install(TARGETS EccLogViewer RUNTIME DESTINATION .)
else()
    include(GNUInstallDirs)
    install(TARGETS EccLogViewer RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
    install(FILES packaging/linux/io.github.dvquilting.EccLogViewer.desktop
            DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
    install(FILES packaging/linux/io.github.dvquilting.EccLogViewer.svg
            DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps)
endif()
