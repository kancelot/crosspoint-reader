add_executable(FootnotePreviewTest FootnotePreviewTest.cpp ${REPO_ROOT}/src/util/FootnotePreview.cpp)
target_link_libraries(FootnotePreviewTest PRIVATE crosspoint_test_common GTest::gtest_main)
# Stubs first so <Epub.h>/<Print.h>/<Logging.h>/<HalMemory.h> resolve to host versions.
target_include_directories(FootnotePreviewTest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/stubs ${REPO_ROOT}/src)
gtest_discover_tests(FootnotePreviewTest)
