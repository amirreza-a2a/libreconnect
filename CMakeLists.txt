cmake_minimum_required(VERSION 3.22)



project(LibreConnect

    VERSION 0.8.3

    DESCRIPTION "Native Adobe Connect client, offline ZIP player, batch downloader, and video exporter"

    LANGUAGES CXX

)



set(CMAKE_CXX_STANDARD 20)

set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(CMAKE_CXX_EXTENSIONS OFF)

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)



option(LIBRECONNECT_ENABLE_WARNINGS "Enable compiler warnings (-Wall -Wextra / /W4 /utf-8)" ON)



find_package(Qt6 6.4 REQUIRED COMPONENTS

    Core

    Gui

    Network

    OpenGL

    Qml

    Quick

    QuickControls2

    WebEngineCore

    WebEngineQuick

)



# Optional native PDFium backend via Qt6::Pdf (included on Windows Qt & optional on Linux via qt6-pdf-dev).

# Falls back automatically to async pdftoppm (poppler-utils) when Qt6::Pdf is not installed.

find_package(Qt6 6.4 QUIET COMPONENTS Pdf)

# Optional native WebSocket backend for Adobe Connect HTML5 Live Mode (wss://&lt;host&gt;:1443).

find_package(Qt6 6.4 QUIET COMPONENTS WebSockets)



if(Qt6_VERSION VERSION_GREATER_EQUAL "6.5.0")

    qt_standard_project_setup(REQUIRES 6.5)

else()

    qt_standard_project_setup()

endif()



add_library(libreconnect_warnings INTERFACE)

if(LIBRECONNECT_ENABLE_WARNINGS)

    target_compile_options(libreconnect_warnings INTERFACE

        $<$<CXX_COMPILER_ID:MSVC>:/W4 /utf-8 /permissive->

        $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-Wall -Wextra>

    )

endif()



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

    set(LIBRECONNECT_ICO_PATH "${CMAKE_CURRENT_SOURCE_DIR}/resources/icons/libreconnect.ico")

    configure_file(

        "${CMAKE_CURRENT_SOURCE_DIR}/packaging/windows/libreconnect.rc.in"

        "${CMAKE_CURRENT_BINARY_DIR}/libreconnect.rc"

        @ONLY

    )

    list(APPEND LIBRECONNECT_PLATFORM_SOURCES "${CMAKE_CURRENT_BINARY_DIR}/libreconnect.rc")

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



qt_add_resources(libreconnect "audio_models"

    PREFIX "/models"

    BASE "resources/models"

    FILES

        resources/models/bd.rnnn

)



qt_add_qml_module(libreconnect

    URI LibreConnect

    VERSION 1.0

    RESOURCE_PREFIX /qt/qml

    SOURCES

        src/core/AppSettings.h

        src/core/AppSettings.cpp

        src/core/AudioFilterChain.h

        src/core/AudioFilterChain.cpp

        src/core/DeepFilterManager.h

        src/core/DeepFilterManager.cpp

        src/core/FormatUtils.h

        src/core/FormatUtils.cpp

        src/core/DeepLinkParser.h

        src/core/DeepLinkParser.cpp

        src/core/FfmpegLocator.h

        src/core/FfmpegLocator.cpp

        src/core/SingleInstanceGuard.h

        src/core/SingleInstanceGuard.cpp

        src/core/ProtocolRegistrar.h

        src/core/ProtocolRegistrar.cpp

        src/core/LibraryModel.h

        src/core/LibraryModel.cpp

        src/player/TimelineModels.h

        src/player/ChatModel.h

        src/player/ChatModel.cpp

        src/player/WhiteboardEngine.h

        src/player/WhiteboardEngine.cpp

        src/player/WhiteboardRenderer.h

        src/player/WhiteboardRenderer.cpp

        src/player/WhiteboardCanvas.h

        src/player/WhiteboardCanvas.cpp

        src/player/TimelineEngine.h

        src/player/TimelineEngine.cpp

        src/player/MpvItem.h

        src/player/MpvItem.cpp

        src/web/RecordingQueueModel.h

        src/web/RecordingQueueModel.cpp

        src/web/WebSessionManager.h

        src/web/WebSessionManager.cpp

        src/live/LiveFlvMuxer.h

        src/live/LiveFlvMuxer.cpp

        src/live/LiveFlvTagReader.h

        src/live/LiveFlvTagReader.cpp

        src/live/LiveFrameDemuxer.h

        src/live/LiveFrameDemuxer.cpp

        src/live/LiveMediaPublisher.h

        src/live/LiveMediaPublisher.cpp

        src/live/LiveRoomBootstrap.h

        src/live/LiveRoomBootstrap.cpp

        src/live/LiveRoomClient.h

        src/live/LiveRoomClient.cpp

        src/live/LiveSessionRecorder.h

        src/live/LiveSessionRecorder.cpp

        src/export/SrtSubtitleWriter.h

        src/export/SrtSubtitleWriter.cpp

        src/export/FfmpegPlanBuilder.h

        src/export/FfmpegPlanBuilder.cpp

        src/export/FfmpegProgressParser.h

        src/export/FfmpegProgressParser.cpp

        src/export/VideoExporter.h

        src/export/VideoExporter.cpp

    QML_FILES

        qml/Main.qml

        qml/AppButton.qml

        qml/AppHeader.qml

        qml/AppShortcuts.qml

        qml/TimelineSlider.qml

        qml/VolumeSlider.qml

        qml/SpinnerRing.qml

        qml/PlayerOsd.qml

        qml/PlayerOverlays.qml

        qml/LibraryDialogs.qml

        qml/LibraryPanel.qml

        qml/PlayerView.qml

        qml/ChatPanel.qml

        qml/WebProfileHost.qml

        qml/LiveClassView.qml

        qml/NativeLivePanel.qml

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

        ${CMAKE_CURRENT_SOURCE_DIR}/src/live

        ${CMAKE_CURRENT_SOURCE_DIR}/src/export

)



