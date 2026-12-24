cmake_minimum_required(VERSION 3.24)

project(MoRead VERSION 1.3.0 LANGUAGES CXX)

# Ninja compares the /showIncludes prefix byte for byte. Some Chinese MSVC
# installations report an extra space when CMake probes a nested include.
if(MSVC AND CMAKE_GENERATOR MATCHES "Ninja" AND CMAKE_CXX_CL_SHOWINCLUDES_PREFIX MATCHES "^注意:")
    set(CMAKE_CL_SHOWINCLUDES_PREFIX "注意: 包含文件: ")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_INCLUDE_CURRENT_DIR ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

find_package(Qt6 6.8 REQUIRED COMPONENTS Core Gui Qml Quick QuickControls2 Xml Svg Pdf Sql Network)
if(WIN32)
    find_package(Qt6 6.8 REQUIRED COMPONENTS ZlibPrivate)
    set(MOREAD_ZLIB Qt6::ZlibPrivate)
else()
    find_package(ZLIB REQUIRED)
    set(MOREAD_ZLIB ZLIB::ZLIB)
endif()
qt_standard_project_setup(REQUIRES 6.8)

option(MOREAD_SANITIZE "Enable AddressSanitizer + UndefinedBehaviorSanitizer (GCC/Clang)" OFF)
option(MOREAD_BUILD_FUZZERS "Build libFuzzer targets for the container parsers (Clang only)" OFF)
if(MOREAD_SANITIZE AND NOT MSVC)
    add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=undefined)
    add_link_options(-fsanitize=address,undefined)
endif()

set(MOREAD_SOURCES
    src/core/TextProjection.h
    src/core/VerticalLayout.cpp
    src/core/VerticalLayout.h
    src/core/InlineTypesetter.h
    src/core/InlineTypesetter.cpp
    src/core/TextUtils.h
    src/core/TextUtils.cpp
    src/core/Locator.h
    src/core/Locator.cpp
    src/core/ZipArchive.h
    src/core/ZipArchive.cpp
    src/core/LocalAssets.h
    src/core/LocalAssets.cpp
    src/core/FixedPage.cpp
    src/core/FixedPage.h
    src/core/BookData.h
    src/core/BookData.cpp
    src/core/CssLite.h
    src/core/CssLite.cpp
    src/core/HtmlConverter.h
    src/core/HtmlConverter.cpp
    src/core/MarkdownConverter.h
    src/core/MarkdownConverter.cpp
    src/core/BookLoader.h
    src/core/BookLoader.cpp
    src/formats/EpubParser.cpp
    src/formats/TxtParser.cpp
    src/formats/Fb2Parser.cpp
    src/formats/HtmlParser.cpp
    src/formats/MarkdownParser.cpp
    src/formats/DocxParser.cpp
    src/formats/MobiParser.cpp
    src/formats/KindleParts.cpp
    src/formats/NativePages.cpp
    src/formats/ChmParser.cpp
    src/formats/KfxParser.cpp
    src/formats/CbzParser.cpp
    src/formats/PublicationStyles.h
    src/core/BackupArchive.h
    src/core/BackupArchive.cpp
    src/core/LibraryStore.h
    src/core/LibraryStore.cpp
    src/core/CoverFactory.h
    src/core/CoverFactory.cpp
    src/core/LibraryModel.h
    src/core/ReadingTasks.h
    src/core/LibraryModel.cpp
    src/core/Preferences.cpp
    src/core/OcrEngine.h
    src/core/OcrEngine.cpp
    src/core/OcrService.cpp
    src/core/OcrService.h
    src/core/ReaderOcr.cpp
    src/core/TranslationClient.cpp
    src/core/TranslationClient.h
    src/core/LibraryStudy.cpp
    src/core/LocalDictionary.cpp
    src/core/LocalDictionary.h
    src/core/CatalogClient.h
    src/core/CatalogClient.cpp
    src/core/CatalogParser.cpp
    src/core/UpdateChecker.h
    src/core/UpdateChecker.cpp
    src/core/LocalExtensions.h
    src/core/LocalExtensions.cpp
    src/core/MuHelpers.h
    src/core/PdfStudio.h
    src/core/PdfStudio.cpp
    src/core/PdfSignature.h
    src/core/PdfSignature.cpp
    src/core/PdfReview.h
    src/core/PdfReview.cpp
    src/core/PdfWorkspace.h
    src/core/PdfTextLayer.cpp
    src/core/PdfTextLayer.h
    src/core/PdfWorkspace.cpp
    src/core/ReaderEngine.h
    src/core/ReaderEngine.cpp
    src/core/ReaderDocument_p.h
    src/core/ReaderFlow.cpp
    src/core/PageLayers.h
    src/core/ReaderStrip.cpp
    src/core/ReaderPdf.cpp
)

