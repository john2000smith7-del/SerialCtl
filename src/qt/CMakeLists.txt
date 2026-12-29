cmake_minimum_required(VERSION 3.20)
project(SerialCtlQt LANGUAGES CXX)

find_package(Qt5 5.15 REQUIRED COMPONENTS Core Gui Qml Quick Widgets Network)
option(SERIALCTL_QT_STATIC_EXPERIMENT "Build the Windows Qt application with a static Qt 5.15 SDK" OFF)
if(SERIALCTL_QT_STATIC_EXPERIMENT)
    get_target_property(qt_core_kind Qt5::Core TYPE)
    if(NOT WIN32 OR NOT MSVC OR NOT qt_core_kind STREQUAL "STATIC_LIBRARY")
        message(FATAL_ERROR "The Qt static experiment requires Windows MSVC and a static Qt SDK")
    endif()
    find_package(Qt5QmlImportScanner REQUIRED)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

set(SERIALCTL_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/..")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/../../VERSION")
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/../../VERSION" qt_version REGEX "^CPP_VERSION=")
string(REPLACE "CPP_VERSION=" "" qt_version "${qt_version}")
string(REGEX REPLACE "^V" "" SERIALCTL_SEMVER "${qt_version}")
set(SERIALCTL_FILE_VERSION_DOTTED "${SERIALCTL_SEMVER}.0")
string(REPLACE "." "," SERIALCTL_FILE_VERSION_COMMA "${SERIALCTL_FILE_VERSION_DOTTED}")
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

add_library(qt_sessions STATIC AuditStore.cpp AuditStore.h LocalInterfaces.cpp LocalInterfaces.h SerialSharing.cpp SerialSharing.h ContinuousLog.cpp ContinuousLog.h TerminalSession.cpp TerminalSession.h SessionList.cpp SessionList.h
    "${SERIALCTL_SOURCE_DIR}/terminal/TerminalModel.cpp")
target_include_directories(qt_sessions PUBLIC "${SERIALCTL_SOURCE_DIR}/terminal")
target_link_libraries(qt_sessions PUBLIC Qt5::Core Qt5::Network)
if(WIN32)
    target_link_libraries(qt_sessions PRIVATE ws2_32 crypt32)
endif()
if(MSVC)
    target_compile_options(qt_sessions PRIVATE /utf-8)
endif()

qt5_add_big_resources(pet_resources Pets.qrc)
add_executable(serialctl-qt ${pet_resources} RoundedBox.h NotebookHighlighter.h AiMarkdown.h ../ai/AiReplyMarkup.cpp WorkspacePractices.h GitChanges.h McpController.h PetController.h AiDirectories.h AiWorkspace.h AiRecent.h AiImages.h AiTerminal.h AiVault.h AiController.h AiCards.h BoardController.h PowerController.h TftpController.h Main.cpp TerminalShortcuts.h SftpDialogs.h TerminalView.cpp TerminalView.h Resources.qrc)
target_link_libraries(serialctl-qt PRIVATE qt_sessions qt_notebook Qt5::Core Qt5::Gui Qt5::Qml Qt5::Quick)
target_compile_definitions(serialctl-qt PRIVATE SERIALCTL_APP_VERSION="${qt_version}")

