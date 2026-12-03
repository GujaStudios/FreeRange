cmake_minimum_required(VERSION 3.24)
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/version.txt" FREERANGE_VERSION LIMIT_COUNT 1)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/version.txt")
project(FreeRangeExplorer VERSION ${FREERANGE_VERSION} LANGUAGES CXX)

find_package(Qt6 6.8 REQUIRED COMPONENTS Widgets Network Concurrent)
qt_standard_project_setup()
if(MSVC)
    add_compile_options(/utf-8)
endif()
if(WIN32)
    set(CMAKE_INSTALL_BINDIR ".")
endif()

add_library(freerange_client STATIC desktop/Connection.cpp desktop/Transfers.cpp)
target_compile_features(freerange_client PUBLIC cxx_std_20)
target_include_directories(freerange_client PUBLIC desktop)
target_link_libraries(freerange_client PUBLIC Qt6::Network)

qt_add_executable(FreeRangeExplorer WIN32 MACOSX_BUNDLE desktop/main.cpp)
qt_add_resources(FreeRangeExplorer branding PREFIX "/branding" FILES explorer.png)
if(WIN32)
    enable_language(RC)
    target_sources(FreeRangeExplorer PRIVATE desktop/WindowsFileDrag.cpp desktop/explorer.rc)
    target_link_libraries(FreeRangeExplorer PRIVATE ole32 uuid)
endif()
target_compile_definitions(FreeRangeExplorer PRIVATE FREERANGE_VERSION="${PROJECT_VERSION}")
target_link_libraries(FreeRangeExplorer PRIVATE freerange_client Qt6::Widgets Qt6::Concurrent)
set_target_properties(FreeRangeExplorer PROPERTIES
    MACOSX_BUNDLE_BUNDLE_NAME "FreeRange Explorer"
    MACOSX_BUNDLE_GUI_IDENTIFIER "studio.perl.freerange"
    MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}"
)
install(TARGETS FreeRangeExplorer BUNDLE DESTINATION . RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES version.txt DESTINATION .)

if(WIN32)
    # The launcher expects the exe and version.txt beside one another at the package root.
    get_target_property(qmake_executable Qt6::qmake IMPORTED_LOCATION)
    get_filename_component(qt_bin "${qmake_executable}" DIRECTORY)
    find_program(WINDEPLOYQT windeployqt HINTS "${qt_bin}" REQUIRED NO_DEFAULT_PATH)
    set(CMAKE_INSTALL_SYSTEM_RUNTIME_DESTINATION ".")
    include(InstallRequiredSystemLibraries)
    install(CODE "
        execute_process(COMMAND \"${WINDEPLOYQT}\" --no-translations --no-compiler-runtime
            --include-plugins qschannelbackend
            \"\${CMAKE_INSTALL_PREFIX}/$<TARGET_FILE_NAME:FreeRangeExplorer>\"
            COMMAND_ERROR_IS_FATAL ANY)
    ")
else()
    qt_generate_deploy_app_script(TARGET FreeRangeExplorer OUTPUT_SCRIPT deploy_script NO_UNSUPPORTED_PLATFORM_ERROR)
    install(SCRIPT "${deploy_script}")
endif()

option(FREERANGE_BUILD_SMOKE "Build the desktop-to-Android smoke test client" OFF)
if(FREERANGE_BUILD_SMOKE)
    add_executable(freerange_smoke tests/transfer_smoke.cpp)
    target_link_libraries(freerange_smoke PRIVATE freerange_client)
endif()
