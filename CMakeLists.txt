# SPDX-FileCopyrightText: 2022-2024 Megan Conkle <megan.conkle@kdemail.net>
#
# SPDX-License-Identifier: GPL-3.0-or-later

cmake_minimum_required(VERSION 3.16)
if (POLICY CMP0063)
    cmake_policy(SET CMP0063 NEW)
endif()
if (POLICY CMP0115)
    cmake_policy(SET CMP0115 NEW)
endif()

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE "Release" CACHE STRING
            "Default build type: Release" FORCE)
endif()

if (NOT BUILD_TESTING)
    set (BUILD_TESTING OFF)
endif()

message("Generating makefile for ${CMAKE_BUILD_TYPE} build...")

# KF6 only
set(QT_MAJOR_VERSION 6)
set(QT_MIN_VERSION "6.5.0")
set(KF_MAJOR_VERSION 6)
set(KF_DEP_VERSION "6.0.0")
set(KF_MIN_VERSION "6.0.0")

# use C++20 like KF6 itself
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_CXX_STANDARD_REQUIRED TRUE)

# Fork app version (About dialog). .version/version line 1 is the single source of truth.
# Kept under .version/ (not a repo-root Version file) so Windows MSVC does not shadow C++20 <version>
# when PROJECT_SOURCE_DIR is on the include path for 3rdparty/ headers.
set(_gw_version_file "${CMAKE_CURRENT_SOURCE_DIR}/.version/version")
if(NOT EXISTS "${_gw_version_file}")
    message(FATAL_ERROR ".version/version missing: ${_gw_version_file}")
endif()
file(READ "${_gw_version_file}" _gw_version_raw)
string(REPLACE "\r\n" "\n" _gw_version_raw "${_gw_version_raw}")
string(REPLACE "\n" ";" _gw_version_lines "${_gw_version_raw}")
list(GET _gw_version_lines 0 GHOSTWRITERPP_APP_VERSION)
string(STRIP "${GHOSTWRITERPP_APP_VERSION}" GHOSTWRITERPP_APP_VERSION)
if(GHOSTWRITERPP_APP_VERSION STREQUAL "")
    message(FATAL_ERROR ".version/version line 1 is empty: ${_gw_version_file}")

endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_gw_version_file}")

# KDE Application Version for project()/ECM (numeric only; packaging metadata)
set(RELEASE_SERVICE_VERSION_MAJOR "26")
set(RELEASE_SERVICE_VERSION_MINOR "07")
set(RELEASE_SERVICE_VERSION_MICRO "70")
set(RELEASE_SERVICE_VERSION "${RELEASE_SERVICE_VERSION_MAJOR}.${RELEASE_SERVICE_VERSION_MINOR}.${RELEASE_SERVICE_VERSION_MICRO}")

project(ghostwriter VERSION ${RELEASE_SERVICE_VERSION} LANGUAGES CXX)

find_package(ECM ${KF_MIN_VERSION} REQUIRED NO_MODULE)


# Append to the module path so modules can be overridden from the command line.
list(APPEND CMAKE_MODULE_PATH ${ECM_MODULE_PATH})

set(CMAKE_MODULE_PATH ${ECM_MODULE_PATH})
include(KDEInstallDirs)
include(KDECompilerSettings NO_POLICY_SCOPE)
remove_definitions(-DQT_NO_KEYWORDS)
remove_definitions(-DQT_NO_CAST_TO_ASCII)
remove_definitions(-DQT_NO_CAST_FROM_ASCII)
include(KDECMakeSettings)
include(ECMAddTests)
include(ECMPoQmTools)
include(KDEClangFormat)
include(KDEGitCommitHooks)
include(FeatureSummary)