target_compile_definitions(libreconnect

    PRIVATE

        LIBRECONNECT_VERSION="${PROJECT_VERSION}"

)



target_link_libraries(libreconnect

    PRIVATE

        Qt6::Core

        Qt6::Gui

        Qt6::Network

        Qt6::OpenGL

        Qt6::Qml

        Qt6::Quick

        Qt6::QuickControls2

        Qt6::WebEngineCore

        Qt6::WebEngineQuick

        ${LIBRECONNECT_MPV_TARGET}

        libreconnect_warnings

)



if(Qt6Pdf_FOUND)

    message(STATUS "LibreConnect: Qt6::Pdf found — enabling native PDFium renderer")

    target_link_libraries(libreconnect PRIVATE Qt6::Pdf)

    target_compile_definitions(libreconnect PRIVATE LIBRECONNECT_HAS_QTPDF=1)

else()

    message(STATUS "LibreConnect: Qt6::Pdf not found — using async pdftoppm fallback renderer")

endif()



if(Qt6WebSockets_FOUND)

    message(STATUS "LibreConnect: Qt6::WebSockets found — enabling Native Live Mode (wss://:1443)")

    target_link_libraries(libreconnect PRIVATE Qt6::WebSockets)

    target_compile_definitions(libreconnect PRIVATE LIBRECONNECT_HAS_WEBSOCKETS=1)

else()

    message(STATUS "LibreConnect: Qt6::WebSockets not found — Native Live Mode will run in Web-only fallback")

endif()



if(WIN32)

    set_target_properties(libreconnect PROPERTIES

        WIN32_EXECUTABLE TRUE

    )

endif()



# --- Unit Tests ---

find_package(Qt6 6.4 QUIET COMPONENTS Test)

