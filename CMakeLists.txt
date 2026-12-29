cmake_minimum_required(VERSION 3.24)

project(MoRead VERSION 1.7.1 LANGUAGES CXX)

# Ninja compares the /showIncludes prefix byte for byte. Some Chinese MSVC
# installations report an extra space when CMake probes a nested include or
# decode the UTF-8 probe as CP936 when configuring in a UTF-8 console.
if(MSVC AND CMAKE_GENERATOR MATCHES "Ninja" AND CMAKE_CXX_CL_SHOWINCLUDES_PREFIX MATCHES "^(注意|娉ㄦ剰):")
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

find_package(Qt6 6.8 REQUIRED COMPONENTS Core Gui Qml Quick QuickControls2 Xml Svg Pdf Sql Network LinguistTools)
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
option(MOREAD_LITE "Build MoRead Lite without OCR, embeddings, generation or machine translation" OFF)
set(MOREAD_COMMON_DIR "${CMAKE_BINARY_DIR}" CACHE PATH "Prepared non-AI Windows components shared across editions")
if(NOT IS_ABSOLUTE "${MOREAD_COMMON_DIR}")
    cmake_path(ABSOLUTE_PATH MOREAD_COMMON_DIR BASE_DIRECTORY "${CMAKE_SOURCE_DIR}" NORMALIZE)
    set(MOREAD_COMMON_DIR "${MOREAD_COMMON_DIR}" CACHE PATH "Shared Windows components" FORCE)
endif()
if(MOREAD_LITE)
    # Normal variables shadow even previously cached ON options.
    set(MOREAD_OCR OFF)
    set(MOREAD_LOCAL_TRANSLATION OFF)
    if(MSVC AND NOT MOREAD_COMMON_DIR STREQUAL CMAKE_BINARY_DIR)
        set(MOREAD_NATIVE_ROOT "${MOREAD_COMMON_DIR}" CACHE PATH "Native format SDK")
        set(MOREAD_PDFIUM_ROOT "${MOREAD_COMMON_DIR}/pdfium" CACHE PATH "PDFium SDK")
        foreach(part webview document/runtime validation moread_comics.dll 7zip-src/DOC 7zip-src/CPP 7zip-src/C)
            if(EXISTS "${MOREAD_COMMON_DIR}/${part}")
                get_filename_component(parent "${part}" DIRECTORY)
                file(COPY "${MOREAD_COMMON_DIR}/${part}" DESTINATION "${CMAKE_BINARY_DIR}/${parent}")
            endif()
        endforeach()
    endif()
endif()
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
    src/core/FixedPageText.cpp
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
    src/core/UiText.h
    src/core/UiText.cpp
    src/core/OcrRuntime.h
    src/core/OcrStructure.cpp
    src/core/OcrStructure.h
    src/core/OcrDocument.cpp
    src/core/OcrDocument.h
    src/core/OcrEngine.h
    src/core/OcrEngine.cpp
    src/core/OcrService.cpp
    src/core/OcrService.h
    src/core/ReaderOcr.cpp
    src/core/TranslationClient.cpp
    src/core/TranslationClient.h
    src/core/InferenceQueue.h
    src/core/CitationLookup.cpp
    src/core/CitationLookup.h
    src/core/LibraryStudy.cpp
    src/core/LibraryStructures.cpp
    src/core/TablePreview.h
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
    src/core/DocumentBroker.cpp
    src/core/DocumentBroker.h
    src/core/DocumentInspector.cpp
    src/core/DocumentInspector.h
    src/core/ResearchDesk.cpp
    src/core/ResearchDesk.h
    src/core/BilingualBook.cpp
    src/core/BilingualBook.h
    src/core/ResearchIndex.cpp
    src/core/ResearchIndex.h
    src/core/ResearchReferences.cpp
    src/core/TextDifference.h
    src/core/TextDifference.cpp
    src/core/PdfDifference.cpp
    src/core/PdfDifference.h
    src/core/PdfTrust.cpp
    src/core/PdfTrust.h
    src/core/PdfTimeStamp_p.h
    src/core/PdfTimestampProtocol.h
    src/core/PdfOrganizer.cpp
    src/core/PdfOrganizer.h
    src/core/PdfSandbox.cpp
    src/core/PdfSandbox.h
    src/core/PdfProtocol.h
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
    src/core/AnnotationColors.h
    src/core/AnnotationGeometry.h
    src/core/ReaderEngine.h
    src/core/ReadChannel.h
    src/core/ReadChannel.cpp
    src/core/PdfReadSession.h
    src/core/PdfReadSession.cpp
    src/core/WordLayerWire.h
    src/core/ReadPdfBackend.h
    src/core/ReadPdfBackend.cpp
    src/core/ReaderEngine.cpp
    src/core/ReaderDocument_p.h
    src/core/ReaderFlow.cpp
    src/core/PublicationView.cpp
    src/core/PublicationView.h
    src/core/PublicationTextMap.h
    src/core/PublicationFlow.cpp
    src/core/PublicationFlow.h
    src/core/PageLayers.h
    src/core/ReaderStrip.cpp
    src/core/ReaderPdf.cpp
)

