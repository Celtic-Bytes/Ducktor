qt_add_executable(tst_core tst_core.cpp)
target_include_directories(tst_core PRIVATE ${CMAKE_SOURCE_DIR}/engines/common)
target_compile_definitions(tst_core PRIVATE DUCKTOR_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
target_link_libraries(tst_core PRIVATE ducktor_core Qt6::Test)
add_test(NAME tst_core COMMAND tst_core)

# QML regression tests: the real settings UI against a real ModelManager, offscreen.
# The test exposes the source QML files as a directory module (see writeDucktorModuleQmldir),
# so it does not depend on the build-tree module of the ducktor executable.
qt_add_executable(tst_qml tst_qml.cpp)
target_compile_definitions(tst_qml PRIVATE DUCKTOR_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
target_link_libraries(tst_qml PRIVATE ducktor_core Qt6::Quick Qt6::QuickControls2 Qt6::Test)
add_test(NAME tst_qml COMMAND tst_qml)
set_tests_properties(tst_qml PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