add_library(moread_core STATIC ${MOREAD_SOURCES})
set_source_files_properties(src/core/UpdateChecker.cpp PROPERTIES COMPILE_DEFINITIONS "MOREAD_VERSION=\"${PROJECT_VERSION}\"")
target_include_directories(moread_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_compile_definitions(moread_core PUBLIC QT_NO_CAST_FROM_ASCII QT_NO_CAST_TO_ASCII)
target_link_libraries(moread_core PUBLIC
    Qt6::Core Qt6::Gui Qt6::Xml Qt6::Svg Qt6::Pdf Qt6::Sql Qt6::Network
    ${MOREAD_ZLIB}
)
include(scripts/MuPDF.cmake)
if(MOREAD_HAS_MUPDF)
    qt_add_resources(moread_core moread_glyphless PREFIX "/" FILES assets/GlyphLessFont.ttf)
endif()
if(WIN32 AND MOREAD_HAS_MUPDF)
    target_link_libraries(moread_core PRIVATE crypt32 cryptui)
endif()
include(scripts/NativeFormats.cmake)
set(MOREAD_COMICS_ENABLED OFF CACHE INTERNAL "7-Zip archive decoder")
if(MSVC AND MOREAD_HAS_ARCHIVE AND EXISTS "${CMAKE_BINARY_DIR}/moread_comics.dll"
    AND EXISTS "${CMAKE_BINARY_DIR}/7zip-src/CPP/7zip/Archive/IArchive.h")
    target_sources(moread_core PRIVATE src/formats/ComicDecoder.cpp src/formats/ComicDecoder.h)
    target_include_directories(moread_core SYSTEM PRIVATE "${CMAKE_BINARY_DIR}/7zip-src/CPP")
    target_link_libraries(moread_core PRIVATE ole32 oleaut32)
    target_compile_definitions(moread_core PUBLIC MOREAD_HAS_7ZIP=1)
    set(MOREAD_COMICS_ENABLED ON CACHE INTERNAL "7-Zip archive decoder")
    message(STATUS "7-Zip comic decoder enabled")
endif()
include(scripts/Ocr.cmake)
# The sorted lexicon is read directly from disk, including in an
# uninstalled build. It never needs a first-run database import.
configure_file(assets/English.lex "${CMAKE_CURRENT_BINARY_DIR}/English.lex" COPYONLY)
if(MSVC)
    target_compile_options(moread_core PRIVATE /utf-8 /W3 /permissive- /Zc:__cplusplus /bigobj)
endif()

qt_add_executable(MoRead WIN32
    src/main.cpp
    src/core/PageItem.h
    src/core/PageItem.cpp
)
target_include_directories(MoRead PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_compile_definitions(MoRead PRIVATE MOREAD_VERSION="${PROJECT_VERSION}"
    MOREAD_FILE_VERSION=${PROJECT_VERSION_MAJOR},${PROJECT_VERSION_MINOR},${PROJECT_VERSION_PATCH},0)

target_link_libraries(MoRead PRIVATE
    moread_core
    Qt6::Quick Qt6::QuickControls2 Qt6::Qml
)

include(scripts/Translation.cmake)
include(scripts/PdfStudio.cmake)

file(GLOB_RECURSE QML_RESOURCES RELATIVE ${CMAKE_CURRENT_SOURCE_DIR} CONFIGURE_DEPENDS
    "qml/*.qml"
    "qml/components/qmldir"
)
set(SAMPLE_RESOURCES "")
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/samples")
    file(GLOB_RECURSE SAMPLE_RESOURCES RELATIVE ${CMAKE_CURRENT_SOURCE_DIR} CONFIGURE_DEPENDS
        "samples/*"
    )
endif()
set(ASSET_RESOURCES "")
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/assets/icon.png")
    list(APPEND ASSET_RESOURCES "assets/icon.png")
endif()

qt_add_resources(MoRead "moread_resources"
    PREFIX "/"
    BASE "${CMAKE_CURRENT_SOURCE_DIR}"
    FILES ${QML_RESOURCES} ${SAMPLE_RESOURCES} ${ASSET_RESOURCES}
)

set_target_properties(MoRead PROPERTIES
    WIN32_EXECUTABLE TRUE
    MACOSX_BUNDLE "${APPLE}"
    MACOSX_BUNDLE_BUNDLE_NAME "MoRead"
    MACOSX_BUNDLE_GUI_IDENTIFIER "local.moread.reader"
    MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}"
    MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}"
    OUTPUT_NAME "MoRead"
)

if(MSVC)
    target_compile_options(MoRead PRIVATE /utf-8)
    # rcc embeds native filenames in comments in its generated translation unit.
    set_source_files_properties("${CMAKE_CURRENT_BINARY_DIR}/.qt/rcc/qrc_moread_resources.cpp"
                                PROPERTIES COMPILE_OPTIONS /wd4828)
endif()

