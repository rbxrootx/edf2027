add_library(edf_local_content STATIC
    src/content/compression.cpp
    src/content/local_catalog.cpp
    src/content/parameters.cpp
    src/content/arsenal.cpp
    src/content/scene_data.cpp)
target_include_directories(edf_local_content PUBLIC src/content)
add_executable(edf_content_scan src/content/catalog_main.cpp)
target_link_libraries(edf_content_scan PRIVATE edf_local_content)

if(BUILD_TESTING)
    add_executable(edf_content_tests tests/content_tests.cpp)
    target_link_libraries(edf_content_tests PRIVATE edf_local_content)
    add_test(NAME edf_content_tests COMMAND edf_content_tests)
    add_executable(edf_wing_diver_tests tests/wing_diver_tests.cpp)
    target_include_directories(edf_wing_diver_tests PRIVATE src)
    add_test(NAME edf_wing_diver_tests COMMAND edf_wing_diver_tests)
endif()
