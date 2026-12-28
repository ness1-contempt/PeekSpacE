# SPDX-FileCopyrightText: 2026 ness1-contempt
# SPDX-License-Identifier: GPL-2.0-or-later

cmake_minimum_required(VERSION 3.22)
project(peekspace VERSION 1.0 LANGUAGES CXX)
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(ECM 6.0 REQUIRED NO_MODULE)
list(APPEND CMAKE_MODULE_PATH ${ECM_MODULE_PATH})
include(KDEInstallDirs)
include(KDECMakeSettings)

find_package(Qt6 REQUIRED COMPONENTS Widgets Quick Quick3D Pdf Multimedia)
find_package(KF6 REQUIRED COMPONENTS Archive CoreAddons I18n KIO Service SyntaxHighlighting)
find_package(DolphinVcs REQUIRED)
find_package(PkgConfig REQUIRED)
pkg_check_modules(PopplerQt6 REQUIRED IMPORTED_TARGET poppler-qt6)
pkg_check_modules(LibArchive REQUIRED IMPORTED_TARGET libarchive)

add_definitions(-DTRANSLATION_DOMAIN="peekspace")

kcoreaddons_add_plugin(peekspace
    SOURCES
        src/archiveextractor.cpp
        src/archivepreview.cpp
        src/archivereader.cpp
        src/comicbook.cpp
        src/fontpreview.cpp
        src/mediapreview.cpp
        src/meshloader.cpp
        src/meshpreview.cpp
        src/officeconverter.cpp
        src/pdftext.cpp
        src/peekspaceplugin.cpp
    INSTALL_NAMESPACE "dolphin/vcs"
)
qt_add_resources(peekspace peekspace_qml PREFIX /peekspace BASE src FILES src/Preview.qml src/Media.qml src/Mesh.qml)
target_link_libraries(peekspace
    Qt6::Widgets
    Qt6::Quick
    Qt6::Quick3D
    Qt6::Pdf
    Qt6::Multimedia
    PkgConfig::PopplerQt6
    PkgConfig::LibArchive
    KF6::Archive
    KF6::CoreAddons
    KF6::I18n
    KF6::I18nQml
    KF6::KIOCore
    KF6::KIOGui
    KF6::KIOWidgets
    KF6::Service
    KF6::SyntaxHighlighting
    DolphinVcs
    ${CMAKE_DL_LIBS}
)

ki18n_install(po)