if(WIN32 AND MSVC AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/assets/app.rc")
    target_sources(MoRead PRIVATE assets/app.rc)
endif()

if(UNIX AND NOT ANDROID AND NOT IOS)
    include(scripts/DesktopPackages.cmake)
endif()

add_executable(moread_sample_tools EXCLUDE_FROM_ALL tools/sample_tools.cpp)
target_link_libraries(moread_sample_tools PRIVATE moread_core)
set_target_properties(moread_sample_tools PROPERTIES WIN32_EXECUTABLE FALSE)
if(MSVC)
    target_compile_options(moread_sample_tools PRIVATE /utf-8)
endif()

include(CTest)
if(BUILD_TESTING)
    find_package(Qt6 6.8 REQUIRED COMPONENTS Test)
    qt_add_executable(moread_tests
        tests/test_core.cpp
    )
    target_compile_definitions(moread_tests PRIVATE MOREAD_SAMPLES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/samples")
    target_link_libraries(moread_tests PRIVATE moread_core Qt6::Test)
    set_target_properties(moread_tests PROPERTIES WIN32_EXECUTABLE FALSE)
    if(MSVC)
        target_compile_options(moread_tests PRIVATE /utf-8)
    endif()
    add_test(NAME moread_tests COMMAND moread_tests -o -,txt -o moread_tests-results.txt,txt)
    qt_add_executable(moread_regressions tests/test_regressions.cpp)
    target_compile_definitions(moread_regressions PRIVATE MOREAD_SAMPLES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/samples")
    target_link_libraries(moread_regressions PRIVATE moread_core Qt6::Test)
    set_target_properties(moread_regressions PROPERTIES WIN32_EXECUTABLE FALSE)
    if(MSVC)
        target_compile_options(moread_regressions PRIVATE /utf-8)
    endif()
    add_test(NAME moread_regressions COMMAND moread_regressions -o -,txt -o moread_regressions-results.txt,txt)

    function(add_moread_window_test name source)
        qt_add_executable(${name} ${source} tests/ReaderWindowFixture.h src/core/PageItem.h src/core/PageItem.cpp)
        target_compile_definitions(${name} PRIVATE MOREAD_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
        target_link_libraries(${name} PRIVATE moread_core Qt6::Quick Qt6::QuickControls2 Qt6::Qml Qt6::Test)
        set_target_properties(${name} PROPERTIES WIN32_EXECUTABLE FALSE)
        if(MSVC)
            target_compile_options(${name} PRIVATE /utf-8)
        endif()
        add_test(NAME ${name} COMMAND ${name} -o -,txt -o ${name}-results.txt,txt)
        set_tests_properties(${name} PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software")
    endfunction()
    add_moread_window_test(moread_ui_tests tests/test_ui.cpp)
    add_moread_window_test(moread_editing_tests tests/test_editing.cpp)
    add_moread_window_test(moread_desktop_tests tests/test_desktop.cpp)
    add_moread_window_test(moread_typography_tests tests/test_typography.cpp)
    add_moread_window_test(moread_study_tests tests/test_study.cpp)
    add_moread_window_test(moread_format_tests tests/test_formats.cpp)
    add_moread_window_test(moread_exchange_tests tests/test_exchange.cpp)
    target_compile_definitions(moread_format_tests PRIVATE MOREAD_NATIVE_ROOT="${MOREAD_NATIVE_ROOT}/native")
    if(MOREAD_HAS_DJVU)
        if(MSVC)
            target_include_directories(moread_format_tests SYSTEM PRIVATE "${MOREAD_NATIVE_ROOT}/native/djvulibre-3.5.30.1/libdjvu")
        else()
            target_include_directories(moread_format_tests SYSTEM PRIVATE "${MOREAD_DJVU_INCLUDE_DIR}")
        endif()
    endif()
    if(MOREAD_HAS_ARCHIVE)
        if(MSVC)
            target_include_directories(moread_format_tests SYSTEM PRIVATE "${MOREAD_NATIVE_ROOT}/native/libarchive-3.8.12/libarchive")
        else()
            target_include_directories(moread_format_tests SYSTEM PRIVATE "${MOREAD_ARCHIVE_INCLUDE_DIR}")
        endif()
    endif()
    if(MOREAD_OCR_ENABLED)
        add_moread_window_test(moread_ocr_tests tests/test_ocr.cpp)
    endif()
    if(MOREAD_HAS_MUPDF)
        add_moread_window_test(moread_pdf_tests tests/test_pdf.cpp)
        if(TARGET moread_pdf_worker)
            add_dependencies(moread_pdf_tests moread_pdf_worker)
        endif()
    endif()
endif()

if(MOREAD_BUILD_FUZZERS AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    add_executable(moread_fuzz_zip tests/fuzz_zip.cpp)
    target_compile_options(moread_fuzz_zip PRIVATE -fsanitize=fuzzer,address,undefined -fno-omit-frame-pointer)
    target_link_options(moread_fuzz_zip PRIVATE -fsanitize=fuzzer,address,undefined)
    target_link_libraries(moread_fuzz_zip PRIVATE moread_core)
endif()
