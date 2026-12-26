# SPDX-License-Identifier: GPL-3.0-only
cmake_minimum_required(VERSION 3.16)

if(NOT CMAKE_HOST_APPLE OR NOT IS_DIRECTORY "${EDLITE_APP}/Contents/MacOS")
    message(FATAL_ERROR "Pass an installed macOS app via EDLITE_APP.")
endif()

include(BundleUtilities)

# Prefer the formula used to build, even if a different wxWidgets is linked
# into Homebrew's unversioned lib directory.
set(library_dirs "${BREW_PREFIX}/opt/wxwidgets@3.2/lib" "${BREW_PREFIX}/lib")
set(notice_root "${EDLITE_APP}/Contents/Resources/Third-Party Notices")

# Identify the kegs for dependencies before rewriting the install names.
get_bundle_keys("${EDLITE_APP}" "" "${library_dirs}" dependency_keys)
set(kegs "${BREW_PREFIX}/opt/nlohmann-json")
foreach(key IN LISTS dependency_keys)
    if(${key}_COPYFLAG)
        get_filename_component(origin "${${key}_RESOLVED_ITEM}" REALPATH)
        file(RELATIVE_PATH relative "${BREW_CELLAR}" "${origin}")
        if(relative MATCHES "^([^./][^/]*/[^/]+)/")
            list(APPEND kegs "${BREW_CELLAR}/${CMAKE_MATCH_1}")
        endif()
    endif()
endforeach()
clear_bundle_keys(dependency_keys)

list(REMOVE_DUPLICATES kegs)
foreach(keg IN LISTS kegs)
    if(NOT IS_DIRECTORY "${keg}")
        continue()
    endif()
    get_filename_component(keg "${keg}" REALPATH)
    get_filename_component(formula_folder "${keg}" DIRECTORY)
    get_filename_component(formula "${formula_folder}" NAME)
    file(GLOB notices LIST_DIRECTORIES FALSE
        "${keg}/LICENSE*" "${keg}/LICENCE*" "${keg}/COPYING*" "${keg}/COPYRIGHT*" "${keg}/NOTICE*")
    foreach(notice IN LISTS notices)
        get_filename_component(name "${notice}" NAME)
        configure_file("${notice}" "${notice_root}/${formula}/${name}" COPYONLY)
    endforeach()
endforeach()

set(BU_CHMOD_BUNDLE_ITEMS ON)
# BundleUtilities copies linked dependencies, rewrites their Mach-O load
# paths and verifies the result before returning.
fixup_bundle("${EDLITE_APP}" "" "${library_dirs}")
