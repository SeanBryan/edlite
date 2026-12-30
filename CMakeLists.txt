# SPDX-License-Identifier: GPL-3.0-only

cmake_minimum_required(VERSION 3.16)
project(edlite VERSION 1.4.4 LANGUAGES CXX)

set(EDLITE_SOURCE_ARCHIVE "" CACHE FILEPATH "Matching source ZIP to include in the installed package")
if(EDLITE_SOURCE_ARCHIVE)
    get_filename_component(edlite_source_archive "${EDLITE_SOURCE_ARCHIVE}" ABSOLUTE
        BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
    if(NOT EXISTS "${edlite_source_archive}" OR IS_DIRECTORY "${edlite_source_archive}")
        message(FATAL_ERROR "EDLITE_SOURCE_ARCHIVE must point to an existing ZIP file.")
    endif()
endif()

include(GNUInstallDirs)
# Prefer the packaged targets unless the caller selected a particular wx-config.
if(NOT wxWidgets_CONFIG_EXECUTABLE)
    find_package(wxWidgets 3.2 CONFIG QUIET COMPONENTS core base stc aui)
endif()
if(NOT TARGET wx::stc OR NOT TARGET wx::aui)
    find_package(wxWidgets 3.2 MODULE REQUIRED COMPONENTS stc aui core base)
endif()
find_package(nlohmann_json 3.9 REQUIRED)
find_package(Threads REQUIRED)
find_package(ZLIB REQUIRED)
find_path(PCRE2_INCLUDE_DIR pcre2.h)
find_library(PCRE2_LIBRARY NAMES pcre2-8)
if(NOT PCRE2_INCLUDE_DIR OR NOT PCRE2_LIBRARY)
    message(FATAL_ERROR "Install the PCRE2 development package (8-bit library).")
endif()

set(edlite_icon_dir "${CMAKE_CURRENT_SOURCE_DIR}/packaging/icons")
set(edlite_icon_png "${edlite_icon_dir}/edlite-48.png")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${edlite_icon_png}")
file(READ "${edlite_icon_png}" edlite_icon_hex HEX)
string(REGEX REPLACE "(..)" "    0x\\1,\n" edlite_icon_bytes "${edlite_icon_hex}")
configure_file(packaging/AppIconData.h.in generated/AppIconData.h @ONLY)

add_executable(edlite WIN32 MACOSX_BUNDLE
    src/Main.cpp
    src/AppIcon.cpp
    src/FileEditor.cpp
    src/DocumentsUi.cpp
    src/ProjectUi.cpp
    src/SearchUi.cpp
    src/DefinitionUi.cpp
    src/DiffUi.cpp
    src/DiffView.cpp
    src/TextDiff.cpp
    src/Completion.cpp
    src/LanguageIntelligence.cpp
    src/intelligence/Python.cpp
    src/intelligence/Cpp.cpp
    src/intelligence/Rust.cpp
    src/intelligence/Go.cpp
    src/intelligence/JavaScript.cpp
    src/intelligence/Vhdl.cpp
    src/intelligence/Matlab.cpp
    src/Settings.cpp
    src/Highlighting.cpp
    src/LanguageServer.cpp
    src/SpellCheck.cpp
    src/Minimap.cpp
    src/WorkspaceSymbols.cpp
    src/FileStorage.cpp
    src/SessionStore.cpp
    src/ProjectSearch.cpp
    src/EditorTools.cpp
    src/ProcessLaunch.cpp
    src/RegexSearch.cpp
    src/WindowChrome.cpp
    src/GitChanges.cpp
    src/GitGutter.cpp
)
target_include_directories(edlite PRIVATE src "${CMAKE_CURRENT_BINARY_DIR}/generated" ${PCRE2_INCLUDE_DIR})
target_compile_features(edlite PRIVATE cxx_std_17)
target_compile_definitions(edlite PRIVATE
    "EDLITE_VERSION=\"${PROJECT_VERSION}\""
    "EDLITE_JSON_VERSION=\"${nlohmann_json_VERSION}\""
)
if(TARGET wx::stc AND TARGET wx::aui)
    target_link_libraries(edlite PRIVATE wx::stc wx::aui wx::core wx::base)
elseif(TARGET wxWidgets::wxWidgets)
    target_link_libraries(edlite PRIVATE wxWidgets::wxWidgets)
else()
    include(${wxWidgets_USE_FILE})
    target_link_libraries(edlite PRIVATE ${wxWidgets_LIBRARIES})
endif()
target_link_libraries(edlite PRIVATE nlohmann_json::nlohmann_json Threads::Threads ZLIB::ZLIB ${PCRE2_LIBRARY})

option(EDLITE_BUILD_FUZZERS "Build libFuzzer targets" OFF)
if(EDLITE_BUILD_FUZZERS)
    if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        message(FATAL_ERROR "EDLITE_BUILD_FUZZERS requires Clang with libFuzzer support.")
    endif()

    add_executable(edlite-file-storage-fuzz
        tests/fuzz/FileStorageFuzz.cpp
        src/FileStorage.cpp
    )
    target_include_directories(edlite-file-storage-fuzz PRIVATE src)
    target_compile_features(edlite-file-storage-fuzz PRIVATE cxx_std_17)
    if(TARGET wx::base)
        target_link_libraries(edlite-file-storage-fuzz PRIVATE wx::base)
    elseif(TARGET wxWidgets::wxWidgets)
        target_link_libraries(edlite-file-storage-fuzz PRIVATE wxWidgets::wxWidgets)
    else()
        target_link_libraries(edlite-file-storage-fuzz PRIVATE ${wxWidgets_LIBRARIES})
    endif()
    target_compile_options(edlite-file-storage-fuzz PRIVATE
        -fsanitize=fuzzer-no-link,address,undefined -fno-omit-frame-pointer)
    target_link_options(edlite-file-storage-fuzz PRIVATE
        -fsanitize=fuzzer,address,undefined)
endif()

set(edlite_license_files
    "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE"
    "${CMAKE_CURRENT_SOURCE_DIR}/NOTICE.md"
    "${edlite_icon_dir}/ICON-LICENSE.md"
)
if(WIN32)
    target_link_libraries(edlite PRIVATE advapi32 ole32)
    if(TARGET edlite-file-storage-fuzz)
        target_link_libraries(edlite-file-storage-fuzz PRIVATE advapi32 ole32)
    endif()
    enable_language(RC)
    configure_file(packaging/edlite.rc.in generated/edlite.rc @ONLY)
    set(edlite_windows_resource "${CMAKE_CURRENT_BINARY_DIR}/generated/edlite.rc")
    set_source_files_properties("${edlite_windows_resource}" PROPERTIES
        OBJECT_DEPENDS "${edlite_icon_dir}/edlite.ico;${CMAKE_CURRENT_SOURCE_DIR}/packaging/edlite.manifest")
    target_sources(edlite PRIVATE "${edlite_windows_resource}")
elseif(APPLE)
    set(edlite_bundle_resources "${edlite_icon_dir}/edlite.icns" ${edlite_license_files})
    set_source_files_properties(${edlite_bundle_resources} PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
    target_sources(edlite PRIVATE ${edlite_bundle_resources})
    set_target_properties(edlite PROPERTIES
        OUTPUT_NAME edlite
        MACOSX_BUNDLE_BUNDLE_NAME edlite
        MACOSX_BUNDLE_GUI_IDENTIFIER org.edlite.editor
        MACOSX_BUNDLE_ICON_FILE edlite.icns
        MACOSX_BUNDLE_COPYRIGHT "GNU General Public License version 3 only (GPL-3.0-only)"
        MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}"
        MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}"
    )
    target_link_options(edlite PRIVATE LINKER:-headerpad_max_install_names)