if(MOREAD_LITE)
    list(REMOVE_ITEM MOREAD_SOURCES src/core/TranslationClient.cpp src/core/TranslationClient.h
        src/core/BilingualBook.cpp src/core/BilingualBook.h)
endif()
add_library(moread_core STATIC ${MOREAD_SOURCES})
if(MOREAD_LITE)
    target_compile_definitions(moread_core PUBLIC MOREAD_LITE=1)
endif()
qt_add_lrelease(TS_FILES translations/moread_en.ts QM_FILES_OUTPUT_VARIABLE mo_translations)
qt_add_resources(moread_core moread_translations
    PREFIX "/moread/i18n" BASE "${CMAKE_CURRENT_BINARY_DIR}" FILES ${mo_translations})
set_source_files_properties(src/core/UpdateChecker.cpp src/core/PdfTrust.cpp src/core/DocumentInspector.cpp PROPERTIES COMPILE_DEFINITIONS "MOREAD_VERSION=\"${PROJECT_VERSION}\"")
set(MOREAD_WEBVIEW_ENABLED OFF CACHE INTERNAL "EPUB publisher CSS engine")
if(MSVC AND EXISTS "${CMAKE_BINARY_DIR}/webview/build/native/x64/WebView2LoaderStatic.lib")
    set(MOREAD_WEBVIEW_ENABLED ON CACHE INTERNAL "EPUB publisher CSS engine")
    message(STATUS "WebView2 EPUB publisher CSS engine enabled")
    qt_add_resources(moread_core publication_layout PREFIX "/moread/epub"
        BASE "src/core" FILES src/core/PublicationLayout.js)
    set_property(SOURCE src/core/PublicationView.cpp APPEND PROPERTY COMPILE_DEFINITIONS MOREAD_WEBVIEW=1)
    set_property(SOURCE src/core/PublicationView.cpp APPEND PROPERTY INCLUDE_DIRECTORIES "${CMAKE_BINARY_DIR}/webview/build/native/include")
    target_link_libraries(moread_core PRIVATE "${CMAKE_BINARY_DIR}/webview/build/native/x64/WebView2LoaderStatic.lib"
        ole32 oleaut32 shlwapi version advapi32)
endif()
set(MOREAD_DOCUMENT_ENABLED OFF CACHE INTERNAL "Isolated document worker")
if(WIN32 AND EXISTS "${CMAKE_BINARY_DIR}/document/runtime/python.exe" AND EXISTS "${CMAKE_BINARY_DIR}/document/runtime/modules.zip")
    set(MOREAD_DOCUMENT_ENABLED ON CACHE INTERNAL "Isolated document worker")
    message(STATUS "Offline document inspection, PAdES and document timestamps enabled")
    target_compile_definitions(moread_core PRIVATE MOREAD_DOCUMENT_RUNTIME=1)
    target_link_libraries(moread_core PRIVATE userenv advapi32 crypt32)
    file(GLOB _document_scripts CONFIGURE_DEPENDS "tools/document/*.py")
    foreach(script IN LISTS _document_scripts)
        get_filename_component(name "${script}" NAME)
        configure_file("${script}" "${CMAKE_BINARY_DIR}/document/runtime/${name}" COPYONLY)
    endforeach()