if (IS_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/poqm")
    ecm_install_po_files_as_qm(poqm)
endif()

if(WIN32)
    option(GHOSTWRITER_BUILD_MAN_PAGES "Generate man pages (KDocTools; needs xmllint on PATH for every compile step)" OFF)
else()
    option(GHOSTWRITER_BUILD_MAN_PAGES "Generate man pages (KDocTools)" ON)
endif()

if(GHOSTWRITER_BUILD_MAN_PAGES)
    find_package(KF${KF_MAJOR_VERSION}DocTools ${KF_MIN_VERSION})
    set_package_properties(KF${KF_MAJOR_VERSION}DocTools PROPERTIES DESCRIPTION
        "Tools to generate documentation"
        TYPE OPTIONAL
    )
    find_program(KDOCTOOLS_XMLLINT_EXECUTABLE NAMES xmllint)
    if(KF${KF_MAJOR_VERSION}DocTools_FOUND AND NOT KDOCTOOLS_XMLLINT_EXECUTABLE)
        set(KF${KF_MAJOR_VERSION}DocTools_FOUND FALSE)
        message(STATUS "KF${KF_MAJOR_VERSION}DocTools: xmllint not found; skipping man/handbook generation")
    endif()
endif()

set(CMARK_TESTS OFF)
# With Clang (not MSVC) on Windows, cmark-gfm uses OUTPUT_NAME "cmark-gfm" for the
# static library while the DLL import library has the same name, so Ninja fails with
# "multiple rules generate ... cmark-gfm.lib". src/CMakeLists.txt links the static
# cmark targets whenever not MSVC; avoid building the shared libraries in that case.
if(WIN32 AND NOT MSVC)
    set(CMARK_SHARED OFF CACHE BOOL "" FORCE)
    set(CMARK_STATIC ON CACHE BOOL "" FORCE)
endif()
# Pure-C cmark targets must not inherit Qt AUTOGEN. KDECMakeSettings already
# set CMAKE_AUTOMOC/AUTORCC ON globally, so turn them off for this subdirectory
# only, then restore for the app.
set(CMAKE_AUTOMOC OFF)
set(CMAKE_AUTORCC OFF)
set(CMAKE_AUTOUIC OFF)
# KDECMakeSettings also turns CMAKE_MACOSX_BUNDLE on, which makes cmark-gfm's
# CLI install() fail on macOS (no BUNDLE DESTINATION). The app sets its own bundle.
set(CMAKE_MACOSX_BUNDLE OFF)
add_subdirectory(3rdparty/cmark-gfm EXCLUDE_FROM_ALL)
set(CMAKE_MACOSX_BUNDLE ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_AUTOUIC ON)
add_subdirectory(src)

if(KF${KF_MAJOR_VERSION}DocTools_FOUND)
    kdoctools_install(po)
    add_subdirectory(doc)
endif()

# App icons and platform files live under .res/ (icon/, windows/, mac/, linux/).
set(RES_FOLDER ${CMAKE_CURRENT_SOURCE_DIR}/.res)
set(ICONS_FOLDER ${RES_FOLDER}/icon)

if(WIN32)
    target_sources(ghostwriterpp PRIVATE ${RES_FOLDER}/windows/ghostwriterpp.rc)
elseif(APPLE)
    # macOS-style icon, generated from .res/icon/iconMac.png with iconutil.
    set(_gw_icns ${ICONS_FOLDER}/icon.icns)
    target_sources(ghostwriterpp PRIVATE ${_gw_icns})
    # The target lives in src/, so set the bundle location in that directory's scope.
    set_source_files_properties(${_gw_icns} TARGET_DIRECTORY ghostwriterpp
        PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
endif()

if(BUILD_TESTING)
   add_subdirectory(autotest)
endif()


# See https://cmake.org/cmake/help/v3.15/prop_tgt/MACOSX_BUNDLE_INFO_PLIST.html
if(APPLE)
    string(TIMESTAMP CURRENT_YEAR "%Y")

    set_property(
        TARGET ghostwriterpp
        PROPERTY MACOSX_BUNDLE_INFO_PLIST ${RES_FOLDER}/mac/MacOSBundleInfo.plist.in
    )

    # Substituted into MacOSBundleInfo.plist.in. Set as target properties: plain
    # MACOSX_BUNDLE_* variables only apply to targets created after them.
    set_target_properties(ghostwriterpp PROPERTIES
        MACOSX_BUNDLE_ICON_FILE "icon.icns"
        MACOSX_BUNDLE_GUI_IDENTIFIER "org.kde.ghostwriterpp"
        MACOSX_BUNDLE_BUNDLE_NAME "ghostwriter++"
        MACOSX_BUNDLE_INFO_STRING "ghostwriter++ - A Markdown Editor"
        MACOSX_BUNDLE_LONG_VERSION_STRING "ghostwriter++ ${GHOSTWRITERPP_APP_VERSION}"
        MACOSX_BUNDLE_SHORT_VERSION_STRING "${GHOSTWRITERPP_APP_VERSION}"
        MACOSX_BUNDLE_BUNDLE_VERSION "${GHOSTWRITERPP_APP_VERSION}"
        MACOSX_BUNDLE_COPYRIGHT "2014-${CURRENT_YEAR} the ghostwriter++ authors"
    )
endif()

install(TARGETS ghostwriterpp ${KDE_INSTALL_TARGETS_DEFAULT_ARGS})

# hicolor theme icons named "ghostwriter" (Icon= in the .desktop file). Installed by hand
# because ecm_install_icons requires KDE-style "<size>-apps-<name>" file names.
foreach(_gw_size 16 22 32 64 128 256)
    install(FILES ${ICONS_FOLDER}/icon${_gw_size}.png
        DESTINATION ${KDE_INSTALL_ICONDIR}/hicolor/${_gw_size}x${_gw_size}/apps
        RENAME ghostwriter.png)
endforeach()
install(FILES ${ICONS_FOLDER}/icon.svg
    DESTINATION ${KDE_INSTALL_ICONDIR}/hicolor/scalable/apps
    RENAME ghostwriter.svg)

install(
    PROGRAMS ${RES_FOLDER}/linux/org.kde.ghostwriterpp.desktop
    DESTINATION ${KDE_INSTALL_APPDIR}
)

install(
    FILES ${RES_FOLDER}/linux/org.kde.ghostwriterpp.metainfo.xml
    DESTINATION ${KDE_INSTALL_METAINFODIR}
)

feature_summary(WHAT ALL INCLUDE_QUIET_PACKAGES FATAL_ON_MISSING_REQUIRED_PACKAGES)

file(GLOB_RECURSE ALL_CLANG_FORMAT_SOURCE_FILES src/**/*.cpp src/**/*.h)
kde_clang_format(${ALL_CLANG_FORMAT_SOURCE_FILES})
# Pre-commit hook is a bash script; skip on Windows where hooks often have no bash in PATH
if (NOT WIN32)
    kde_configure_git_pre_commit_hook(CHECKS CLANG_FORMAT)
endif()
