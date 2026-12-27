cmake_minimum_required(VERSION 3.21)
project(MuckeWindowsIntegrationProbe LANGUAGES CXX)

find_package(Qt6 6.4 REQUIRED COMPONENTS Core Widgets)
add_executable(windows-integration-probe
    probe.cpp ../wincontrol.cpp ../winsession.cpp ../winsmtc.cpp)
target_compile_features(windows-integration-probe PRIVATE cxx_std_17)
target_compile_definitions(windows-integration-probe PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX MUCKE_SMTC_PROBE)
target_include_directories(windows-integration-probe PRIVATE .. ../../../linux/src/integration)
target_link_libraries(windows-integration-probe PRIVATE Qt6::Widgets advapi32 user32 windowsapp)
enable_testing()
add_test(NAME windows-integration-probe COMMAND windows-integration-probe)
