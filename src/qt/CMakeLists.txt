cmake_minimum_required(VERSION 3.20)
project(SerialCtlQt LANGUAGES CXX)

find_package(Qt5 5.15 REQUIRED COMPONENTS Core Gui Qml Quick)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

set(SERIALCTL_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/..")
add_executable(serialctl-qt
    Main.cpp
    TerminalSession.cpp TerminalSession.h
    TerminalView.cpp TerminalView.h
    Resources.qrc
    "${SERIALCTL_SOURCE_DIR}/terminal/TerminalModel.cpp"
)
target_include_directories(serialctl-qt PRIVATE "${SERIALCTL_SOURCE_DIR}/terminal")
target_link_libraries(serialctl-qt PRIVATE Qt5::Core Qt5::Gui Qt5::Qml Qt5::Quick)

if(WIN32)
    set_target_properties(serialctl-qt PROPERTIES WIN32_EXECUTABLE ON)
    add_executable(serialctl-telnet
        TelnetHost.cpp
        "${SERIALCTL_SOURCE_DIR}/connections/TcpConnection.cpp"
        "${SERIALCTL_SOURCE_DIR}/connections/QueuedConnection.cpp"
        "${SERIALCTL_SOURCE_DIR}/connections/NetworkConnect.cpp"
        "${SERIALCTL_SOURCE_DIR}/connections/ChildProcess.cpp"
        "${SERIALCTL_SOURCE_DIR}/xfer/TransferProtocol.cpp"
    )
    set_target_properties(serialctl-telnet PROPERTIES AUTOMOC OFF)
    target_include_directories(serialctl-telnet PRIVATE "${SERIALCTL_SOURCE_DIR}/terminal"
        "${SERIALCTL_SOURCE_DIR}/connections"
        "${SERIALCTL_SOURCE_DIR}/platform"
        "${SERIALCTL_SOURCE_DIR}/xfer"
    )
    target_compile_definitions(serialctl-telnet PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0601)
    target_link_libraries(serialctl-telnet PRIVATE ws2_32 shell32)
    add_dependencies(serialctl-qt serialctl-telnet)
    if(MSVC)
        target_compile_options(serialctl-telnet PRIVATE /utf-8)
    endif()
endif()
if(MSVC)
    target_compile_options(serialctl-qt PRIVATE /utf-8)
endif()

option(SERIALCTL_QT_TESTS "Run Telnet helper against a local TCP peer" OFF)
if(SERIALCTL_QT_TESTS)
    enable_testing()
    find_package(Qt5 5.15 REQUIRED COMPONENTS Network)
    add_executable(qt_session_test SessionTest.cpp TerminalSession.cpp TerminalSession.h
        "${SERIALCTL_SOURCE_DIR}/terminal/TerminalModel.cpp")
    target_include_directories(qt_session_test PRIVATE "${SERIALCTL_SOURCE_DIR}/terminal")
    target_link_libraries(qt_session_test PRIVATE Qt5::Core Qt5::Network)
    if(MSVC)
        target_compile_options(qt_session_test PRIVATE /utf-8)
    endif()
    if(WIN32)
        add_dependencies(qt_session_test serialctl-telnet)
    endif()
    add_test(NAME qt_telnet_loopback COMMAND qt_session_test)
    set_tests_properties(qt_telnet_loopback PROPERTIES TIMEOUT 40)
endif()