if(WIN32)
    if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
        message(FATAL_ERROR "SerialCtl Qt supports Windows x64 only")
    endif()
    if(MSVC)
        set(qt_thunks_package "${CMAKE_CURRENT_SOURCE_DIR}/../../third_party/yy-thunks/yy-thunks.1.2.1.nupkg")
        set(qt_thunks_dir "${CMAKE_CURRENT_BINARY_DIR}/_deps/yy-thunks")
        set(qt_thunks_object "${qt_thunks_dir}/build/native/objs/x64/YY_Thunks_for_Win7.obj")
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${qt_thunks_package}")
        file(SHA256 "${qt_thunks_package}" qt_thunks_hash)
        if(NOT qt_thunks_hash STREQUAL "d2c91d654effe564a4d6f976da6e501f672692e74468ecbca774e47e27d2b468")
            message(FATAL_ERROR "Bundled YY-Thunks package failed SHA-256 verification")
        endif()
        file(MAKE_DIRECTORY "${qt_thunks_dir}")
        file(ARCHIVE_EXTRACT INPUT "${qt_thunks_package}" DESTINATION "${qt_thunks_dir}")
        if(NOT EXISTS "${qt_thunks_object}")
            message(FATAL_ERROR "Bundled YY-Thunks x64 Win7 object is missing")
        endif()
        set_source_files_properties("${qt_thunks_object}" PROPERTIES EXTERNAL_OBJECT TRUE)
    endif()
    function(qt_configure_native_host target)
        target_compile_definitions(${target} PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX
            WINVER=0x0601 _WIN32_WINNT=0x0601 NTDDI_VERSION=0x06010000)
        if(MSVC)
            set_property(TARGET ${target} PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
            target_sources(${target} PRIVATE "${qt_thunks_object}")
            target_compile_options(${target} PRIVATE /utf-8)
            target_link_options(${target} PRIVATE "/SUBSYSTEM:CONSOLE,6.01")
        endif()
    endfunction()
    set_target_properties(serialctl-qt PROPERTIES WIN32_EXECUTABLE ON)
    target_compile_definitions(serialctl-qt PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0601)
    if(SERIALCTL_QT_STATIC_EXPERIMENT)
        target_sources(serialctl-qt PRIVATE "${qt_thunks_object}")
        target_link_options(serialctl-qt PRIVATE "/SUBSYSTEM:WINDOWS,6.01")
        qt5_import_plugins(serialctl-qt INCLUDE Qt5::QWindowsIntegrationPlugin Qt5::QOffscreenIntegrationPlugin
            EXCLUDE_BY_TYPE scenegraph)
        qt5_import_qml_plugins(serialctl-qt PATH_TO_SCAN "${CMAKE_CURRENT_SOURCE_DIR}/qml")
        enable_language(C)
        enable_language(RC)
        option(SERIALCTL_QT_OFFLINE_VOICE_ENABLED "Embed offline Whisper voice model in static Qt build" OFF)
        target_compile_definitions(serialctl-qt PRIVATE UNICODE _UNICODE)
        target_link_libraries(serialctl-qt PRIVATE ole32 shell32)
        if(SERIALCTL_QT_OFFLINE_VOICE_ENABLED)
            include(OfflineVoice.cmake)
            qt_enable_offline_voice(serialctl-qt)
        endif()
    endif()
    enable_language(RC)
    set(SERIALCTL_MANIFEST_PATH "${CMAKE_CURRENT_BINARY_DIR}/app.manifest")
    configure_file("${SERIALCTL_SOURCE_DIR}/app/app.manifest.in" "${SERIALCTL_MANIFEST_PATH}" @ONLY)
    configure_file(WindowIcon.rc.in "${CMAKE_CURRENT_BINARY_DIR}/WindowIcon.rc" @ONLY)
    target_sources(serialctl-qt PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/WindowIcon.rc")
    set_property(SOURCE "${CMAKE_CURRENT_BINARY_DIR}/WindowIcon.rc" APPEND PROPERTY OBJECT_DEPENDS
        "${SERIALCTL_MANIFEST_PATH};${SERIALCTL_SOURCE_DIR}/app/assets/serialctl.ico;${SERIALCTL_SOURCE_DIR}/app/assets/serialctl-light.ico")
    if(MSVC)
        target_link_options(serialctl-qt PRIVATE /MANIFEST:NO)
    endif()
    set(SERIALCTL_TFTP32_BIN "${CMAKE_CURRENT_SOURCE_DIR}/../../third_party/tftpd32/tftp32.exe")
    if(NOT EXISTS "${SERIALCTL_TFTP32_BIN}")
        message(FATAL_ERROR "Bundled Tftpd32 binary is missing: ${SERIALCTL_TFTP32_BIN}")
    endif()
    file(SHA256 "${SERIALCTL_TFTP32_BIN}" SERIALCTL_TFTP32_HASH)
    if(NOT SERIALCTL_TFTP32_HASH STREQUAL "2c9263e39f60c81a721b9fc7af2cba2f6e0eaae8abf22e8d0734f207a61a2dc4")
        message(FATAL_ERROR "Bundled Tftpd32 binary failed SHA-256 verification")
    endif()
    file(TO_CMAKE_PATH "${SERIALCTL_TFTP32_BIN}" SERIALCTL_TFTP32_PATH)
    configure_file("${SERIALCTL_SOURCE_DIR}/app/tftp32.rc.in"
                   "${CMAKE_CURRENT_BINARY_DIR}/tftp32.rc" @ONLY)
    set(qt_terminal_host_sources
        McpHost.h ../mcp/McpDispatcher.cpp ../mcp/McpProtocol.cpp ../mcp/McpHttpServer.cpp
        BoardEndpoint.h DeviceEndpoint.h ../ai/AiDeviceBridge.cpp ../terminal/TerminalModel.cpp ../power/PowerService.cpp ../logging/OperationAuditLogger.cpp
        KeywordEndpoint.h ../power/PowerKeywordRun.cpp
        TftpHost.h ../tftp/TftpServer.cpp ../tftp/TftpFileSource.cpp "${CMAKE_CURRENT_BINARY_DIR}/tftp32.rc"
        ../sftp/SftpClient.cpp ../sftp/SftpModel.cpp ../sftp/SftpController.cpp
        TelnetHost.cpp RawTrace.h TextOptions.h LogHost.h ../logging/SessionLogger.cpp SftpBridge.h SshVault.h NotebookRun.h SessionProtocol.h CmdInput.h
        TransferBridge.h ../xfer/TransferController.cpp ../xfer/XferEngine.cpp
        ../connections/SerialConnection.cpp ../connections/SerialDevice.cpp ../connections/SerialPorts.cpp
        ../connections/CmdConnection.cpp ../connections/CmdConsoleBridge.cpp
        SerialShareHost.h ../network/SessionService.cpp ../network/ApiServer.cpp
        ../connections/SharedSerialConnection.cpp ../connections/TestHelperSerial.cpp ../connections/NetworkConnect.cpp
        ../network/GatewayClient.cpp ../network/WebSocket.cpp
        ../app/CommandMacroController.cpp ../app/CommandDocument.cpp
        ../connections/PlinkConnection.cpp ../connections/QueuedConnection.cpp ../connections/PuttyHostKey.cpp
        ../connections/PasswordPipe.cpp ../connections/ChildProcess.cpp ../xfer/TransferProtocol.cpp
    )
    add_executable(serialctl-telnet ${qt_terminal_host_sources})
    set_target_properties(serialctl-telnet PROPERTIES AUTOMOC OFF)
    target_include_directories(serialctl-telnet PRIVATE ../ai ../mcp ../power ../tftp ../logging ../sftp ../app ../network ../../third_party/json "${SERIALCTL_SOURCE_DIR}/terminal"
        "${SERIALCTL_SOURCE_DIR}/connections"
        "${SERIALCTL_SOURCE_DIR}/platform"
        "${SERIALCTL_SOURCE_DIR}/xfer"
    )
    target_compile_definitions(serialctl-telnet PRIVATE SERIALCTL_APP_VERSION="${qt_version}")
    qt_configure_native_host(serialctl-telnet)
    target_link_libraries(serialctl-telnet PRIVATE ws2_32 shell32 advapi32 ole32 setupapi crypt32)
    add_custom_command(TARGET serialctl-telnet POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_CURRENT_SOURCE_DIR}/../../third_party/putty/prebuilt/x64/plink.exe"
            "$<TARGET_FILE_DIR:serialctl-telnet>/plink.exe"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_CURRENT_SOURCE_DIR}/../../third_party/putty/prebuilt/x64/psftp.exe"
            "$<TARGET_FILE_DIR:serialctl-telnet>/psftp.exe" VERBATIM)
    set(power_sources PowerHost.cpp BoardBridge.h BoardWire.h ../app/BoardSmokeTest.cpp ../update/UpdateManifest.cpp
        ../connections/QueuedConnection.cpp ../connections/PasswordPipe.cpp ../connections/PuttyHostKey.cpp
        ../sftp/SftpClient.cpp ../sftp/SftpModel.cpp ../tftp/TftpFileSource.cpp ../tftp/TftpServer.cpp
        "${CMAKE_CURRENT_BINARY_DIR}/tftp32.rc"
        ../power/PowerService.cpp ../power/RemotePowerClient.cpp ../power/PowerKeywordRun.cpp
        ../logging/SessionLogger.cpp ../logging/OperationAuditLogger.cpp
        ../network/GatewayClient.cpp ../network/WebSocket.cpp ../network/ApiServer.cpp
        ../connections/NetworkConnect.cpp ../connections/ChildProcess.cpp)
    function(add_power_host target)
        if(target STREQUAL "serialctl-board-fixture")
            list(REMOVE_ITEM power_sources ../sftp/SftpClient.cpp ../sftp/SftpModel.cpp
                ../tftp/TftpFileSource.cpp ../tftp/TftpServer.cpp "${CMAKE_CURRENT_BINARY_DIR}/tftp32.rc")
            list(APPEND power_sources BoardFixture.cpp)
        endif()
        add_executable(${target} ${power_sources})
        set_target_properties(${target} PROPERTIES AUTOMOC OFF)
        target_include_directories(${target} PRIVATE ../sftp ../tftp ../update ../power ../logging ../network ../platform
            ../connections ../terminal ../app ../../third_party/json)
        qt_configure_native_host(${target})
        target_link_libraries(${target} PRIVATE ws2_32 shell32 advapi32 ole32 crypt32)
    endfunction()
    add_power_host(serialctl-power)
    set(qt_ai_host_sources AiHost.cpp RemoteAttachments.h LocalAttachments.h ../ai/AiAttachment.cpp ../ai/LocalWorkspace.cpp ../ai/CodexClient.cpp ../ai/GatewayAiClient.cpp
        ../mcp/McpProtocol.cpp ../connections/PasswordPipe.cpp ../connections/PuttyHostKey.cpp ../connections/ChildProcess.cpp)
    add_executable(serialctl-ai ${qt_ai_host_sources})
    set_target_properties(serialctl-ai PROPERTIES AUTOMOC OFF)
    target_include_directories(serialctl-ai PRIVATE ../ai ../mcp ../platform ../connections ../app ../../third_party/json)
    target_compile_definitions(serialctl-ai PRIVATE SERIALCTL_QT_AI_HOST=1)
    qt_configure_native_host(serialctl-ai)
    target_link_libraries(serialctl-ai PRIVATE gdiplus winhttp ws2_32 advapi32 ole32 crypt32 shell32)
    if(SERIALCTL_QT_STATIC_EXPERIMENT)
        set(qt_embedded_host_sources ${qt_ai_host_sources} ${power_sources} ${qt_terminal_host_sources})
        list(REMOVE_DUPLICATES qt_embedded_host_sources)
        list(REMOVE_ITEM qt_embedded_host_sources ../terminal/TerminalModel.cpp ../app/CommandDocument.cpp)
        list(APPEND qt_embedded_host_sources StartupUpdate.cpp StartupUpdate.h ../update/UpdateInstaller.cpp
            ../update/UpdateClient.cpp ../update/UpdateArchive.cpp ../update/UpdateInflate.cpp)
        target_sources(serialctl-qt PRIVATE ${qt_embedded_host_sources})
        target_include_directories(serialctl-qt PRIVATE ../ai ../mcp ../sftp ../tftp ../update ../power ../logging
            ../network ../platform ../connections ../terminal ../app ../xfer ../../third_party/json)
        target_compile_definitions(serialctl-qt PRIVATE SERIALCTL_QT_AI_HOST=1 SERIALCTL_QT_EMBEDDED_AI_HOST=1 SERIALCTL_QT_EMBEDDED_POWER_HOST=1
            SERIALCTL_QT_EMBEDDED_TERMINAL_HOST=1)
        target_link_libraries(serialctl-qt PRIVATE gdiplus winhttp ws2_32 advapi32 ole32 crypt32 shell32 setupapi)
    else()
        target_sources(serialctl-qt PRIVATE ../mcp/McpProtocol.cpp)
        target_include_directories(serialctl-qt PRIVATE ../ai ../mcp ../../third_party/json)
        add_dependencies(serialctl-qt serialctl-ai serialctl-power)
        target_link_libraries(serialctl-qt PRIVATE advapi32 crypt32)
    endif()
    add_dependencies(serialctl-qt serialctl-telnet)
    if(MSVC)
        find_program(qt_powershell NAMES powershell.exe pwsh.exe REQUIRED)
        set(qt_native_verifier "${CMAKE_CURRENT_SOURCE_DIR}/../../tools/verify_win7_binary.ps1")
        add_custom_target(qt_check_native_hosts
            COMMAND "${qt_powershell}" -NoProfile -NonInteractive -ExecutionPolicy Bypass -File
                "${CMAKE_CURRENT_SOURCE_DIR}/VerifyNativeHosts.ps1"
                -Directory "$<TARGET_FILE_DIR:serialctl-telnet>" -Verifier "${qt_native_verifier}"
            DEPENDS serialctl-telnet serialctl-power serialctl-ai
            VERBATIM)
        if(SERIALCTL_QT_STATIC_EXPERIMENT)
            add_custom_target(qt_check_static_gui
                COMMAND "${qt_powershell}" -NoProfile -NonInteractive -ExecutionPolicy Bypass -File
                    "${CMAKE_CURRENT_SOURCE_DIR}/VerifyNativeHosts.ps1"
                    -Directory "$<TARGET_FILE_DIR:serialctl-qt>" -Verifier "${qt_native_verifier}" -StaticGui
                    -ExpectedProductVersion "${SERIALCTL_FILE_VERSION_DOTTED}"
                DEPENDS serialctl-qt qt_check_native_hosts
                VERBATIM)
            install(FILES "$<TARGET_FILE:serialctl-qt>" DESTINATION . RENAME serialctl.exe COMPONENT Runtime)
            install(FILES
                "${CMAKE_CURRENT_SOURCE_DIR}/../../third_party/putty/prebuilt/x64/plink.exe"
                "${CMAKE_CURRENT_SOURCE_DIR}/../../third_party/putty/prebuilt/x64/psftp.exe"
                DESTINATION . COMPONENT Runtime)
        endif()
    endif()
    find_package(Python3 3.8 QUIET COMPONENTS Interpreter)
    if(Python3_Interpreter_FOUND AND NOT SERIALCTL_QT_STATIC_EXPERIMENT)
        get_target_property(qt_qmake Qt5::qmake IMPORTED_LOCATION)
        get_filename_component(qt_bin "${qt_qmake}" DIRECTORY)
        add_custom_target(qt_candidate
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/QtPackage.py"
                --build "$<TARGET_FILE_DIR:serialctl-qt>"
                --deploy "${qt_bin}/windeployqt.exe"
                --output "${CMAKE_CURRENT_BINARY_DIR}/candidates"
            DEPENDS serialctl-qt
            VERBATIM)
        if(TARGET qt_check_native_hosts)
            add_dependencies(qt_candidate qt_check_native_hosts)
        endif()
    elseif(Python3_Interpreter_FOUND AND SERIALCTL_QT_STATIC_EXPERIMENT)
        add_custom_target(qt_check_static_layout
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/QtPackage.py"
                --check-static-layout "$<TARGET_FILE_DIR:serialctl-qt>" --scratch "${CMAKE_CURRENT_BINARY_DIR}/layout-probe"
            DEPENDS qt_check_static_gui
            VERBATIM)
    endif()
