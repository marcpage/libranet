add_library(libranet_backup STATIC
    Backup.cpp
    Build.cpp
    BuildRecord.cpp
    DirectoryWriter.cpp
    ExpandedBackups.cpp
    Export.cpp
    JobsFile.cpp
    Restore.cpp
    Schedule.cpp
    Tasks.cpp
    Worker.cpp
)
add_library(libranet::backup ALIAS libranet_backup)
target_include_directories(libranet_backup PUBLIC ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(libranet_backup PUBLIC
    libranet::bundle
    libranet::identity
    libranet::io
    libranet::logger
    libranet::msg
    libranet::protocol
    libranet::storage
    libranet::types
    Threads::Threads
)

if(BUILD_TESTING)
    add_executable(backup_tests
        tests/TestBackup.cpp
        tests/TestBuild.cpp
        tests/TestBuildRecord.cpp
        tests/TestDirectoryWriter.cpp
        tests/TestExpandedBackups.cpp
        tests/TestExport.cpp
        tests/TestJobsFile.cpp
        tests/TestRestore.cpp
        tests/TestSchedule.cpp
        tests/TestTasks.cpp
        tests/TestWorker.cpp
    )
    target_link_libraries(backup_tests PRIVATE libranet::backup GTest::gtest_main)
    gtest_discover_tests(backup_tests)
endif()

if(LIBRANET_FUZZERS)
    libranet_add_fuzzer(build_record_fuzzer fuzz/FuzzBuildRecord.cpp libranet::backup)
    libranet_add_fuzzer(jobs_file_fuzzer fuzz/FuzzJobsFile.cpp libranet::backup)
endif()