endif()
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
# Only the document writer depends on this optional Qt zip interface.
# Other configurations still provide the self-contained HTML export.
if(MSVC AND MOREAD_TRANSLATION_ENABLED AND TARGET Qt6::CorePrivate)
    set_property(SOURCE src/core/BilingualBook.cpp APPEND PROPERTY INCLUDE_DIRECTORIES
        "$<TARGET_PROPERTY:Qt6::CorePrivate,INTERFACE_INCLUDE_DIRECTORIES>")
endif()
set(MOREAD_RESEARCH_ENABLED OFF CACHE INTERNAL "Local multilingual retrieval")
if(NOT MOREAD_LITE AND MOREAD_OCR_ENABLED AND MOREAD_TRANSLATION_ENABLED AND EXISTS "${CMAKE_BINARY_DIR}/research/e5-small-int8.onnx"
   AND EXISTS "${CMAKE_BINARY_DIR}/research/sentencepiece.bpe.model")
    set(MOREAD_RESEARCH_ENABLED ON CACHE INTERNAL "Local multilingual retrieval")
    set_property(SOURCE src/core/ResearchIndex.cpp APPEND PROPERTY INCLUDE_DIRECTORIES "${MOREAD_TRANSLATION_ROOT}/sentencepiece-0.2.1/src")
    set_property(SOURCE src/core/ResearchIndex.cpp APPEND PROPERTY COMPILE_DEFINITIONS MOREAD_RESEARCH=1 NOMINMAX)
    target_link_libraries(moread_core PRIVATE "${MOREAD_TRANSLATION_ROOT}/sp-build/src/sentencepiece.lib")
endif()
if(WIN32)
    target_link_libraries(moread_core PRIVATE sapi ole32)
endif()
include(scripts/PdfStudio.cmake)

set(MOREAD_READER_ENABLED OFF CACHE INTERNAL "Isolated reader")
if(WIN32 AND MSVC)
    target_compile_definitions(moread_core PUBLIC MOREAD_READER_SANDBOX=1)
    target_link_libraries(moread_core PRIVATE userenv advapi32)
    target_sources(moread_core PRIVATE src/core/ReadBookSession.cpp src/core/ReadBookSession.h)
    add_executable(moread_reader_worker tools/reader_worker.cpp tools/read_book.cpp tools/read_book.h
        tools/read_organizer.h tools/read_review.h)
    target_link_libraries(moread_reader_worker PRIVATE moread_core)
    target_compile_options(moread_reader_worker PRIVATE /utf-8 /bigobj)
    set_target_properties(moread_reader_worker PROPERTIES AUTOMOC OFF AUTORCC OFF)
    add_dependencies(MoRead moread_reader_worker)
    set(MOREAD_READER_ENABLED ON CACHE INTERNAL "Isolated reader")
endif()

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

add_executable(moread_sdk tools/extension_sdk.cpp)
target_link_libraries(moread_sdk PRIVATE moread_core)
if(MSVC)
    target_compile_options(moread_sdk PRIVATE /utf-8 /permissive-)
endif()
add_dependencies(MoRead moread_sdk)

add_executable(moread_sample_tools EXCLUDE_FROM_ALL tools/sample_tools.cpp)
target_link_libraries(moread_sample_tools PRIVATE moread_core)
set_target_properties(moread_sample_tools PROPERTIES WIN32_EXECUTABLE FALSE)
if(MSVC)
    target_compile_options(moread_sample_tools PRIVATE /utf-8)
endif()

