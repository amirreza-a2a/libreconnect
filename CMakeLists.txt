cmake_minimum_required(VERSION 3.22)

project(LibreConnect
    VERSION 0.5.1
    DESCRIPTION "Native Adobe Connect client, offline ZIP player, batch downloader, and video exporter"
    LANGUAGES CXX
)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

include(GNUInstallDirs)

find_package(Qt6 6.4 REQUIRED COMPONENTS
    Core
    Gui
    Network
    OpenGL
    Quick
    QuickControls2
    WebEngineCore
    WebEngineQuick
)

# Optional native PDFium backend via Qt6::Pdf (included on Windows Qt & optional on Linux via qt6-pdf-dev).
# Falls back automatically to async pdftoppm (poppler-utils) when Qt6::Pdf is not installed.
find_package(Qt6 6.4 QUIET COMPONENTS Pdf)

qt_standard_project_setup()

if(UNIX AND NOT APPLE)
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(MPV REQUIRED IMPORTED_TARGET mpv)
    set(LIBRECONNECT_MPV_TARGET PkgConfig::MPV)
else()
    # On Windows, pass -DMPV_ROOT=C:/path/to/libmpv-dev (or add it to CMAKE_PREFIX_PATH)
    set(MPV_ROOT "" CACHE PATH "Path to libmpv development SDK on Windows/macOS")
    find_path(MPV_INCLUDE_DIR mpv/client.h
        HINTS "${MPV_ROOT}" "${MPV_ROOT}/include"
        REQUIRED
    )
    find_library(MPV_LIBRARY
        NAMES mpv libmpv mpv-2 libmpv-2
        HINTS "${MPV_ROOT}" "${MPV_ROOT}/lib" "${MPV_ROOT}/x86_64"
        REQUIRED
    )
    add_library(mpv_imported UNKNOWN IMPORTED)
    set_target_properties(mpv_imported PROPERTIES
        IMPORTED_LOCATION "${MPV_LIBRARY}"
        INTERFACE_INCLUDE_DIRECTORIES "${MPV_INCLUDE_DIR}"
    )
    set(LIBRECONNECT_MPV_TARGET mpv_imported)
endif()

set(LIBRECONNECT_PLATFORM_SOURCES)
if(WIN32)
    list(APPEND LIBRECONNECT_PLATFORM_SOURCES packaging/windows/libreconnect.rc)
endif()

qt_add_executable(libreconnect
    src/main.cpp
    ${LIBRECONNECT_PLATFORM_SOURCES}
)

qt_add_resources(libreconnect "app_fonts"
    PREFIX "/fonts"
    BASE "resources/fonts"
    FILES
        resources/fonts/Vazirmatn-Regular.ttf
        resources/fonts/Vazirmatn-Medium.ttf
        resources/fonts/Vazirmatn-Bold.ttf
)

qt_add_resources(libreconnect "app_icons"
    PREFIX "/icons"
    BASE "resources/icons"
    FILES
        resources/icons/libreconnect.png
        resources/icons/libreconnect-128.png
)

qt_add_qml_module(libreconnect
    URI LibreConnect
    VERSION 1.0
    RESOURCE_PREFIX /qt/qml
    SOURCES
        src/core/AppSettings.h
        src/core/AppSettings.cpp
        src/core/LibraryModel.h
        src/core/LibraryModel.cpp
        src/player/TimelineModels.h
        src/player/ChatModel.h
        src/player/ChatModel.cpp
        src/player/WhiteboardEngine.h
        src/player/WhiteboardEngine.cpp
        src/player/WhiteboardCanvas.h
        src/player/WhiteboardRenderer.h
        src/player/WhiteboardRenderer.cpp
        src/player/WhiteboardCanvas.cpp
        src/player/TimelineEngine.h
        src/player/TimelineEngine.cpp
        src/player/MpvItem.h
        src/player/MpvItem.cpp
        src/web/RecordingQueueModel.h
        src/web/RecordingQueueModel.cpp
        src/web/WebSessionManager.h
        src/web/WebSessionManager.cpp
        src/export/VideoExporter.h
        src/export/VideoExporter.cpp
    QML_FILES
        qml/Main.qml
        qml/AppButton.qml
        qml/TimelineSlider.qml
        qml/PlayerOsd.qml
        qml/LibraryPanel.qml
        qml/PlayerView.qml
        qml/ChatPanel.qml
        qml/LiveClassView.qml
        qml/MissingPdfDialog.qml
        qml/DownloadBanner.qml
        qml/SettingsDialog.qml
        qml/BatchDownloadDialog.qml
        qml/ExportDialog.qml
)

