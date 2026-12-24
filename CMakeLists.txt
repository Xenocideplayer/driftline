cmake_minimum_required(VERSION 3.19)
project(Driftline VERSION 0.2.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

find_package(Qt6 6.4 REQUIRED COMPONENTS Widgets Test)

# Every file under src/ is part of the app and every file under tests/ is part of the tests,
# so adding a file needs no change here (cmake is re-run to pick it up).
file(GLOB_RECURSE CORE_SOURCES CONFIGURE_DEPENDS src/*.cpp src/*.h)
list(FILTER CORE_SOURCES EXCLUDE REGEX "/src/main\\.cpp$")
add_library(driftcore STATIC ${CORE_SOURCES})
target_include_directories(driftcore PUBLIC src)
target_link_libraries(driftcore PUBLIC Qt6::Widgets)
target_precompile_headers(driftcore PRIVATE <QtWidgets>)
if(WIN32)
    # Sound: playing (winmm) and reading MP3 (Media Foundation). Some editions of Windows lack the latter,
    # so its libraries are only loaded when a file needs them.
    target_link_libraries(driftcore PUBLIC winmm mfplat mfreadwrite mfuuid ole32)
    if(MSVC)
        target_link_libraries(driftcore PUBLIC delayimp)
        target_link_options(driftcore PUBLIC /DELAYLOAD:mfplat.dll /DELAYLOAD:mfreadwrite.dll /IGNORE:4199)
    endif()
endif()
if(MSVC)
    target_compile_options(driftcore PUBLIC /utf-8 /W3)
    # Windows "N" editions lack the video DLLs: load them only when a video is made, so the app still starts there.
    target_link_libraries(driftcore PUBLIC delayimp)
    target_link_options(driftcore PUBLIC /DELAYLOAD:mfplat.dll /DELAYLOAD:mfreadwrite.dll)
else()
    target_compile_options(driftcore PUBLIC -Wall -Wextra)
endif()

add_executable(driftline WIN32 src/main.cpp)
target_link_libraries(driftline PRIVATE driftcore)
target_compile_definitions(driftline PRIVATE DRIFTLINE_VERSION="${PROJECT_VERSION}")
if(WIN32)
    # Gives driftline.exe its icon and the version details Windows shows under Properties.
    configure_file(packaging/windows/driftline.rc.in driftline.rc @ONLY)
    target_sources(driftline PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/driftline.rc")
endif()

enable_testing()
file(GLOB TEST_SOURCES CONFIGURE_DEPENDS tests/*.cpp tests/*.h)
add_executable(driftline_tests ${TEST_SOURCES})
target_link_libraries(driftline_tests PRIVATE driftcore Qt6::Test)
target_precompile_headers(driftline_tests PRIVATE <QtWidgets> <QtTest>)
# Lets the tests check the files kept under packaging/.
target_compile_definitions(driftline_tests PRIVATE DRIFTLINE_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
add_test(NAME driftline_tests COMMAND driftline_tests)
if(UNIX AND NOT APPLE)
    set_tests_properties(driftline_tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endif()

# Linux: "cmake --install" puts the app, its menu entry, icons and the .drift file type in place,
# and "cpack" (see build.sh --package) wraps the same files in a .deb.
if(UNIX AND NOT APPLE)
    include(GNUInstallDirs)
    install(TARGETS driftline RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
    install(FILES packaging/linux/driftline.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
    install(FILES packaging/linux/driftline.xml DESTINATION ${CMAKE_INSTALL_DATADIR}/mime/packages)
    foreach(size 16 24 32 48 64 128 256)
        install(FILES packaging/icons/driftline-${size}.png RENAME driftline.png
                DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/${size}x${size}/apps)
    endforeach()

    set(CPACK_GENERATOR DEB)
    set(CPACK_PACKAGE_NAME driftline)
    set(CPACK_PACKAGE_CONTACT "Driftline <driftline@localhost>")
    set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "Beginner-friendly vector drawing and animation pad")
    set(CPACK_DEBIAN_FILE_NAME DEB-DEFAULT)
    set(CPACK_DEBIAN_PACKAGE_SECTION graphics)
    # The package asks for libraries at least as new as the ones it was built with, so it never installs
    # on a system too old to start it. Two releases can share a Qt version and still differ in the others.
    # Qt is named without the "t64" ending some releases add: those packages also answer to the plain names.
    set(qt "(>= ${Qt6_VERSION})")
    set(libc libc6)
    execute_process(COMMAND getconf GNU_LIBC_VERSION OUTPUT_VARIABLE glibc ERROR_QUIET)
    if(glibc MATCHES "^glibc ([0-9.]+)")
        set(libc "libc6 (>= ${CMAKE_MATCH_1})")
    endif()
    set(libcxx libstdc++6)
    if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND CMAKE_CXX_COMPILER_VERSION MATCHES "^([0-9]+)")
        set(libcxx "libstdc++6 (>= ${CMAKE_MATCH_1})")
    endif()
    set(CPACK_DEBIAN_PACKAGE_DEPENDS
        "${libc}, ${libcxx}, libqt6core6 ${qt}, libqt6gui6 ${qt}, libqt6widgets6 ${qt}, qt6-qpa-plugins")
    set(CPACK_DEBIAN_PACKAGE_RECOMMENDS "qt6-wayland")
    set(CPACK_STRIP_FILES ON)
    include(CPack)
endif()