if(Qt6Test_FOUND)

    enable_testing()

    qt_add_executable(libreconnect_live_tests

        tests/LiveTests.cpp

        src/core/AppSettings.h

        src/core/AppSettings.cpp

        src/core/AudioFilterChain.cpp

        src/core/DeepFilterManager.h

        src/core/DeepFilterManager.cpp

        src/core/DeepLinkParser.cpp

        src/core/FfmpegLocator.cpp

        src/core/FormatUtils.cpp

        src/core/LibraryModel.cpp

        src/export/FfmpegPlanBuilder.cpp

        src/export/FfmpegProgressParser.cpp

        src/export/SrtSubtitleWriter.cpp

        src/web/RecordingQueueModel.cpp

        src/web/WebSessionManager.cpp

        src/live/LiveFlvMuxer.cpp

        src/live/LiveFlvTagReader.cpp

        src/live/LiveFrameDemuxer.cpp

        src/live/LiveMediaPublisher.cpp

        src/live/LiveRoomBootstrap.cpp

        src/live/LiveRoomClient.cpp

        src/live/LiveSessionRecorder.h

        src/live/LiveSessionRecorder.cpp

        src/player/ChatModel.cpp

        src/player/WhiteboardEngine.cpp

        src/player/WhiteboardRenderer.cpp

        src/player/TimelineEngine.cpp

    )

    target_include_directories(libreconnect_live_tests

        PRIVATE

            ${CMAKE_CURRENT_SOURCE_DIR}/src

            ${CMAKE_CURRENT_SOURCE_DIR}/src/core

            ${CMAKE_CURRENT_SOURCE_DIR}/src/export

            ${CMAKE_CURRENT_SOURCE_DIR}/src/player

            ${CMAKE_CURRENT_SOURCE_DIR}/src/web

            ${CMAKE_CURRENT_SOURCE_DIR}/src/live

    )

    target_link_libraries(libreconnect_live_tests

        PRIVATE

            Qt6::Core

            Qt6::Gui

            Qt6::Network

            Qt6::Qml

            Qt6::Quick

            Qt6::QuickControls2

            Qt6::WebEngineCore

            Qt6::WebEngineQuick

            Qt6::Test

            libreconnect_warnings

    )

    if(Qt6WebSockets_FOUND)

        target_link_libraries(libreconnect_live_tests PRIVATE Qt6::WebSockets)

        target_compile_definitions(libreconnect_live_tests PRIVATE LIBRECONNECT_HAS_WEBSOCKETS=1)

    endif()

    if(Qt6Pdf_FOUND)

        target_link_libraries(libreconnect_live_tests PRIVATE Qt6::Pdf)

        target_compile_definitions(libreconnect_live_tests PRIVATE LIBRECONNECT_HAS_QTPDF=1)

    endif()

    qt_add_resources(libreconnect_live_tests "test_audio_models"

        PREFIX "/models"

        BASE "resources/models"

        FILES

            resources/models/bd.rnnn

    )

    qt_add_resources(libreconnect_live_tests "test_batch_qml"

        PREFIX "/qt/qml/LibreConnect"

        BASE "."

        FILES

            qml/AppButton.qml

            qml/BatchDownloadDialog.qml

            qml/LibraryDialogs.qml

            qml/LibraryPanel.qml

    )

    add_test(NAME LiveTests COMMAND libreconnect_live_tests -o -,txt)

endif()



# --- Install & Linux Packaging (CPack DEB + RPM) ---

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

set(CPACK_DEBIAN_PACKAGE_MAINTAINER "LibreConnect Contributors <amirreza-a2a@users.noreply.github.com>")

set(CPACK_DEBIAN_PACKAGE_SECTION "video")

set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS ON)

set(CPACK_DEBIAN_PACKAGE_DEPENDS "ffmpeg, qml6-module-qtquick-controls, qml6-module-qtquick-layouts, qml6-module-qtquick-dialogs, qml6-module-qtquick-window, qml6-module-qtwebengine")

set(CPACK_DEBIAN_PACKAGE_RECOMMENDS "poppler-utils")

set(CPACK_DEBIAN_FILE_NAME DEB-DEFAULT)

# --- Fedora / openSUSE RPM Packaging (CPack RPM) ---

set(CPACK_RPM_PACKAGE_LICENSE "GPL-3.0-only")

set(CPACK_RPM_PACKAGE_GROUP "Applications/Multimedia")

set(CPACK_RPM_PACKAGE_URL "https://github.com/amirreza-a2a/libreconnect")

set(CPACK_RPM_PACKAGE_AUTOREQ ON)

set(CPACK_RPM_PACKAGE_REQUIRES "qt6-qtdeclarative, qt6-qtwebengine, qt6-qtwebsockets, mpv-libs")

set(CPACK_RPM_PACKAGE_SUGGESTS "ffmpeg-free, poppler-utils")

set(CPACK_RPM_FILE_NAME RPM-DEFAULT)

set(CPACK_RPM_EXCLUDE_FROM_AUTO_FILELIST_ADDITION

    /usr/share/applications

    /usr/share/metainfo

    /usr/share/icons

    /usr/share/icons/hicolor

    /usr/share/icons/hicolor/128x128

    /usr/share/icons/hicolor/128x128/apps

    /usr/share/icons/hicolor/256x256

    /usr/share/icons/hicolor/256x256/apps

    /usr/share/icons/hicolor/512x512

    /usr/share/icons/hicolor/512x512/apps

)

include(CPack)

