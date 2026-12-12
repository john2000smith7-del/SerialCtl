cmake_minimum_required(VERSION 3.20)
project(SerialCtlQt LANGUAGES CXX)

find_package(Qt5 5.15 REQUIRED COMPONENTS Core Gui Qml Quick Widgets)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

set(SERIALCTL_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/..")
add_library(qt_notebook STATIC Notebook.cpp Notebook.h)
target_link_libraries(qt_notebook PUBLIC Qt5::Widgets)
if(WIN32)
    target_sources(qt_notebook PRIVATE ../app/CommandDocument.cpp)
    target_include_directories(qt_notebook PRIVATE ../app ../platform)
    target_compile_definitions(qt_notebook PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0601)
    target_link_libraries(qt_notebook PRIVATE ole32)
endif()
if(MSVC)
    target_compile_options(qt_notebook PRIVATE /utf-8)
endif()

add_executable(serialctl-qt
    Main.cpp
    TerminalSession.cpp TerminalSession.h
    TerminalView.cpp TerminalView.h
    Resources.qrc
    "${SERIALCTL_SOURCE_DIR}/terminal/TerminalModel.cpp"
)
target_include_directories(serialctl-qt PRIVATE "${SERIALCTL_SOURCE_DIR}/terminal")
target_link_libraries(serialctl-qt PRIVATE qt_notebook Qt5::Core Qt5::Gui Qt5::Qml Qt5::Quick)

if(WIN32)
    set_target_properties(serialctl-qt PROPERTIES WIN32_EXECUTABLE ON)
    add_executable(serialctl-telnet
        TelnetHost.cpp NotebookRun.h SessionProtocol.h
        ../app/CommandMacroController.cpp ../app/CommandDocument.cpp
        "${SERIALCTL_SOURCE_DIR}/connections/PlinkConnection.cpp"
        "${SERIALCTL_SOURCE_DIR}/connections/QueuedConnection.cpp"
        "${SERIALCTL_SOURCE_DIR}/connections/PuttyHostKey.cpp"
        "${SERIALCTL_SOURCE_DIR}/connections/PasswordPipe.cpp"
        "${SERIALCTL_SOURCE_DIR}/connections/ChildProcess.cpp"
        "${SERIALCTL_SOURCE_DIR}/xfer/TransferProtocol.cpp"
    )
    set_target_properties(serialctl-telnet PROPERTIES AUTOMOC OFF)
    target_include_directories(serialctl-telnet PRIVATE ../app "${SERIALCTL_SOURCE_DIR}/terminal"
        "${SERIALCTL_SOURCE_DIR}/connections"
        "${SERIALCTL_SOURCE_DIR}/platform"
        "${SERIALCTL_SOURCE_DIR}/xfer"
    )
    target_compile_definitions(serialctl-telnet PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0601)
    target_link_libraries(serialctl-telnet PRIVATE ws2_32 shell32 advapi32 ole32)
    if(CMAKE_SIZEOF_VOID_P EQUAL 8)
        set(putty_arch x64)
    else()
        set(putty_arch x86)
    endif()
    add_custom_command(TARGET serialctl-telnet POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_CURRENT_SOURCE_DIR}/../../third_party/putty/prebuilt/${putty_arch}/plink.exe"
            "$<TARGET_FILE_DIR:serialctl-telnet>/plink.exe" VERBATIM)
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
    add_executable(qt_notebook_test NotebookTest.cpp)
    target_link_libraries(qt_notebook_test PRIVATE qt_notebook)
    if(MSVC)
        target_compile_options(qt_notebook_test PRIVATE /utf-8)
    endif()
    add_test(NAME qt_notebook_io COMMAND qt_notebook_test)
    set_tests_properties(qt_notebook_io PROPERTIES TIMEOUT 90)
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