endif()
if(MSVC)
    target_compile_options(serialctl-qt PRIVATE /utf-8)
endif()

option(SERIALCTL_QT_TESTS "Build Qt integration tests" OFF)
if(SERIALCTL_QT_TESTS)
    enable_testing()
    add_test(NAME qt_startup_frame COMMAND serialctl-qt --verify-qt-startup --data-dir "${CMAKE_CURRENT_BINARY_DIR}/startup-smoke-data")
    set_tests_properties(qt_startup_frame PROPERTIES TIMEOUT 25
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QML_DISABLE_DISK_CACHE=1")
    if(WIN32)
        add_compile_definitions(NOMINMAX WIN32_LEAN_AND_MEAN)
    endif()
    if(MSVC)
        add_compile_options($<$<COMPILE_LANGUAGE:CXX>:/utf-8>)
    endif()
    if(WIN32)
        add_executable(qt_ai_legacy_test AiLegacyTest.cpp AiLegacyHistory.h)
        target_include_directories(qt_ai_legacy_test PRIVATE ../ai ../mcp ../platform ../../third_party/json)
        target_compile_definitions(qt_ai_legacy_test PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0601)
        target_link_libraries(qt_ai_legacy_test PRIVATE advapi32)
        add_test(NAME qt_ai_legacy_registry COMMAND qt_ai_legacy_test)
        add_power_host(serialctl-power-sim)
        target_compile_definitions(serialctl-power-sim PRIVATE SERIALCTL_POWER_TESTING)
        if(DEFINED ENV{SERIALCTL_TEST_PASSWORD})
            find_package(Python3 REQUIRED COMPONENTS Interpreter)
            add_test(NAME qt_power_sim COMMAND "${Python3_EXECUTABLE}"
                     "${CMAKE_CURRENT_SOURCE_DIR}/PowerHostProbe.py" "$<TARGET_FILE:serialctl-power-sim>")
            set_tests_properties(qt_power_sim PROPERTIES TIMEOUT 30)
        endif()
    endif()
    add_executable(qt_ai_test AiChatTest.cpp ../mcp/McpProtocol.cpp WorkspacePractices.h AiDirectories.h AiWorkspace.h AiRecent.h AiImages.h AiTerminal.h AiVault.h AiController.h AiCards.h PetController.h)
    target_include_directories(qt_ai_test PRIVATE ../ai ../mcp ../../third_party/json)
    target_link_libraries(qt_ai_test PRIVATE qt_sessions Qt5::Widgets Qt5::Gui Qt5::Network)
    if(WIN32)
        target_link_libraries(qt_ai_test PRIVATE advapi32 crypt32)
    endif()
    if(MSVC)
        target_compile_options(qt_ai_test PRIVATE /utf-8)
    endif()
    if(WIN32)
        add_dependencies(qt_ai_test serialctl-ai serialctl-telnet)
    endif()
    find_package(Python3 QUIET COMPONENTS Interpreter)
    if(Python3_Interpreter_FOUND)
        add_test(NAME qt_embedded_resources COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/QtPackage.py" --check "$<TARGET_FILE:serialctl-qt>")
        set_tests_properties(qt_embedded_resources PROPERTIES TIMEOUT 200)
        if(WIN32)
            add_executable(qt_attachment_fixture AttachmentCliFixture.cpp)
            set_target_properties(qt_attachment_fixture PROPERTIES AUTOMOC OFF
                RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/test-fixtures")
            target_include_directories(qt_attachment_fixture PRIVATE ../../third_party/json)
            target_compile_definitions(qt_attachment_fixture PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0601)
            add_test(NAME qt_local_attachments COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/AttachmentLoopback.py" "$<TARGET_FILE:serialctl-ai>" "$<TARGET_FILE:qt_attachment_fixture>")
            set_tests_properties(qt_local_attachments PROPERTIES TIMEOUT 45)
            if(SERIALCTL_QT_STATIC_EXPERIMENT)
                add_test(NAME qt_embedded_ai_worker COMMAND "${Python3_EXECUTABLE}"
                    "${CMAKE_CURRENT_SOURCE_DIR}/AttachmentLoopback.py" "$<TARGET_FILE:serialctl-qt>"
                    "$<TARGET_FILE:qt_attachment_fixture>" --embedded)
                set_tests_properties(qt_embedded_ai_worker PROPERTIES TIMEOUT 55 LABELS "tier:integration;mod:ai")
                add_test(NAME qt_embedded_power_worker COMMAND "${Python3_EXECUTABLE}"
                    "${CMAKE_CURRENT_SOURCE_DIR}/EmbeddedPowerProbe.py" "$<TARGET_FILE:serialctl-qt>")
                set_tests_properties(qt_embedded_power_worker PROPERTIES TIMEOUT 35 LABELS "tier:integration;mod:power")
            endif()
            add_test(NAME qt_acp_loopback COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/AcpLoopback.py" "$<TARGET_FILE:qt_ai_test>"
                "$<TARGET_FILE:serialctl-ai>" "$<TARGET_FILE:qt_attachment_fixture>")
            set_tests_properties(qt_acp_loopback PROPERTIES TIMEOUT 65 LABELS "tier:integration;mod:ai")
            add_executable(qt_board_fake_plink ../../tests/integration/AiFakePlink.cpp ../mcp/McpProtocol.cpp)
            set_target_properties(qt_board_fake_plink PROPERTIES AUTOMOC OFF
                RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/test-fixtures")
            target_include_directories(qt_board_fake_plink PRIVATE ../ai ../mcp ../platform ../app ../connections ../../third_party/json)
            target_compile_definitions(qt_board_fake_plink PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0601)
            if(MSVC)
                target_compile_options(qt_board_fake_plink PRIVATE /utf-8)
            elseif(MINGW)
                target_link_options(qt_board_fake_plink PRIVATE -municode)
            endif()
            add_test(NAME qt_remote_attachments COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/RemoteAttachmentLoopback.py" "$<TARGET_FILE:qt_ai_test>"
                "$<TARGET_FILE:serialctl-ai>" "$<TARGET_FILE:qt_board_fake_plink>")
            set_tests_properties(qt_remote_attachments PROPERTIES TIMEOUT 65)
            add_test(NAME qt_board_loopback COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/BoardLoopback.py" "$<TARGET_FILE:serialctl-ai>"
                "$<TARGET_FILE:serialctl-power>" "$<TARGET_FILE:qt_board_fake_plink>")
            set_tests_properties(qt_board_loopback PROPERTIES TIMEOUT 70)
        endif()
        add_test(NAME qt_ai_loopback COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/AiLoopback.py" "$<TARGET_FILE:qt_ai_test>")
        set_tests_properties(qt_ai_loopback PROPERTIES TIMEOUT 60)
        add_test(NAME qt_ai_cards_loopback COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/AiLoopback.py" "$<TARGET_FILE:qt_ai_test>" --cards)
        set_tests_properties(qt_ai_cards_loopback PROPERTIES TIMEOUT 60)
    endif()
    add_executable(qt_pet_test PetTest.cpp PetController.h ${pet_resources})
    target_link_libraries(qt_pet_test PRIVATE Qt5::Gui)
    if(MSVC)
        target_compile_options(qt_pet_test PRIVATE /utf-8)
    endif()
    add_test(NAME qt_pet_atlases COMMAND qt_pet_test)
    add_executable(qt_power_rules_test PowerRulesFileTest.cpp)
    target_link_libraries(qt_power_rules_test PRIVATE Qt5::Core)
    add_test(NAME qt_power_rules COMMAND qt_power_rules_test)
    add_executable(qt_board_flow_test BoardFlowTest.cpp BoardController.h PowerController.h TftpController.h)
    target_compile_definitions(qt_board_flow_test PRIVATE SERIALCTL_QT_BOARD_FIXTURE)
    target_link_libraries(qt_board_flow_test PRIVATE qt_sessions Qt5::Network Qt5::Widgets)
    if(MSVC)
        target_compile_options(qt_board_flow_test PRIVATE /utf-8)
    endif()
    if(WIN32)
        add_power_host(serialctl-board-fixture)
        target_compile_definitions(serialctl-board-fixture PRIVATE SERIALCTL_QT_BOARD_FIXTURE SERIALCTL_POWER_TESTING)
        add_dependencies(qt_board_flow_test serialctl-board-fixture serialctl-telnet)
        if(DEFINED ENV{SERIALCTL_TEST_PASSWORD} AND Python3_Interpreter_FOUND)
            execute_process(COMMAND "${Python3_EXECUTABLE}" -c "import websockets.asyncio.server"
                RESULT_VARIABLE have_websockets ERROR_QUIET)
            if(have_websockets EQUAL 0)
                add_test(NAME qt_board_flow COMMAND "${Python3_EXECUTABLE}"
                    "${CMAKE_CURRENT_SOURCE_DIR}/BoardLoopback.py" "$<TARGET_FILE:serialctl-ai>"
                    "$<TARGET_FILE:serialctl-power>" "$<TARGET_FILE:qt_board_fake_plink>"
                    "$<TARGET_FILE:serialctl-telnet>" "$<TARGET_FILE:serialctl-board-fixture>"
                    "$<TARGET_FILE:qt_board_flow_test>")
                set_tests_properties(qt_board_flow PROPERTIES TIMEOUT 165 RUN_SERIAL TRUE)
            endif()
        endif()
    endif()
    add_executable(qt_power_binding_test PowerBindingTest.cpp PowerController.h)
    target_compile_definitions(qt_power_binding_test PRIVATE SERIALCTL_QT_POWER_SIM)
    target_link_libraries(qt_power_binding_test PRIVATE qt_sessions Qt5::Network Qt5::Widgets)
    if(WIN32)
        add_dependencies(qt_power_binding_test serialctl-power-sim serialctl-telnet)
    endif()
    if(MSVC)
        target_compile_options(qt_power_binding_test PRIVATE /utf-8)
    endif()
    if(DEFINED ENV{SERIALCTL_TEST_PASSWORD})
        add_test(NAME qt_power_binding COMMAND qt_power_binding_test)
        set_tests_properties(qt_power_binding PROPERTIES TIMEOUT 60)
    endif()
    add_test(NAME qt_power_card_offline COMMAND qt_power_binding_test --card-offline)
    add_executable(qt_shortcuts_test TerminalShortcutsTest.cpp TerminalShortcuts.h)
    target_link_libraries(qt_shortcuts_test PRIVATE Qt5::Gui)
    add_test(NAME qt_terminal_shortcuts COMMAND qt_shortcuts_test)
    add_executable(qt_terminal_view_test TerminalViewTest.cpp TerminalView.cpp TerminalView.h TerminalShortcuts.h RegisterCard.h)
    target_link_libraries(qt_terminal_view_test PRIVATE qt_sessions Qt5::Quick Qt5::Widgets)
    if(SERIALCTL_QT_STATIC_EXPERIMENT)
        qt5_import_plugins(qt_terminal_view_test INCLUDE Qt5::QOffscreenIntegrationPlugin EXCLUDE_BY_TYPE scenegraph)
    endif()
    if(MSVC)
        target_compile_options(qt_terminal_view_test PRIVATE /utf-8)
    endif()
    add_test(NAME qt_terminal_view COMMAND qt_terminal_view_test)
    set_tests_properties(qt_terminal_view PROPERTIES TIMEOUT 30)
    if(WIN32)
        add_executable(qt_decoder_test DecoderTest.cpp ../xfer/TransferProtocol.cpp)
        set_target_properties(qt_decoder_test PROPERTIES AUTOMOC OFF)
        target_include_directories(qt_decoder_test PRIVATE ../terminal ../platform ../xfer ../connections)
        target_compile_definitions(qt_decoder_test PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0601)
        if(MSVC)
            target_compile_options(qt_decoder_test PRIVATE /utf-8)
        endif()
        add_test(NAME qt_decoder_auto COMMAND qt_decoder_test)
        add_executable(qt_ssh_vault_test SshVaultTest.cpp)
        target_include_directories(qt_ssh_vault_test PRIVATE ../platform ../../third_party/json)
        target_compile_definitions(qt_ssh_vault_test PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0601)
        target_link_libraries(qt_ssh_vault_test PRIVATE advapi32 crypt32)
        if(MSVC)
            target_compile_options(qt_ssh_vault_test PRIVATE /utf-8)
        endif()
        add_test(NAME qt_ssh_vault COMMAND qt_ssh_vault_test)
        add_executable(qt_ai_vault_test AiVaultTest.cpp AiVault.h)
        target_compile_definitions(qt_ai_vault_test PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0601)
        target_link_libraries(qt_ai_vault_test PRIVATE Qt5::Core advapi32 crypt32)
        if(MSVC)
            target_compile_options(qt_ai_vault_test PRIVATE /utf-8)
        endif()
        add_test(NAME qt_ai_vault COMMAND qt_ai_vault_test)
    endif()
    add_executable(qt_notebook_test NotebookTest.cpp)
    target_link_libraries(qt_notebook_test PRIVATE qt_notebook)
    if(MSVC)
        target_compile_options(qt_notebook_test PRIVATE /utf-8)
    endif()
    add_test(NAME qt_notebook_io COMMAND qt_notebook_test)
    set_tests_properties(qt_notebook_io PROPERTIES TIMEOUT 90)
    add_executable(qt_session_test SessionTest.cpp)
    add_executable(qt_session_list_test SessionListTest.cpp)
    add_executable(qt_tftp_directory_test TftpDirectoryTest.cpp TftpController.h)
    target_link_libraries(qt_tftp_directory_test PRIVATE Qt5::Widgets)
    if(MSVC)
        target_compile_options(qt_tftp_directory_test PRIVATE /utf-8)
    endif()
    add_test(NAME qt_tftp_directory COMMAND qt_tftp_directory_test)
    set_tests_properties(qt_tftp_directory PROPERTIES TIMEOUT 60)
    add_executable(qt_practices_test WorkspacePracticesTest.cpp WorkspacePractices.h)
    target_link_libraries(qt_practices_test PRIVATE Qt5::Widgets)
    if(WIN32)
        add_dependencies(qt_practices_test serialctl-ai)
    endif()
    if(MSVC)
        target_compile_options(qt_practices_test PRIVATE /utf-8)
    endif()
    add_test(NAME qt_workspace_practices COMMAND qt_practices_test)
    set_tests_properties(qt_workspace_practices PROPERTIES TIMEOUT 150 SKIP_RETURN_CODE 77 RUN_SERIAL TRUE)
    find_program(QT_TEST_GIT git)
    if(QT_TEST_GIT)
        add_executable(qt_git_test GitChangesTest.cpp GitChanges.h)
        target_link_libraries(qt_git_test PRIVATE Qt5::Core)
        if(WIN32)
            add_dependencies(qt_git_test serialctl-ai)
        endif()
        if(MSVC)
            target_compile_options(qt_git_test PRIVATE /utf-8)
        endif()
        add_test(NAME qt_git_changes COMMAND qt_git_test)
        set_tests_properties(qt_git_changes PROPERTIES TIMEOUT 120 SKIP_RETURN_CODE 77 RUN_SERIAL TRUE)
    endif()
    add_executable(qt_mcp_test McpTest.cpp McpController.h)
    target_include_directories(qt_mcp_test PRIVATE ../mcp ../../third_party/json)
    add_test(NAME qt_mcp_loopback COMMAND qt_mcp_test)
    set_tests_properties(qt_mcp_loopback PROPERTIES TIMEOUT 60 RUN_SERIAL TRUE)
    if(MSVC)
        target_compile_options(qt_mcp_test PRIVATE /utf-8)
    endif()
    add_executable(qt_audit_test AuditTest.cpp)
    add_test(NAME qt_operation_audit COMMAND qt_audit_test)
    set_tests_properties(qt_operation_audit PROPERTIES TIMEOUT 45 RUN_SERIAL TRUE)
    add_executable(qt_diagnostics_test DiagnosticsTest.cpp)
    add_test(NAME qt_network_diagnostics COMMAND qt_diagnostics_test)
    set_tests_properties(qt_network_diagnostics PROPERTIES TIMEOUT 45 RUN_SERIAL TRUE)
    foreach(target IN ITEMS qt_mcp_test qt_audit_test qt_session_test qt_session_list_test qt_diagnostics_test qt_tftp_directory_test)
        target_link_libraries(${target} PRIVATE qt_sessions Qt5::Network)
        if(WIN32)
            add_dependencies(${target} serialctl-telnet)
        endif()
    endforeach()
    if(MSVC)
        target_compile_options(qt_session_test PRIVATE /utf-8)
        target_compile_options(qt_session_list_test PRIVATE /utf-8)
    endif()
    add_test(NAME qt_telnet_loopback COMMAND qt_session_test)
    add_test(NAME qt_session_list COMMAND qt_session_list_test)
    set_tests_properties(qt_telnet_loopback qt_session_list PROPERTIES TIMEOUT 60)
    if(SERIALCTL_QT_STATIC_EXPERIMENT AND Python3_Interpreter_FOUND)
        add_test(NAME qt_embedded_terminal_worker COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/EmbeddedTerminalProbe.py" "$<TARGET_FILE:serialctl-qt>"
            "$<TARGET_FILE:qt_session_test>" "$<TARGET_FILE:qt_session_list_test>"
            "$<TARGET_FILE:qt_tftp_directory_test>" "$<TARGET_FILE:qt_mcp_test>")
        set_tests_properties(qt_embedded_terminal_worker PROPERTIES TIMEOUT 100 RUN_SERIAL TRUE
            LABELS "tier:integration;mod:terminal")
    endif()
    if(SERIALCTL_QT_STATIC_EXPERIMENT)
        add_executable(update_installer_test ../../tests/integration/UpdateInstallerTest.cpp
            ../update/UpdateInstaller.cpp ../update/UpdateManifest.cpp)
        set_target_properties(update_installer_test PROPERTIES AUTOMOC OFF)
        qt_configure_native_host(update_installer_test)
        target_compile_definitions(update_installer_test PRIVATE SERIALCTL_UPDATE_TESTING)
        target_include_directories(update_installer_test PRIVATE ../update ../platform ../../third_party/json)
        target_link_libraries(update_installer_test PRIVATE advapi32 shell32 user32)
        add_test(NAME qt_update_health COMMAND update_installer_test --qt-replacement
            "$<TARGET_FILE:serialctl-qt>" "${qt_version}")
        set_tests_properties(qt_update_health PROPERTIES TIMEOUT 120 RUN_SERIAL TRUE
            LABELS "tier:desktop_full;mod:update")
        if(Python3_Interpreter_FOUND)
            add_test(NAME qt_update_startup_check COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/StartupUpdateProbe.py" "$<TARGET_FILE:serialctl-qt>")
            set_tests_properties(qt_update_startup_check PROPERTIES TIMEOUT 40 RUN_SERIAL TRUE
                LABELS "tier:desktop_full;mod:update")
        endif()
        add_executable(qt_update_periodic_test StartupUpdateTest.cpp StartupUpdate.cpp StartupUpdate.h
            ../update/UpdateInstaller.cpp ../update/UpdateClient.cpp ../update/UpdateManifest.cpp
            ../update/UpdateArchive.cpp ../update/UpdateInflate.cpp)
        qt5_import_plugins(qt_update_periodic_test INCLUDE Qt5::QOffscreenIntegrationPlugin EXCLUDE_BY_TYPE scenegraph)
        target_include_directories(qt_update_periodic_test PRIVATE ../update ../platform ../../third_party/json)
        target_compile_definitions(qt_update_periodic_test PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0601)
        target_link_libraries(qt_update_periodic_test PRIVATE Qt5::Widgets Qt5::Network winhttp advapi32 crypt32 shell32 user32)
        if(MSVC)
            target_compile_options(qt_update_periodic_test PRIVATE /utf-8)
        endif()
        add_test(NAME qt_update_periodic_check COMMAND qt_update_periodic_test)
        set_tests_properties(qt_update_periodic_check PROPERTIES TIMEOUT 30 RUN_SERIAL TRUE
            ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
            LABELS "tier:integration;mod:update")
    endif()
endif()