include(CTest)
if(BUILD_TESTING AND MOREAD_LITE)
    find_package(Qt6 6.8 REQUIRED COMPONENTS Test)
    add_executable(moread_lite_tests tests/test_lite.cpp src/core/PageItem.cpp src/core/PageItem.h)
    target_link_libraries(moread_lite_tests PRIVATE moread_core Qt6::Test Qt6::Quick Qt6::QuickControls2 Qt6::Qml)
    target_compile_definitions(moread_lite_tests PRIVATE MOREAD_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    if(MSVC)
        target_compile_options(moread_lite_tests PRIVATE /utf-8 /bigobj)
    endif()
    add_dependencies(moread_lite_tests MoRead)
    add_test(NAME moread_lite_tests COMMAND moread_lite_tests)
    set_tests_properties(moread_lite_tests PROPERTIES ENVIRONMENT
        "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software;QT_QPA_FONTDIR=$ENV{SystemRoot}/Fonts" TIMEOUT 120)
elseif(BUILD_TESTING)
    find_package(Qt6 6.8 REQUIRED COMPONENTS Test)
    add_test(NAME moread_sdk_contract COMMAND moread_sdk check
        "${CMAKE_CURRENT_SOURCE_DIR}/examples/field-notes.moread.json")
    set_tests_properties(moread_sdk_contract PROPERTIES LABELS "compatibility;extensions" TIMEOUT 30)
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
    if(TARGET moread_reader_worker)
        add_dependencies(moread_tests moread_reader_worker)
        add_dependencies(moread_regressions moread_reader_worker)
    endif()
    set_target_properties(moread_regressions PROPERTIES WIN32_EXECUTABLE FALSE)
    if(MSVC)
        target_compile_options(moread_regressions PRIVATE /utf-8)
    endif()
    add_test(NAME moread_regressions COMMAND moread_regressions -o -,txt -o moread_regressions-results.txt,txt)
    set_tests_properties(moread_tests moread_regressions PROPERTIES LABELS "compatibility;reader;formats" TIMEOUT 600)

    function(add_moread_window_test name source)
        qt_add_executable(${name} ${source} tests/ReaderWindowFixture.h src/core/PageItem.h src/core/PageItem.cpp)
        if(TARGET moread_reader_worker)
            add_dependencies(${name} moread_reader_worker)
        endif()
        target_compile_definitions(${name} PRIVATE MOREAD_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
        target_link_libraries(${name} PRIVATE moread_core Qt6::Quick Qt6::QuickControls2 Qt6::Qml Qt6::Test)
        set_target_properties(${name} PROPERTIES WIN32_EXECUTABLE FALSE)
        if(MSVC)
            target_compile_options(${name} PRIVATE /utf-8)
        endif()
        add_test(NAME ${name} COMMAND ${name} -o -,txt -o ${name}-results.txt,txt)
        set(_test_environment "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software")
        if(WIN32)
            # The offscreen plugin uses FreeType and does not enumerate
            # installed Windows fonts by itself. Avoid rendering tofu samples.
            file(TO_CMAKE_PATH "$ENV{SystemRoot}/Fonts" _test_fonts)
            list(APPEND _test_environment "QT_QPA_FONTDIR=${_test_fonts}")
        endif()
        set_tests_properties(${name} PROPERTIES ENVIRONMENT "${_test_environment}"
            LABELS "compatibility;ui" TIMEOUT 600)
    endfunction()
    add_moread_window_test(moread_ui_tests tests/test_ui.cpp)
    add_moread_window_test(moread_editing_tests tests/test_editing.cpp)
    add_moread_window_test(moread_desktop_tests tests/test_desktop.cpp)
    add_moread_window_test(moread_typography_tests tests/test_typography.cpp)
    if(MOREAD_DOCUMENT_ENABLED)
        add_moread_window_test(moread_inspection_tests tests/test_inspection.cpp)
        if(TARGET moread_translate)
            add_dependencies(moread_inspection_tests moread_translate)
        endif()
        set(_document_python "${CMAKE_BINARY_DIR}/document/runtime/python.exe")
        foreach(_case inspector review_workflows document_policy archive_decision archive_sources)
            set(_test_name "moread_${_case}")
            if(_case STREQUAL "inspector")
                set(_test_name "moread_inspection_formats")
            endif()
            add_test(NAME ${_test_name} COMMAND "${_document_python}" -I -B -X utf8
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_${_case}.py" -v)
            set_tests_properties(${_test_name} PROPERTIES LABELS "compatibility;inspection;security" TIMEOUT 600)
        endforeach()
        set_property(TEST moread_review_workflows APPEND PROPERTY LABELS "pdf;formats")
        set_property(TEST moread_inspection_tests APPEND PROPERTY LABELS "inspection;pdf;security;research")
        if(MOREAD_WEBVIEW_ENABLED)
            add_test(NAME moread_inspection_native COMMAND moread_inspection_tests
                nativeSelectionToPublisherAndBack embeddedReturnFromReaderMenu -o -,txt -o moread_inspection_native-results.txt,txt)
            set_tests_properties(moread_inspection_native PROPERTIES LABELS "compatibility;ui;webview;reader"
                ENVIRONMENT "QT_QPA_PLATFORM=windows;QT_QUICK_BACKEND=software" TIMEOUT 180 RUN_SERIAL TRUE)
        endif()
        if(MOREAD_READER_ENABLED AND MOREAD_COMICS_ENABLED AND MOREAD_HAS_DJVU AND MOREAD_HAS_ARCHIVE)
            add_executable(moread_corpus_probe tests/corpus_probe.cpp)
            target_link_libraries(moread_corpus_probe PRIVATE moread_core)
            target_compile_options(moread_corpus_probe PRIVATE /utf-8 /permissive-)
            add_dependencies(moread_corpus_probe moread_reader_worker)
            add_test(NAME moread_corpus COMMAND "${_document_python}" -I -B -X utf8
                "${CMAKE_CURRENT_SOURCE_DIR}/scripts/compatibility.py"
                --corpus "${CMAKE_CURRENT_SOURCE_DIR}/tests/corpus.json"
                --root "${CMAKE_CURRENT_SOURCE_DIR}" --probe "$<TARGET_FILE:moread_corpus_probe>")
            set_tests_properties(moread_corpus PROPERTIES LABELS "compatibility;reader;formats;corpus;security" TIMEOUT 640)
        endif()
    endif()
    if(MOREAD_WEBVIEW_ENABLED)
        qt_add_executable(moread_publication_tests tests/test_publication.cpp)
        if(TARGET moread_reader_worker)
            add_dependencies(moread_publication_tests moread_reader_worker)
        endif()
        target_include_directories(moread_publication_tests PRIVATE "${CMAKE_BINARY_DIR}/webview/build/native/include")
        target_compile_definitions(moread_publication_tests PRIVATE MOREAD_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
        target_compile_options(moread_publication_tests PRIVATE /utf-8)
        target_link_libraries(moread_publication_tests PRIVATE moread_core Qt6::Quick Qt6::QuickControls2 Qt6::Qml Qt6::Test)
        set_target_properties(moread_publication_tests PROPERTIES WIN32_EXECUTABLE FALSE)
        add_test(NAME moread_publication_tests COMMAND moread_publication_tests -o -,txt)
        set_tests_properties(moread_publication_tests PROPERTIES LABELS "compatibility;reader;webview;ui"
            ENVIRONMENT "QT_QPA_PLATFORM=windows;QT_QUICK_BACKEND=software" TIMEOUT 360 RUN_SERIAL TRUE)
    endif()
    add_moread_window_test(moread_study_tests tests/test_study.cpp)
    add_moread_window_test(moread_format_tests tests/test_formats.cpp)
    add_moread_window_test(moread_exchange_tests tests/test_exchange.cpp)
    set_property(TEST moread_desktop_tests APPEND PROPERTY LABELS "extensions;reader")
    set_property(TEST moread_editing_tests moread_typography_tests moread_ui_tests APPEND PROPERTY LABELS "reader")
    set_property(TEST moread_study_tests APPEND PROPERTY LABELS "research")
    set_property(TEST moread_exchange_tests moread_format_tests APPEND PROPERTY LABELS "formats")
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
        set_property(TEST moread_ocr_tests APPEND PROPERTY LABELS "ocr;research")
    endif()
    if(MOREAD_HAS_MUPDF)
        add_moread_window_test(moread_pdf_tests tests/test_pdf.cpp)
        set_property(TEST moread_pdf_tests APPEND PROPERTY LABELS "pdf;security")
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
