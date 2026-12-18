add_executable(T5S3SettingsMigrationTest T5S3SettingsMigrationTest.cpp)

target_include_directories(T5S3SettingsMigrationTest PRIVATE ../../src)

target_link_libraries(T5S3SettingsMigrationTest PRIVATE
  crosspoint_test_common
  GTest::gtest_main
)

gtest_discover_tests(T5S3SettingsMigrationTest)
