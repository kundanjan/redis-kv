include(FetchContent)
FetchContent_Declare(
  googletest
  URL https://github.com/google/googletest/archive/refs/tags/v1.14.0.zip
)
set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(googletest)

add_executable(kredis_tests
  test_resp.cpp
  test_hashtable.cpp
  test_store.cpp
  test_expiry.cpp
)
target_link_libraries(kredis_tests PRIVATE kredis_core GTest::gtest_main)
include(GoogleTest)
gtest_discover_tests(kredis_tests)