target_include_directories(libreconnect
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src
        ${CMAKE_CURRENT_SOURCE_DIR}/src/core
        ${CMAKE_CURRENT_SOURCE_DIR}/src/player
        ${CMAKE_CURRENT_SOURCE_DIR}/src/web
        ${CMAKE_CURRENT_SOURCE_DIR}/src/export
)

target_link_libraries(libreconnect
    PRIVATE
        Qt6::Core
        Qt6::Gui
        Qt6::Network
        Qt6::OpenGL
        Qt6::Quick
        Qt6::QuickControls2
        Qt6::WebEngineCore
        Qt6::WebEngineQuick
        ${LIBRECONNECT_MPV_TARGET}
)

if(Qt6Pdf_FOUND)
    message(STATUS "LibreConnect: Qt6::Pdf found — enabling native PDFium renderer")
    target_link_libraries(libreconnect PRIVATE Qt6::Pdf)
    target_compile_definitions(libreconnect PRIVATE LIBRECONNECT_HAS_QTPDF=1)
else()
    message(STATUS "LibreConnect: Qt6::Pdf not found — using async pdftoppm fallback renderer")
endif()

if(WIN32)
    set_target_properties(libreconnect PROPERTIES
        WIN32_EXECUTABLE TRUE
    )
endif()

# --- Install & Linux Packaging (CPack DEB) ---
install(TARGETS libreconnect
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)

if(UNIX AND NOT APPLE)
    install(FILES packaging/linux/libreconnect.desktop
        DESTINATION ${CMAKE_INSTALL_DATAROOTDIR}/applications
    )
    install(FILES packaging/linux/io.github.amirreza_a2a.LibreConnect.metainfo.xml
        DESTINATION ${CMAKE_INSTALL_DATAROOTDIR}/metainfo
    )
    install(FILES resources/icons/libreconnect-128.png
        DESTINATION ${CMAKE_INSTALL_DATAROOTDIR}/icons/hicolor/128x128/apps
        RENAME libreconnect.png
    )
    install(FILES resources/icons/libreconnect-256.png
        DESTINATION ${CMAKE_INSTALL_DATAROOTDIR}/icons/hicolor/256x256/apps
        RENAME libreconnect.png
    )
    install(FILES resources/icons/libreconnect.png
        DESTINATION ${CMAKE_INSTALL_DATAROOTDIR}/icons/hicolor/512x512/apps
        RENAME libreconnect.png
    )
endif()

set(CPACK_PACKAGE_NAME "libreconnect")
set(CPACK_PACKAGE_VENDOR "LibreConnect")
set(CPACK_PACKAGE_VERSION ${PROJECT_VERSION})
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "Native Adobe Connect client, offline ZIP player, and video exporter")
set(CPACK_PACKAGE_HOMEPAGE_URL "https://github.com/amirreza-a2a/libreconnect")
set(CPACK_RESOURCE_FILE_LICENSE "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE")
set(CPACK_DEBIAN_PACKAGE_MAINTAINER "LibreConnect Contributors <https://github.com/amirreza-a2a/libreconnect>")
set(CPACK_DEBIAN_PACKAGE_SECTION "video")
set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS ON)
set(CPACK_DEBIAN_PACKAGE_DEPENDS "ffmpeg, poppler-utils, qml6-module-qtquick-controls, qml6-module-qtquick-layouts, qml6-module-qtquick-dialogs, qml6-module-qtquick-window, qml6-module-qtwebengine")
set(CPACK_DEBIAN_FILE_NAME DEB-DEFAULT)
include(CPack)