endif()
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    find_package(PkgConfig QUIET)
    if(PkgConfig_FOUND)
        pkg_check_modules(GTK3 QUIET IMPORTED_TARGET gtk+-3.0>=3.12)
        if(TARGET PkgConfig::GTK3)
            target_compile_definitions(edlite PRIVATE EDLITE_GTK3_TITLEBAR)
            target_link_libraries(edlite PRIVATE PkgConfig::GTK3)
        endif()
    endif()
    if(NOT TARGET PkgConfig::GTK3)
        message(STATUS "GTK title-bar buttons unavailable. Install pkg-config and the GTK 3 development package to enable them.")
    endif()
endif()
if(MSVC)
    target_compile_options(edlite PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:/W4;/utf-8>")
else()
    target_compile_options(edlite PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:-Wall;-Wextra;-Wpedantic>")
endif()
install(TARGETS edlite RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR} BUNDLE DESTINATION .)
set(edlite_doc_dir "${CMAKE_INSTALL_DATAROOTDIR}/doc/edlite")
if(NOT APPLE)
    install(FILES ${edlite_license_files} DESTINATION "${edlite_doc_dir}")
endif()
if(EDLITE_SOURCE_ARCHIVE)
    if(APPLE)
        set(edlite_archive_destination edlite.app/Contents/Resources)
    else()
        set(edlite_archive_destination "${edlite_doc_dir}")
    endif()
    install(FILES "${edlite_source_archive}" DESTINATION "${edlite_archive_destination}"
        RENAME edlite-source.zip)
endif()

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    install(FILES packaging/edlite.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
    install(FILES "${edlite_icon_png}"
        DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/48x48/apps RENAME edlite.png)
    install(FILES "${edlite_icon_dir}/edlite-256.png"
        DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/256x256/apps RENAME edlite.png)
    set(CPACK_GENERATOR DEB)
    set(CPACK_PACKAGE_NAME edlite)
    set(CPACK_PACKAGE_VERSION "${PROJECT_VERSION}")
    set(CPACK_PACKAGE_CONTACT "Sean Bryan")
    set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "Lightweight graphical source editor")
    set(CPACK_PACKAGING_INSTALL_PREFIX /usr)
    set(CPACK_DEBIAN_FILE_NAME DEB-DEFAULT)
    set(CPACK_DEBIAN_PACKAGE_SECTION editors)
    set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS ON)
    include(CPack)
endif()
