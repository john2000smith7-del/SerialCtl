cmake_minimum_required(VERSION 3.20)

if(NOT WIN32)
    message(FATAL_ERROR "SerialCtl is a native Windows application")
endif()

set(SERIALCTL_VERSION_FILE "${CMAKE_CURRENT_SOURCE_DIR}/VERSION")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${SERIALCTL_VERSION_FILE}")
file(STRINGS "${SERIALCTL_VERSION_FILE}" SERIALCTL_VERSION_LINES ENCODING UTF-8)

list(LENGTH SERIALCTL_VERSION_LINES SERIALCTL_VERSION_LINE_COUNT)
if(NOT SERIALCTL_VERSION_LINE_COUNT EQUAL 2)
    message(FATAL_ERROR "VERSION must contain PROJECT_VERSION and CPP_VERSION")
endif()

function(read_serialctl_version VERSION_KEY OUTPUT_VARIABLE)
    set(MATCHED_VERSIONS "")
    foreach(VERSION_LINE IN LISTS SERIALCTL_VERSION_LINES)
        if(VERSION_LINE MATCHES "^${VERSION_KEY}=(V[0-9]+\\.[0-9]+\\.[0-9]+)$")
            list(APPEND MATCHED_VERSIONS "${CMAKE_MATCH_1}")
        endif()
    endforeach()
    list(LENGTH MATCHED_VERSIONS MATCHED_VERSION_COUNT)
    if(NOT MATCHED_VERSION_COUNT EQUAL 1)
        message(FATAL_ERROR "VERSION must contain exactly one valid ${VERSION_KEY} record")
    endif()
    list(GET MATCHED_VERSIONS 0 MATCHED_VERSION)
    set("${OUTPUT_VARIABLE}" "${MATCHED_VERSION}" PARENT_SCOPE)
endfunction()

read_serialctl_version(PROJECT_VERSION SERIALCTL_PROJECT_VERSION)
read_serialctl_version(CPP_VERSION SERIALCTL_CPP_VERSION)
if(NOT SERIALCTL_PROJECT_VERSION STREQUAL SERIALCTL_CPP_VERSION)
    message(FATAL_ERROR "SerialCtl PROJECT_VERSION and CPP_VERSION must match")
endif()

string(REGEX REPLACE "^V" "" SERIALCTL_SEMVER "${SERIALCTL_CPP_VERSION}")
project(SerialCtl VERSION "${SERIALCTL_SEMVER}" LANGUAGES C CXX RC)

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
option(SERIALCTL_CROSS_SMOKE "Test-only MinGW cross build (not a verified MSVC release)" OFF)
if(SERIALCTL_CROSS_SMOKE)
    if(MSVC OR NOT CMAKE_CROSSCOMPILING)
        message(FATAL_ERROR "SERIALCTL_CROSS_SMOKE is only for isolated MinGW cross-platform validation")
    endif()
    message(WARNING "Cross smoke only: MSVC ABI thunks cannot link to MinGW; do not package or publish this build")
    set(CMAKE_RC_FLAGS "${CMAKE_RC_FLAGS} --codepage=65001")
endif()

set(SERIALCTL_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/src")
set(SERIALCTL_GENERATED_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated")
file(MAKE_DIRECTORY "${SERIALCTL_GENERATED_DIR}")

file(TO_CMAKE_PATH "${SERIALCTL_GENERATED_DIR}/app.manifest" SERIALCTL_MANIFEST_PATH)
file(TO_CMAKE_PATH "${SERIALCTL_SOURCE_DIR}/app/assets/serialctl.ico" SERIALCTL_ICON_PATH)
file(TO_CMAKE_PATH "${SERIALCTL_SOURCE_DIR}/app/assets/serialctl-light.ico" SERIALCTL_LIGHT_ICON_PATH)
file(TO_CMAKE_PATH "${SERIALCTL_SOURCE_DIR}/app/assets/toolbar-black.png" SERIALCTL_TOOLBAR_BLACK_PATH)
file(TO_CMAKE_PATH "${SERIALCTL_SOURCE_DIR}/app/assets/toolbar-white.png" SERIALCTL_TOOLBAR_WHITE_PATH)
file(TO_CMAKE_PATH "${SERIALCTL_SOURCE_DIR}/app/assets/ai-pet.png" SERIALCTL_AI_PET_PATH)
file(TO_CMAKE_PATH "${SERIALCTL_SOURCE_DIR}/app/assets/ai-pet-actions.png" SERIALCTL_AI_PET_ACTIONS_PATH)
file(TO_CMAKE_PATH "${SERIALCTL_SOURCE_DIR}/app/assets/ai-pet-cat.png" SERIALCTL_AI_PET_CAT_PATH)
file(TO_CMAKE_PATH "${SERIALCTL_SOURCE_DIR}/app/assets/ai-pet-whale-v2.png" SERIALCTL_AI_PET_WHALE_V2_PATH)
file(TO_CMAKE_PATH "${SERIALCTL_SOURCE_DIR}/app/assets/ai-pet-lulu-v2.png" SERIALCTL_AI_PET_LULU_V2_PATH)
file(TO_CMAKE_PATH "${SERIALCTL_SOURCE_DIR}/app/assets/ai-pet-kitty-classic.png" SERIALCTL_AI_PET_KITTY_CLASSIC_PATH)
file(TO_CMAKE_PATH "${SERIALCTL_SOURCE_DIR}/app/assets/ai-pet-red-cat.png" SERIALCTL_AI_PET_RED_CAT_PATH)
file(TO_CMAKE_PATH "${SERIALCTL_SOURCE_DIR}/app/assets/christmas-garland.png" SERIALCTL_CHRISTMAS_GARLAND_PATH)
file(TO_CMAKE_PATH "${SERIALCTL_SOURCE_DIR}/app/assets/christmas-holly.png" SERIALCTL_CHRISTMAS_HOLLY_PATH)
file(TO_CMAKE_PATH "${SERIALCTL_SOURCE_DIR}/app/assets/christmas-tree.png" SERIALCTL_CHRISTMAS_TREE_PATH)
foreach(asset surface-fill surface-stroke utility-icons)
    string(REPLACE "-" "_" variable "${asset}")
    string(TOUPPER "${variable}" variable)
    file(TO_CMAKE_PATH "${SERIALCTL_SOURCE_DIR}/app/assets/${asset}.png" SERIALCTL_${variable}_PATH)
endforeach()
configure_file("${SERIALCTL_SOURCE_DIR}/app/ui-assets.rc.in" "${SERIALCTL_GENERATED_DIR}/ui-assets.rc" @ONLY)

set(SERIALCTL_FILE_VERSION_COMMA
    "${PROJECT_VERSION_MAJOR},${PROJECT_VERSION_MINOR},${PROJECT_VERSION_PATCH},0")
set(SERIALCTL_FILE_VERSION_DOTTED
    "${PROJECT_VERSION_MAJOR}.${PROJECT_VERSION_MINOR}.${PROJECT_VERSION_PATCH}.0")

configure_file(
    "${SERIALCTL_SOURCE_DIR}/app/app.manifest.in"
    "${SERIALCTL_GENERATED_DIR}/app.manifest"
    @ONLY
    NEWLINE_STYLE UNIX
)
configure_file(
    "${SERIALCTL_SOURCE_DIR}/app/serialctl.rc.in"
    "${SERIALCTL_GENERATED_DIR}/serialctl.rc"
    @ONLY
    NEWLINE_STYLE CRLF
)

set(YY_THUNKS_PACKAGE
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/yy-thunks/yy-thunks.1.2.1.nupkg")
if(NOT EXISTS "${YY_THUNKS_PACKAGE}")
    message(FATAL_ERROR "YY-Thunks package is missing: ${YY_THUNKS_PACKAGE}")
endif()

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "SerialCtl release supports x64 only")
endif()
set(SERIALCTL_ARCH "x64")
set(PUTTY_ARCH_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/putty/prebuilt/x64")

set(YY_THUNKS_EXTRACT_DIR "${CMAKE_CURRENT_BINARY_DIR}/_deps/yy-thunks")
set(YY_THUNKS_OBJECT
    "${YY_THUNKS_EXTRACT_DIR}/build/native/objs/${SERIALCTL_ARCH}/YY_Thunks_for_Win7.obj")
if(NOT EXISTS "${YY_THUNKS_OBJECT}")
    file(MAKE_DIRECTORY "${YY_THUNKS_EXTRACT_DIR}")
    file(ARCHIVE_EXTRACT INPUT "${YY_THUNKS_PACKAGE}" DESTINATION "${YY_THUNKS_EXTRACT_DIR}")
endif()
if(NOT EXISTS "${YY_THUNKS_OBJECT}")
    message(FATAL_ERROR "YY-Thunks Win7 object is missing from ${YY_THUNKS_PACKAGE}")
endif()
set_source_files_properties("${YY_THUNKS_OBJECT}" PROPERTIES EXTERNAL_OBJECT TRUE)

find_package(Python3 COMPONENTS Interpreter REQUIRED)

function(serialctl_add_whisper)
    set(vendor "${CMAKE_CURRENT_SOURCE_DIR}/third_party/whisper")
    set(archive "${vendor}/whisper.cpp-1.7.6.tar.gz")
    set(model "${vendor}/ggml-tiny-q4_0.bin")
    file(SHA256 "${archive}" archive_hash)
    file(SHA256 "${model}" model_hash)
    if(NOT archive_hash STREQUAL "166140e9a6d8a36f787a2bd77f8f44dd64874f12dd8359ff7c1f4f9acb86202e" OR
       NOT model_hash STREQUAL "b19643e85a695ac4bd0576d43ae26641ca6d2f9cf3768ae57f20cfb7ade6fe56")
        message(FATAL_ERROR "Bundled offline voice inputs failed SHA-256 verification")
    endif()
    set(source_dir "${CMAKE_CURRENT_BINARY_DIR}/_deps/whisper.cpp-1.7.6")
    if(NOT EXISTS "${source_dir}/CMakeLists.txt")
        file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/_deps")
        file(ARCHIVE_EXTRACT INPUT "${archive}" DESTINATION "${CMAKE_CURRENT_BINARY_DIR}/_deps")
    endif()
    set(CMAKE_POLICY_VERSION_MINIMUM 3.5)
    set(CMAKE_POLICY_DEFAULT_CMP0077 NEW)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    set(BUILD_SHARED_LIBS OFF)
    foreach(option WHISPER_BUILD_TESTS WHISPER_BUILD_EXAMPLES WHISPER_BUILD_SERVER WHISPER_ALL_WARNINGS
                   GGML_NATIVE GGML_OPENMP GGML_CCACHE GGML_BACKEND_DL GGML_AVX GGML_AVX2 GGML_AVX_VNNI
                   GGML_FMA GGML_F16C GGML_BMI2 GGML_SSE42)
        set(${option} OFF)
    endforeach()
    add_subdirectory("${source_dir}" "${CMAKE_CURRENT_BINARY_DIR}/_deps/whisper-build" EXCLUDE_FROM_ALL)
    foreach(target whisper ggml ggml-base ggml-cpu)
        target_compile_definitions(${target} PRIVATE WINVER=0x0601 _WIN32_WINNT=0x0601)
        set_property(TARGET ${target} PROPERTY MSVC_RUNTIME_LIBRARY "${CMAKE_MSVC_RUNTIME_LIBRARY}")
    endforeach()
    file(SIZE "${model}" model_raw_size)
    set(compressed_model "${SERIALCTL_GENERATED_DIR}/ggml-tiny-q4_0.zlib")
    if(NOT EXISTS "${compressed_model}")
        execute_process(
            COMMAND "${Python3_EXECUTABLE}" -c
                "import pathlib, sys, zlib; pathlib.Path(sys.argv[2]).write_bytes(zlib.compress(pathlib.Path(sys.argv[1]).read_bytes(), 6))"
                "${model}" "${compressed_model}"
            RESULT_VARIABLE compress_result
        )
        if(NOT compress_result EQUAL 0 OR NOT EXISTS "${compressed_model}")
            message(FATAL_ERROR "Failed to compress embedded voice model: ${model}")
        endif()
    endif()
    set(SERIALCTL_VOICE_MODEL_RAW_SIZE "${model_raw_size}" PARENT_SCOPE)
    file(TO_CMAKE_PATH "${compressed_model}" SERIALCTL_VOICE_MODEL_PATH)
    configure_file("${SERIALCTL_SOURCE_DIR}/app/voice-model.rc.in"
                   "${SERIALCTL_GENERATED_DIR}/voice-model.rc" @ONLY)
endfunction()
serialctl_add_whisper()

set(SERIALCTL_TFTP32_BIN "${CMAKE_CURRENT_SOURCE_DIR}/third_party/tftpd32/tftp32.exe")
if(NOT EXISTS "${SERIALCTL_TFTP32_BIN}")
    message(FATAL_ERROR "Bundled Tftpd32 binary is missing: ${SERIALCTL_TFTP32_BIN}")
endif()
file(SHA256 "${SERIALCTL_TFTP32_BIN}" SERIALCTL_TFTP32_HASH)
if(NOT SERIALCTL_TFTP32_HASH STREQUAL "2c9263e39f60c81a721b9fc7af2cba2f6e0eaae8abf22e8d0734f207a61a2dc4")
    message(FATAL_ERROR "Bundled Tftpd32 binary failed SHA-256 verification")
endif()
file(TO_CMAKE_PATH "${SERIALCTL_TFTP32_BIN}" SERIALCTL_TFTP32_PATH)
configure_file("${SERIALCTL_SOURCE_DIR}/app/tftp32.rc.in"
               "${SERIALCTL_GENERATED_DIR}/tftp32.rc" @ONLY)

set(SERIALCTL_PRIVATE_INCLUDE_DIRS
    "${SERIALCTL_SOURCE_DIR}/app"
    "${SERIALCTL_SOURCE_DIR}/ai"
    "${SERIALCTL_SOURCE_DIR}/connections"
    "${SERIALCTL_SOURCE_DIR}/logging"
    "${SERIALCTL_SOURCE_DIR}/platform"
    "${SERIALCTL_SOURCE_DIR}/sftp"
    "${SERIALCTL_SOURCE_DIR}/terminal"
    "${SERIALCTL_SOURCE_DIR}/power"
    "${SERIALCTL_SOURCE_DIR}/network"
    "${SERIALCTL_SOURCE_DIR}/update"
    "${SERIALCTL_SOURCE_DIR}/xfer"
    "${SERIALCTL_SOURCE_DIR}/tftp"
    "${SERIALCTL_SOURCE_DIR}/mcp"
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/json"
)

function(serialctl_configure_native_target TARGET_NAME SUBSYSTEM_KIND)
    target_include_directories("${TARGET_NAME}" PRIVATE ${SERIALCTL_PRIVATE_INCLUDE_DIRS})
    target_compile_features("${TARGET_NAME}" PRIVATE cxx_std_17)
    set_target_properties("${TARGET_NAME}" PROPERTIES CXX_EXTENSIONS NO)
    target_compile_definitions("${TARGET_NAME}" PRIVATE
        UNICODE
        _UNICODE
        WIN32_LEAN_AND_MEAN
        NOMINMAX
        WINVER=0x0601
        _WIN32_WINNT=0x0601
        NTDDI_VERSION=0x06010000
    )
    if(NOT SERIALCTL_CROSS_SMOKE)
        target_sources("${TARGET_NAME}" PRIVATE "${YY_THUNKS_OBJECT}")
    endif()
    if(MSVC)
        set_property(TARGET "${TARGET_NAME}" PROPERTY
            MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
        target_compile_options("${TARGET_NAME}" PRIVATE /W4 /permissive- /utf-8 /EHsc)
        target_link_options("${TARGET_NAME}" PRIVATE "/SUBSYSTEM:${SUBSYSTEM_KIND},6.01")
    elseif(MINGW OR SERIALCTL_CROSS_SMOKE)
        # Cross-platform smoke builds retain the Win7 subsystem. The formal
        # release continues to use MSVC /MT and pinned thunks above.
        string(TOLOWER "${SUBSYSTEM_KIND}" SUBSYSTEM_LOWER)
        target_link_options("${TARGET_NAME}" PRIVATE "-Wl,--subsystem,${SUBSYSTEM_LOWER}:6.01" -static)
        get_target_property(NATIVE_SOURCES "${TARGET_NAME}" SOURCES)
        foreach(NATIVE_SOURCE IN LISTS NATIVE_SOURCES)
            if(NATIVE_SOURCE MATCHES "\\.cpp$" AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${NATIVE_SOURCE}")
                file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/${NATIVE_SOURCE}" UNICODE_ENTRY
                    REGEX "^int (WINAPI )?(wmain|wWinMain)\\(")
                if(UNICODE_ENTRY)
                    target_link_options("${TARGET_NAME}" PRIVATE -municode)
                    break()
                endif()
            endif()
        endforeach()
    endif()
endfunction()

add_executable(serialctl WIN32
    src/app/App.cpp
    src/app/CommandDocument.cpp
    src/app/CommandNotebook.cpp
    src/app/XferPane.cpp
    src/app/TftpPane.cpp
    src/app/BoardSmokePane.cpp
    src/app/BoardSmokeTest.cpp
    src/tftp/TftpServer.cpp
    src/tftp/TftpFileSource.cpp
    src/xfer/TransferController.cpp
    src/xfer/TransferProtocol.cpp
    src/xfer/XferEngine.cpp
    src/mcp/McpProtocol.cpp
    src/mcp/McpIpc.cpp
    src/mcp/McpHttpServer.cpp
    src/mcp/McpDispatcher.cpp
    src/mcp/McpService.cpp
    src/mcp/McpStdioBridge.cpp
    src/app/MainWindow.cpp
    src/app/TerminalViewport.cpp
    src/app/TerminalSearchBar.cpp
    src/app/CommandMacroController.cpp
    src/app/ToolbarIcons.cpp
    src/app/PowerPane.cpp
    src/app/PowerKeywordPane.cpp
    src/app/AiPane.cpp
    src/app/AiChangesPane.cpp
    src/ai/AiVoiceInput.cpp
    src/app/AiTranscriptFormatting.cpp
    src/ai/AiReplyMarkup.cpp
    src/ai/AiAttachment.cpp
    src/app/AiPetPane.cpp
    src/ai/CodexClient.cpp
    src/ai/GatewayAiClient.cpp
    src/ai/AiDeviceBridge.cpp
    src/ai/LocalWorkspace.cpp
    src/connections/PasswordPipe.cpp
    src/update/UpdateArchive.cpp
    src/update/UpdateInflate.cpp
    src/update/UpdateClient.cpp
    src/update/UpdateManifest.cpp
    src/update/UpdateInstaller.cpp
    src/power/PowerService.cpp
    src/power/PowerKeywordRun.cpp
    src/power/RemotePowerClient.cpp
    src/network/ApiServer.cpp
    src/network/WebSocket.cpp
    src/network/GatewayClient.cpp
    src/network/SessionService.cpp
    src/connections/ChildProcess.cpp
    src/connections/NetworkConnect.cpp
    src/connections/CmdConnection.cpp
    src/connections/CmdConsoleBridge.cpp
    src/connections/QueuedConnection.cpp
    src/connections/PlinkConnection.cpp
    src/connections/PuttyHostKey.cpp
    src/connections/SerialConnection.cpp
    src/connections/SerialDevice.cpp
    src/connections/SharedSerialConnection.cpp
    src/connections/TestHelperSerial.cpp
    src/connections/UdpSerialConnection.cpp
    src/connections/SerialPorts.cpp
    src/connections/TcpConnection.cpp
    src/logging/SessionLogger.cpp
    src/logging/OperationAuditLogger.cpp
    src/sftp/SftpClient.cpp
    src/sftp/SftpController.cpp
    src/sftp/SftpModel.cpp
    src/terminal/TerminalModel.cpp
    src/terminal/TerminalParseScheduler.cpp
    "${SERIALCTL_GENERATED_DIR}/serialctl.rc"
    "${SERIALCTL_GENERATED_DIR}/tftp32.rc"
)
serialctl_configure_native_target(serialctl WINDOWS)
target_sources(serialctl PRIVATE src/ai/AiVoiceWorker.cpp "${SERIALCTL_GENERATED_DIR}/voice-model.rc")
target_link_libraries(serialctl PRIVATE whisper)
target_compile_definitions(serialctl PRIVATE SERIALCTL_VERSION=L"${SERIALCTL_CPP_VERSION}")
target_compile_definitions(serialctl PRIVATE SERIALCTL_APP_VERSION="${SERIALCTL_CPP_VERSION}")
target_compile_definitions(serialctl PRIVATE SERIALCTL_VOICE_MODEL_RAW_SIZE=${SERIALCTL_VOICE_MODEL_RAW_SIZE})
if(MSVC)
    # serialctl.rc embeds the generated, version-controlled application manifest.
    # Disable the linker-generated default manifest to avoid duplicate RT_MANIFEST
    # resources and to ensure the Win7 compatibility declarations stay authoritative.
    target_link_options(serialctl PRIVATE /MANIFEST:NO)
endif()
target_link_libraries(serialctl PRIVATE ws2_32 setupapi msimg32 comctl32 comdlg32 shell32 ole32 advapi32 gdiplus winhttp psapi)

foreach(PUTTY_PROGRAM IN ITEMS plink.exe psftp.exe)
    if(NOT EXISTS "${PUTTY_ARCH_DIR}/${PUTTY_PROGRAM}")
        message(FATAL_ERROR "Bundled PuTTY program is missing: ${PUTTY_ARCH_DIR}/${PUTTY_PROGRAM}")
    endif()
endforeach()

add_custom_command(TARGET serialctl POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${PUTTY_ARCH_DIR}/plink.exe" "$<TARGET_FILE_DIR:serialctl>/plink.exe"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${PUTTY_ARCH_DIR}/psftp.exe" "$<TARGET_FILE_DIR:serialctl>/psftp.exe"
)

install(TARGETS serialctl RUNTIME DESTINATION . COMPONENT Runtime)
install(FILES
    "${PUTTY_ARCH_DIR}/plink.exe"
    "${PUTTY_ARCH_DIR}/psftp.exe"
    DESTINATION .
    COMPONENT Runtime
)

include(CTest)
if(BUILD_TESTING)
    add_executable(serial_ports_model_test tests/unit/SerialPortsModelTest.cpp)
    serialctl_configure_native_target(serial_ports_model_test CONSOLE)
    add_test(NAME serial_ports_model COMMAND serial_ports_model_test)
    set_tests_properties(serial_ports_model PROPERTIES TIMEOUT 20)
    add_executable(ui_settings_writer_test tests/unit/UiSettingsWriterTest.cpp)
    serialctl_configure_native_target(ui_settings_writer_test CONSOLE)
    add_test(NAME ui_settings_writer COMMAND ui_settings_writer_test)
    set_tests_properties(ui_settings_writer PROPERTIES TIMEOUT 20)
    add_executable(cancellable_io_test tests/integration/CancellableIoTest.cpp)
    serialctl_configure_native_target(cancellable_io_test CONSOLE)
    target_link_libraries(cancellable_io_test PRIVATE advapi32 ole32)
    add_test(NAME cancellable_io COMMAND cancellable_io_test)
    set_tests_properties(cancellable_io PROPERTIES TIMEOUT 20)
    add_executable(ssh_lifecycle_fake tests/integration/SshLifecycleFake.cpp)
    serialctl_configure_native_target(ssh_lifecycle_fake CONSOLE)
    set_target_properties(ssh_lifecycle_fake PROPERTIES OUTPUT_NAME plink RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/ssh-fixture")
    add_executable(ssh_lifecycle_test tests/integration/SshLifecycleTest.cpp src/connections/PlinkConnection.cpp
        src/connections/PasswordPipe.cpp src/connections/PuttyHostKey.cpp src/connections/ChildProcess.cpp)
    serialctl_configure_native_target(ssh_lifecycle_test CONSOLE)
    target_link_libraries(ssh_lifecycle_test PRIVATE advapi32 ole32)
    set_target_properties(ssh_lifecycle_test PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/ssh-fixture")
    add_dependencies(ssh_lifecycle_test ssh_lifecycle_fake)
    add_test(NAME ssh_lifecycle COMMAND ssh_lifecycle_test)
    add_executable(ssh_credentials_test tests/integration/SshCredentialsTest.cpp)
    serialctl_configure_native_target(ssh_credentials_test CONSOLE)
    target_include_directories(ssh_credentials_test PRIVATE src/app src/connections third_party/json)
    target_link_libraries(ssh_credentials_test PRIVATE advapi32)
    add_test(NAME ssh_credentials COMMAND ssh_credentials_test)
    add_executable(transfer_protocol_test tests/unit/TransferProtocolTest.cpp
        src/xfer/TransferProtocol.cpp src/xfer/XferEngine.cpp)
    serialctl_configure_native_target(transfer_protocol_test CONSOLE)
    target_include_directories(transfer_protocol_test PRIVATE src/xfer src/platform)
    add_test(NAME transfer_protocol COMMAND transfer_protocol_test)
    set_tests_properties(transfer_protocol PROPERTIES TIMEOUT 60)
    add_executable(boot_interrupt_test tests/unit/BootInterruptTest.cpp)
    serialctl_configure_native_target(boot_interrupt_test CONSOLE)
    add_test(NAME boot_interrupt COMMAND boot_interrupt_test)
    add_executable(session_receive_dispatcher_test tests/unit/SessionReceiveDispatcherTest.cpp)
    serialctl_configure_native_target(session_receive_dispatcher_test CONSOLE)
    target_include_directories(session_receive_dispatcher_test PRIVATE src/app src/connections)
    add_test(NAME session_receive_dispatcher COMMAND session_receive_dispatcher_test)
    add_executable(performance_metrics_test tests/unit/PerformanceMetricsTest.cpp)
    serialctl_configure_native_target(performance_metrics_test CONSOLE)
    target_include_directories(performance_metrics_test PRIVATE src/app)
    add_test(NAME performance_metrics COMMAND performance_metrics_test)
    add_executable(terminal_parse_scheduler_test tests/unit/TerminalParseSchedulerTest.cpp
        src/terminal/TerminalParseScheduler.cpp src/terminal/TerminalModel.cpp src/xfer/TransferProtocol.cpp)
    serialctl_configure_native_target(terminal_parse_scheduler_test CONSOLE)
    target_include_directories(terminal_parse_scheduler_test PRIVATE src/terminal src/connections src/xfer)
    add_test(NAME terminal_parse_scheduler COMMAND terminal_parse_scheduler_test)
    set_tests_properties(terminal_parse_scheduler PROPERTIES TIMEOUT 30)
    add_executable(terminal_throughput_benchmark tests/performance/TerminalThroughputBenchmark.cpp
        src/terminal/TerminalModel.cpp)
    serialctl_configure_native_target(terminal_throughput_benchmark CONSOLE)
    target_include_directories(terminal_throughput_benchmark PRIVATE src/terminal)
    add_test(NAME terminal_throughput_benchmark COMMAND terminal_throughput_benchmark)
    set_tests_properties(terminal_throughput_benchmark PROPERTIES TIMEOUT 60)
    add_executable(queued_transfer_test tests/integration/QueuedTransferTest.cpp src/connections/QueuedConnection.cpp
        src/connections/SerialConnection.cpp src/connections/SerialDevice.cpp)
    serialctl_configure_native_target(queued_transfer_test CONSOLE)
    add_test(NAME queued_transfer COMMAND queued_transfer_test)
    set_tests_properties(queued_transfer PROPERTIES TIMEOUT 15)
    add_test(NAME ssh_lifecycle_delayed_start COMMAND ssh_lifecycle_test --delay-resize-start)
    set_tests_properties(ssh_lifecycle ssh_lifecycle_delayed_start PROPERTIES TIMEOUT 45)
    add_executable(tool_presentation_test tests/unit/ToolPresentationTest.cpp)
    serialctl_configure_native_target(tool_presentation_test CONSOLE)
    add_test(NAME tool_presentation COMMAND tool_presentation_test)
    add_executable(gui_instance_test tests/integration/GuiInstanceTest.cpp)
    serialctl_configure_native_target(gui_instance_test CONSOLE)
    target_link_libraries(gui_instance_test PRIVATE advapi32)
    add_test(NAME gui_instance COMMAND gui_instance_test)
    set_tests_properties(gui_instance PROPERTIES TIMEOUT 30 RUN_SERIAL TRUE)
    add_executable(ai_protocol_test tests/unit/AiProtocolTest.cpp src/mcp/McpProtocol.cpp src/ai/AiReplyMarkup.cpp)
    serialctl_configure_native_target(ai_protocol_test CONSOLE)
    add_test(NAME ai_protocol COMMAND ai_protocol_test)
    set_tests_properties(ai_protocol PROPERTIES TIMEOUT 30)
    add_executable(local_workspace_test tests/unit/LocalWorkspaceTest.cpp src/ai/LocalWorkspace.cpp src/ai/AiAttachment.cpp)
    serialctl_configure_native_target(local_workspace_test CONSOLE)
    target_link_libraries(local_workspace_test PRIVATE advapi32 ole32 gdiplus)
    add_test(NAME local_workspace COMMAND local_workspace_test)
    set_tests_properties(local_workspace PROPERTIES TIMEOUT 45)
    add_executable(ai_fake_plink tests/integration/AiFakePlink.cpp src/mcp/McpProtocol.cpp)
    serialctl_configure_native_target(ai_fake_plink CONSOLE)
    set_target_properties(ai_fake_plink PROPERTIES OUTPUT_NAME plink RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/ai-fixture")
    add_executable(ai_client_test tests/integration/AiClientTest.cpp src/ai/CodexClient.cpp src/ai/GatewayAiClient.cpp
        src/mcp/McpProtocol.cpp src/connections/PasswordPipe.cpp src/connections/PuttyHostKey.cpp src/connections/ChildProcess.cpp)
    serialctl_configure_native_target(ai_client_test CONSOLE)
    target_link_libraries(ai_client_test PRIVATE advapi32 ole32 winhttp)
    set_target_properties(ai_client_test PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/ai-fixture")
    add_dependencies(ai_client_test ai_fake_plink)
    add_test(NAME ai_client COMMAND ai_client_test)
    set_tests_properties(ai_client PROPERTIES TIMEOUT 45)
    add_executable(gateway_ai_client_test tests/unit/GatewayAiClientTest.cpp src/ai/GatewayAiClient.cpp
        src/ai/CodexClient.cpp src/mcp/McpProtocol.cpp src/connections/PasswordPipe.cpp
        src/connections/PuttyHostKey.cpp src/connections/ChildProcess.cpp)
    serialctl_configure_native_target(gateway_ai_client_test CONSOLE)
    target_link_libraries(gateway_ai_client_test PRIVATE winhttp ws2_32 advapi32 ole32)
    add_test(NAME gateway_ai_client COMMAND gateway_ai_client_test)
    add_test(NAME gateway_sse_unicode COMMAND gateway_ai_client_test --sse-unicode)
    set_tests_properties(gateway_sse_unicode PROPERTIES TIMEOUT 20 LABELS "tier:fast;mod:ai")
    set_tests_properties(gateway_ai_client PROPERTIES TIMEOUT 45)
    add_executable(connection_profile_test tests/unit/ConnectionProfileTest.cpp)
    serialctl_configure_native_target(connection_profile_test CONSOLE)
    add_test(NAME connection_profile COMMAND connection_profile_test)
    add_executable(ai_pet_model_test tests/unit/AiPetModelTest.cpp)
    serialctl_configure_native_target(ai_pet_model_test CONSOLE)
    add_test(NAME ai_pet_model COMMAND ai_pet_model_test)
    add_executable(ai_pet_pane_test tests/integration/AiPetPaneTest.cpp src/app/AiPetPane.cpp "${SERIALCTL_GENERATED_DIR}/ui-assets.rc")
    serialctl_configure_native_target(ai_pet_pane_test CONSOLE)
    target_compile_definitions(ai_pet_pane_test PRIVATE SERIALCTL_AI_TESTING)
    target_link_libraries(ai_pet_pane_test PRIVATE ole32 msimg32 comctl32 gdiplus gdi32 user32)
    add_test(NAME ai_pet_pane COMMAND ai_pet_pane_test)
    set_tests_properties(ai_pet_pane PROPERTIES TIMEOUT 35 RUN_SERIAL TRUE)
    add_executable(ai_pane_test tests/integration/AiPaneTest.cpp src/app/AiPane.cpp src/app/AiTranscriptFormatting.cpp
        src/ai/AiVoiceInput.cpp src/ai/AiReplyMarkup.cpp src/ai/AiAttachment.cpp src/ai/LocalWorkspace.cpp src/app/ToolbarIcons.cpp
        src/ai/CodexClient.cpp src/ai/GatewayAiClient.cpp src/mcp/McpProtocol.cpp src/connections/PasswordPipe.cpp
        src/connections/PuttyHostKey.cpp src/connections/ChildProcess.cpp)
    serialctl_configure_native_target(ai_pane_test CONSOLE)
    target_sources(ai_pane_test PRIVATE "${SERIALCTL_GENERATED_DIR}/ui-assets.rc")
    target_link_libraries(ai_pane_test PRIVATE ole32 msimg32)
    target_compile_definitions(ai_pane_test PRIVATE SERIALCTL_AI_TESTING)
    target_link_libraries(ai_pane_test PRIVATE advapi32 ole32 msimg32 comctl32 comdlg32 shell32 gdiplus gdi32 user32 winhttp)
    set_target_properties(ai_pane_test PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/ai-fixture")
    add_dependencies(ai_pane_test ai_fake_plink)
    add_test(NAME ai_pane COMMAND ai_pane_test)
    add_test(NAME ai_composer COMMAND ai_pane_test --composer)
    add_test(NAME ai_reply_format COMMAND ai_pane_test --reply-format)
    add_test(NAME ai_chat_transcript COMMAND ai_pane_test --chat-transcript)
    set_tests_properties(ai_chat_transcript PROPERTIES TIMEOUT 20 RUN_SERIAL TRUE LABELS "tier:integration;mod:ai")
    add_test(NAME ai_history_rename COMMAND ai_pane_test --history-rename)
    set_tests_properties(ai_history_rename PROPERTIES TIMEOUT 30 RUN_SERIAL TRUE LABELS "tier:integration;mod:ai")
    add_test(NAME ai_history_rename_restart COMMAND ai_pane_test --history-rename-restart)
    set_tests_properties(ai_history_rename_restart PROPERTIES TIMEOUT 40 RUN_SERIAL TRUE LABELS "tier:integration;mod:ai")
    add_test(NAME ai_voice_composer COMMAND ai_pane_test --voice-composer)
    add_executable(ai_voice_input_test tests/integration/AiVoiceInputTest.cpp src/ai/AiVoiceInput.cpp)
    serialctl_configure_native_target(ai_voice_input_test CONSOLE)
    target_link_libraries(ai_voice_input_test PRIVATE ole32)
    add_test(NAME ai_voice_input COMMAND ai_voice_input_test)
    set_tests_properties(ai_voice_input ai_voice_composer PROPERTIES TIMEOUT 30)
    set_tests_properties(ai_composer PROPERTIES TIMEOUT 30 RUN_SERIAL TRUE)
    set_tests_properties(ai_pane PROPERTIES TIMEOUT 45)
    add_test(NAME ai_pane_layout_audit COMMAND ai_pane_test --layout-audit)
    set_tests_properties(ai_pane_layout_audit PROPERTIES TIMEOUT 45 RUN_SERIAL TRUE)
    # Exercise the actual desktop device callback, not a second tool implementation.
    get_target_property(SERIALCTL_DEVICE_TEST_SOURCES serialctl SOURCES)
    list(REMOVE_ITEM SERIALCTL_DEVICE_TEST_SOURCES src/app/App.cpp src/ai/AiVoiceWorker.cpp
         "${SERIALCTL_GENERATED_DIR}/voice-model.rc" "${YY_THUNKS_OBJECT}")
    add_executable(ai_device_test tests/integration/AiDeviceTest.cpp ${SERIALCTL_DEVICE_TEST_SOURCES})
    serialctl_configure_native_target(ai_device_test CONSOLE)
    target_compile_definitions(ai_device_test PRIVATE SERIALCTL_AI_TESTING SERIALCTL_POWER_TESTING
        SERIALCTL_VERSION=L"${SERIALCTL_CPP_VERSION}" SERIALCTL_APP_VERSION="${SERIALCTL_CPP_VERSION}")
    target_link_libraries(ai_device_test PRIVATE ws2_32 setupapi msimg32 comctl32 comdlg32 shell32 ole32 advapi32 gdiplus winhttp psapi)
    if(MSVC)
        target_link_options(ai_device_test PRIVATE /MANIFEST:NO)
    endif()
    add_dependencies(ai_device_test serialctl)
    add_test(NAME ai_device COMMAND ai_device_test)
    add_test(NAME terminal_register_ui COMMAND ai_device_test --terminal-register)
    add_test(NAME serial_card_title COMMAND ai_device_test --serial-card-title)
    add_test(NAME transfer_pane_layout COMMAND ai_device_test --transfer-layout)
    add_test(NAME board_smoke_layout COMMAND ai_device_test --board-smoke-layout)
    add_test(NAME serial_echo COMMAND ai_device_test --serial-echo)
    add_test(NAME connection_card_menu COMMAND ai_device_test --connection-menu)
    set_tests_properties(connection_card_menu PROPERTIES TIMEOUT 30 RUN_SERIAL TRUE LABELS "tier:integration;mod:ui;mod:serial")
    set_tests_properties(serial_echo PROPERTIES TIMEOUT 45 LABELS "tier:integration;mod:serial;mod:terminal")
    add_test(NAME ai_exec_navigation COMMAND ai_device_test --ai-exec-navigation)
    set_tests_properties(ai_exec_navigation PROPERTIES TIMEOUT 20 RUN_SERIAL TRUE LABELS "tier:integration;mod:ai")
    set_tests_properties(board_smoke_layout PROPERTIES TIMEOUT 15 RUN_SERIAL TRUE LABELS "tier:integration;mod:ui")
    add_test(NAME ssh_save_layout COMMAND ai_device_test --ssh-save-layout)
    add_test(NAME serial_selector_layout COMMAND ai_device_test --serial-selector-layout)
    set_tests_properties(serial_selector_layout PROPERTIES TIMEOUT 30 RUN_SERIAL TRUE LABELS "tier:integration;mod:serial;mod:ui")
    add_test(NAME log_command_ui COMMAND ai_device_test --log-command-ui)
    add_test(NAME settings_shortcuts_ui COMMAND ai_device_test --settings-shortcuts)
    add_test(NAME terminal_async_paint COMMAND ai_device_test --terminal-async-paint)
    add_test(NAME serial_recovery COMMAND ai_device_test --serial-recovery)
    set_tests_properties(serial_recovery PROPERTIES TIMEOUT 45 RUN_SERIAL TRUE LABELS "tier:desktop_full;mod:serial;mod:ui")
    set_tests_properties(ai_device terminal_register_ui transfer_pane_layout ssh_save_layout
        log_command_ui settings_shortcuts_ui terminal_async_paint PROPERTIES TIMEOUT 45 RUN_SERIAL TRUE)
    add_executable(ui_buffered_paint_test tests/unit/UiBufferedPaintTest.cpp)
    serialctl_configure_native_target(ui_buffered_paint_test CONSOLE)
    target_sources(ui_buffered_paint_test PRIVATE "${SERIALCTL_GENERATED_DIR}/ui-assets.rc")
    target_link_libraries(ui_buffered_paint_test PRIVATE ole32 msimg32)
    target_link_libraries(ui_buffered_paint_test PRIVATE gdiplus gdi32 user32 comctl32)
    add_test(NAME ui_buffered_paint COMMAND ui_buffered_paint_test)

    add_executable(ui_dialog_viewport_test tests/integration/UiDialogViewportTest.cpp)
    serialctl_configure_native_target(ui_dialog_viewport_test CONSOLE)
    target_link_libraries(ui_dialog_viewport_test PRIVATE ole32 msimg32 gdiplus gdi32 user32 comctl32)
    add_test(NAME ui_dialog_viewport COMMAND ui_dialog_viewport_test)
    set_tests_properties(ui_dialog_viewport PROPERTIES TIMEOUT 20 RUN_SERIAL TRUE)
    set_tests_properties(ui_buffered_paint PROPERTIES TIMEOUT 30)
    add_executable(ui_viewport_reentry_test tests/integration/UiViewportReentryProbe.cpp)
    serialctl_configure_native_target(ui_viewport_reentry_test CONSOLE)
    target_link_libraries(ui_viewport_reentry_test PRIVATE ole32 msimg32 gdiplus gdi32 user32 comctl32)
    add_test(NAME ui_viewport_reentry_scroll COMMAND ui_viewport_reentry_test scroll)
    add_test(NAME ui_viewport_reentry_reset COMMAND ui_viewport_reentry_test reset)
    set_tests_properties(ui_viewport_reentry_scroll ui_viewport_reentry_reset PROPERTIES TIMEOUT 20 RUN_SERIAL TRUE)

    add_executable(ui_glyph_cache_test tests/integration/UiGlyphCacheTest.cpp)
    serialctl_configure_native_target(ui_glyph_cache_test CONSOLE)
    target_sources(ui_glyph_cache_test PRIVATE "${SERIALCTL_GENERATED_DIR}/ui-assets.rc")
    target_link_libraries(ui_glyph_cache_test PRIVATE ole32 msimg32 gdiplus gdi32 user32 comctl32)
    add_test(NAME ui_glyph_cache COMMAND ui_glyph_cache_test)
    set_tests_properties(ui_glyph_cache PROPERTIES TIMEOUT 60 RUN_SERIAL TRUE)

    add_executable(ui_combo_paint_test tests/integration/UiComboPaintTest.cpp)
    serialctl_configure_native_target(ui_combo_paint_test CONSOLE)
    target_sources(ui_combo_paint_test PRIVATE "${SERIALCTL_GENERATED_DIR}/ui-assets.rc")
    target_link_libraries(ui_combo_paint_test PRIVATE ole32 msimg32)
    target_link_libraries(ui_combo_paint_test PRIVATE gdiplus gdi32 user32 comctl32)
    add_test(NAME ui_combo_paint COMMAND ui_combo_paint_test)
    set_tests_properties(ui_combo_paint PROPERTIES TIMEOUT 60)
    add_executable(ui_popup_menu_test tests/integration/UiPopupMenuTest.cpp)
    serialctl_configure_native_target(ui_popup_menu_test CONSOLE)
    target_link_libraries(ui_popup_menu_test PRIVATE ole32 msimg32 gdiplus gdi32 user32 comctl32)
    add_test(NAME ui_popup_menu COMMAND ui_popup_menu_test)
    set_tests_properties(ui_popup_menu PROPERTIES TIMEOUT 20 RUN_SERIAL TRUE)
    add_executable(update_client_test tests/integration/UpdateClientTest.cpp
        src/update/UpdateClient.cpp src/update/UpdateManifest.cpp src/update/UpdateArchive.cpp src/update/UpdateInflate.cpp)
    serialctl_configure_native_target(update_client_test CONSOLE)
    target_compile_definitions(update_client_test PRIVATE SERIALCTL_UPDATE_TESTING)
    target_link_libraries(update_client_test PRIVATE winhttp advapi32 ws2_32)
    add_test(NAME update_client COMMAND update_client_test)
    set_tests_properties(update_client PROPERTIES TIMEOUT 90)
    add_executable(update_installer_test tests/integration/UpdateInstallerTest.cpp
        src/update/UpdateInstaller.cpp src/update/UpdateManifest.cpp)
    serialctl_configure_native_target(update_installer_test CONSOLE)
    target_compile_definitions(update_installer_test PRIVATE SERIALCTL_UPDATE_TESTING)
    target_link_libraries(update_installer_test PRIVATE advapi32 shell32 user32)
    add_test(NAME update_installer COMMAND update_installer_test)
    set_tests_properties(update_installer PROPERTIES TIMEOUT 90)
    add_executable(session_logger_test tests/integration/SessionLoggerTest.cpp src/logging/SessionLogger.cpp)
    serialctl_configure_native_target(session_logger_test CONSOLE)
    target_compile_definitions(session_logger_test PRIVATE SERIALCTL_LOGGER_TESTING)
    target_link_libraries(session_logger_test PRIVATE shell32 advapi32)
    add_test(NAME session_logger COMMAND session_logger_test)
    set_tests_properties(session_logger PROPERTIES TIMEOUT 90)
    add_executable(power_service_test tests/integration/PowerServiceTest.cpp src/power/PowerService.cpp
        src/power/PowerKeywordRun.cpp src/logging/SessionLogger.cpp src/logging/OperationAuditLogger.cpp)
    serialctl_configure_native_target(power_service_test CONSOLE)
    target_compile_definitions(power_service_test PRIVATE SERIALCTL_POWER_TESTING)
    target_link_libraries(power_service_test PRIVATE shell32 ws2_32 advapi32)
    add_test(NAME power_service COMMAND power_service_test)
    add_executable(power_connection_gate_test tests/integration/PowerConnectionGateTest.cpp
        src/power/PowerService.cpp src/logging/SessionLogger.cpp src/logging/OperationAuditLogger.cpp)
    serialctl_configure_native_target(power_connection_gate_test CONSOLE)
    target_link_libraries(power_connection_gate_test PRIVATE shell32 ws2_32 advapi32)
    add_test(NAME power_connection_gate COMMAND power_connection_gate_test)
    add_executable(cmd_connection_test tests/integration/CmdConnectionTest.cpp src/connections/CmdConnection.cpp src/connections/QueuedConnection.cpp src/connections/ChildProcess.cpp src/network/SessionService.cpp)
    serialctl_configure_native_target(cmd_connection_test CONSOLE)
    add_dependencies(cmd_connection_test serialctl)
    add_test(NAME cmd_connection COMMAND cmd_connection_test)
    set(GATEWAY_TEST_SOURCES src/network/ApiServer.cpp src/network/WebSocket.cpp
        src/network/GatewayClient.cpp src/network/SessionService.cpp
        src/connections/QueuedConnection.cpp src/connections/SharedSerialConnection.cpp src/connections/TestHelperSerial.cpp
        src/connections/NetworkConnect.cpp src/connections/ChildProcess.cpp)
    add_executable(transfer_controller_test tests/integration/TransferControllerTest.cpp
        src/xfer/TransferController.cpp src/xfer/TransferProtocol.cpp src/xfer/XferEngine.cpp ${GATEWAY_TEST_SOURCES})
    serialctl_configure_native_target(transfer_controller_test CONSOLE)
    target_link_libraries(transfer_controller_test PRIVATE ws2_32 advapi32)
    add_dependencies(transfer_controller_test serialctl)
    add_test(NAME transfer_controller COMMAND transfer_controller_test)
    set_tests_properties(transfer_controller PROPERTIES TIMEOUT 120 RUN_SERIAL TRUE)
    add_executable(xfer_gateway_fixture tests/integration/XferGatewayFixture.cpp
        src/xfer/TransferProtocol.cpp ${GATEWAY_TEST_SOURCES})
    serialctl_configure_native_target(xfer_gateway_fixture CONSOLE)
    target_link_libraries(xfer_gateway_fixture PRIVATE ws2_32 advapi32)
    add_executable(api_server_test tests/integration/ApiServerTest.cpp ${GATEWAY_TEST_SOURCES})
    serialctl_configure_native_target(api_server_test CONSOLE)
    target_link_libraries(api_server_test PRIVATE ws2_32 advapi32)
    add_test(NAME api_server COMMAND api_server_test)
    add_executable(api_response_test tests/unit/ApiResponseTest.cpp)
    serialctl_configure_native_target(api_response_test CONSOLE)
    add_test(NAME api_response COMMAND api_response_test)
    add_executable(workspace_instructions_test tests/unit/WorkspaceInstructionsTest.cpp)
    serialctl_configure_native_target(workspace_instructions_test CONSOLE)
    add_test(NAME workspace_instructions COMMAND workspace_instructions_test)
    set_tests_properties(power_service cmd_connection api_server PROPERTIES TIMEOUT 60)
    add_executable(shared_serial_protocol_test tests/integration/SharedSerialProtocolTest.cpp ${GATEWAY_TEST_SOURCES})
    serialctl_configure_native_target(shared_serial_protocol_test CONSOLE)
    target_link_libraries(shared_serial_protocol_test PRIVATE ws2_32 advapi32)
    add_test(NAME shared_serial_protocol COMMAND shared_serial_protocol_test)

    add_executable(test_helper_serial_test tests/integration/TestHelperSerialTest.cpp ${GATEWAY_TEST_SOURCES})
    serialctl_configure_native_target(test_helper_serial_test CONSOLE)
    target_link_libraries(test_helper_serial_test PRIVATE ws2_32 advapi32)
    add_test(NAME test_helper_serial COMMAND test_helper_serial_test)

    add_executable(udp_serial_test tests/integration/UdpSerialConnectionTest.cpp src/connections/UdpSerialConnection.cpp)
    serialctl_configure_native_target(udp_serial_test CONSOLE)
    target_link_libraries(udp_serial_test PRIVATE ws2_32)
    add_test(NAME udp_serial COMMAND udp_serial_test)

    add_executable(tcp_connection_test
        tests/integration/TcpConnectionTest.cpp
        src/connections/QueuedConnection.cpp
        src/connections/TcpConnection.cpp
        src/connections/PlinkConnection.cpp
        src/connections/PuttyHostKey.cpp
        src/connections/PasswordPipe.cpp
        src/connections/NetworkConnect.cpp
        src/connections/ChildProcess.cpp
    )
    serialctl_configure_native_target(tcp_connection_test CONSOLE)
    target_link_libraries(tcp_connection_test PRIVATE ws2_32 crypt32)
    add_test(NAME tcp_connection COMMAND tcp_connection_test)

    add_executable(network_connect_test tests/integration/NetworkConnectTest.cpp
        src/power/RemotePowerClient.cpp ${GATEWAY_TEST_SOURCES})
    serialctl_configure_native_target(network_connect_test CONSOLE)
    target_link_libraries(network_connect_test PRIVATE ws2_32 advapi32)
    add_test(NAME network_connect COMMAND network_connect_test)
    set_tests_properties(network_connect PROPERTIES TIMEOUT 30 RUN_SERIAL TRUE)

    add_executable(queued_resize_test tests/integration/QueuedResizeTest.cpp src/connections/QueuedConnection.cpp)
    serialctl_configure_native_target(queued_resize_test CONSOLE)
    add_test(NAME queued_resize COMMAND queued_resize_test)
    set_tests_properties(queued_resize PROPERTIES TIMEOUT 10)

    add_executable(terminal_model_test
        tests/unit/TerminalModelTest.cpp
        src/terminal/TerminalModel.cpp
    )
    serialctl_configure_native_target(terminal_model_test CONSOLE)
    add_test(NAME terminal_model COMMAND terminal_model_test)

    add_executable(putty_host_key_test tests/integration/PuttyHostKeyTest.cpp
        src/connections/PuttyHostKey.cpp src/connections/ChildProcess.cpp src/connections/PasswordPipe.cpp)
    serialctl_configure_native_target(putty_host_key_test CONSOLE)
    target_link_libraries(putty_host_key_test PRIVATE advapi32 ole32)
    add_test(NAME putty_host_key COMMAND putty_host_key_test)

    add_executable(sftp_fake_process tests/integration/SftpFakeProcess.cpp)
    serialctl_configure_native_target(sftp_fake_process CONSOLE)
    set_target_properties(sftp_fake_process PROPERTIES OUTPUT_NAME plink RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/sftp-fixture")
    add_custom_command(TARGET sftp_fake_process POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:sftp_fake_process>" "$<TARGET_FILE_DIR:sftp_fake_process>/psftp.exe")
    add_executable(sftp_client_test tests/integration/SftpClientTest.cpp src/sftp/SftpClient.cpp src/sftp/SftpModel.cpp
        src/connections/PuttyHostKey.cpp src/connections/PasswordPipe.cpp src/connections/ChildProcess.cpp)
    serialctl_configure_native_target(sftp_client_test CONSOLE)
    target_compile_definitions(sftp_client_test PRIVATE SERIALCTL_SFTP_TESTING)
    target_link_libraries(sftp_client_test PRIVATE advapi32 ole32)
    set_target_properties(sftp_client_test PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/sftp-fixture")
    add_dependencies(sftp_client_test sftp_fake_process)
    add_test(NAME sftp_client COMMAND sftp_client_test)
    set_tests_properties(sftp_client PROPERTIES TIMEOUT 30)

    add_executable(serial_share_backpressure_test tests/integration/SerialShareBackpressureTest.cpp ${GATEWAY_TEST_SOURCES})
    serialctl_configure_native_target(serial_share_backpressure_test CONSOLE)
    target_link_libraries(serial_share_backpressure_test PRIVATE ws2_32 advapi32 psapi)
    add_test(NAME serial_share_backpressure COMMAND serial_share_backpressure_test)
    add_executable(multi_serial_test tests/integration/MultiSerialTest.cpp ${GATEWAY_TEST_SOURCES})
    serialctl_configure_native_target(multi_serial_test CONSOLE)
    target_link_libraries(multi_serial_test PRIVATE ws2_32 advapi32)
    add_test(NAME multi_serial COMMAND multi_serial_test)
    add_executable(shared_terminal_response_test tests/integration/SharedTerminalResponseTest.cpp
        src/terminal/TerminalModel.cpp ${GATEWAY_TEST_SOURCES})
    serialctl_configure_native_target(shared_terminal_response_test CONSOLE)
    target_link_libraries(shared_terminal_response_test PRIVATE ws2_32 advapi32)
    add_test(NAME shared_terminal_response COMMAND shared_terminal_response_test)
    set_tests_properties(shared_terminal_response PROPERTIES TIMEOUT 60 RUN_SERIAL TRUE)
    add_test(NAME api_client COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/integration/test_api_client.py")
    set_tests_properties(api_client PROPERTIES TIMEOUT 30)
    set(SERIALCTL_GATEWAY_TEST_RUNNER "")
    if(CMAKE_CROSSCOMPILING)
        set(SERIALCTL_GATEWAY_TEST_RUNNER ${CMAKE_CROSSCOMPILING_EMULATOR})
    endif()
    add_test(NAME linux_gateway_client COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/integration/test_gateway_client.py"
        ${SERIALCTL_GATEWAY_TEST_RUNNER}
        "$<TARGET_FILE:multi_serial_test>")
    set_tests_properties(linux_gateway_client PROPERTIES TIMEOUT 30)

    add_executable(terminal_decoder_test tests/unit/TerminalDecoderTest.cpp src/xfer/TransferProtocol.cpp
        src/terminal/TerminalModel.cpp)
    serialctl_configure_native_target(terminal_decoder_test CONSOLE)
    add_test(NAME terminal_decoder COMMAND terminal_decoder_test)

    add_executable(sftp_model_test
        tests/unit/SftpModelTest.cpp
        src/sftp/SftpModel.cpp
    )
    serialctl_configure_native_target(sftp_model_test CONSOLE)
    add_test(NAME sftp_model COMMAND sftp_model_test)
    set_tests_properties(multi_serial shared_serial_protocol tcp_connection terminal_model terminal_decoder sftp_model putty_host_key PROPERTIES TIMEOUT 60)
    set_tests_properties(serial_share_backpressure PROPERTIES TIMEOUT 120)
    add_executable(websocket_deadline_test tests/integration/WebSocketDeadlineTest.cpp ${GATEWAY_TEST_SOURCES})
    serialctl_configure_native_target(websocket_deadline_test CONSOLE)
    target_link_libraries(websocket_deadline_test PRIVATE ws2_32 advapi32)
    add_test(NAME websocket_deadline COMMAND websocket_deadline_test)
    set_tests_properties(websocket_deadline PROPERTIES TIMEOUT 40 RUN_SERIAL TRUE)
    add_executable(sftp_controller_test tests/integration/SftpControllerTest.cpp src/sftp/SftpController.cpp
        src/sftp/SftpClient.cpp src/sftp/SftpModel.cpp src/connections/PuttyHostKey.cpp
        src/connections/PasswordPipe.cpp src/connections/ChildProcess.cpp)
    serialctl_configure_native_target(sftp_controller_test CONSOLE)
    target_compile_definitions(sftp_controller_test PRIVATE SERIALCTL_SFTP_TESTING)
    target_link_libraries(sftp_controller_test PRIVATE ole32 advapi32)
    add_test(NAME sftp_controller COMMAND sftp_controller_test)
    set_tests_properties(sftp_controller PROPERTIES TIMEOUT 20)
    add_executable(ai_device_bridge_test tests/integration/AiDeviceBridgeTest.cpp
        src/ai/AiDeviceBridge.cpp src/terminal/TerminalModel.cpp src/network/SessionService.cpp
        src/connections/QueuedConnection.cpp src/power/PowerService.cpp src/logging/SessionLogger.cpp src/logging/OperationAuditLogger.cpp)
    serialctl_configure_native_target(ai_device_bridge_test CONSOLE)
    target_link_libraries(ai_device_bridge_test PRIVATE ole32 shell32 ws2_32 advapi32)
    add_test(NAME ai_device_bridge COMMAND ai_device_bridge_test)
    set_tests_properties(ai_device_bridge PROPERTIES TIMEOUT 20)
    add_executable(command_macro_test tests/unit/CommandMacroTest.cpp src/app/CommandMacroController.cpp src/app/CommandDocument.cpp)
    serialctl_configure_native_target(command_macro_test CONSOLE)
    target_link_libraries(command_macro_test PRIVATE ole32)
    add_test(NAME command_macro COMMAND command_macro_test)
    set_tests_properties(command_macro PROPERTIES TIMEOUT 20)
    add_executable(terminal_preview_test tests/unit/TerminalPreviewTest.cpp src/terminal/TerminalModel.cpp)
    serialctl_configure_native_target(terminal_preview_test CONSOLE)
    target_link_libraries(terminal_preview_test PRIVATE psapi)
    add_test(NAME terminal_preview COMMAND terminal_preview_test)
    set_tests_properties(terminal_preview PROPERTIES TIMEOUT 30)

    add_executable(tftp_server_test
        tests/integration/TftpServerTest.cpp
        src/tftp/TftpServer.cpp
        src/tftp/TftpFileSource.cpp
        "${SERIALCTL_GENERATED_DIR}/tftp32.rc"
    )
    serialctl_configure_native_target(tftp_server_test CONSOLE)
    target_link_libraries(tftp_server_test PRIVATE ws2_32)
    add_test(NAME tftp_server COMMAND tftp_server_test)
    set_tests_properties(tftp_server PROPERTIES TIMEOUT 40)

    add_executable(mcp_server_test
        tests/integration/McpServerTest.cpp
        src/mcp/McpProtocol.cpp
        src/mcp/McpIpc.cpp
        src/mcp/McpHttpServer.cpp
        src/mcp/McpDispatcher.cpp
        src/mcp/McpService.cpp
        src/ai/LocalWorkspace.cpp
        src/tftp/TftpServer.cpp
        src/tftp/TftpFileSource.cpp
        src/power/PowerService.cpp
        src/logging/SessionLogger.cpp
        src/logging/OperationAuditLogger.cpp
        "${SERIALCTL_GENERATED_DIR}/tftp32.rc"
    )
    serialctl_configure_native_target(mcp_server_test CONSOLE)
    target_compile_definitions(mcp_server_test PRIVATE SERIALCTL_POWER_TESTING SERIALCTL_APP_VERSION="${SERIALCTL_CPP_VERSION}")
    target_link_libraries(mcp_server_test PRIVATE shell32 ws2_32 advapi32)
    add_test(NAME mcp_server COMMAND mcp_server_test)
    set_tests_properties(mcp_server PROPERTIES TIMEOUT 40)

    add_executable(tftp_packet_test
        tests/unit/TftpPacketUnitTest.cpp
        src/tftp/TftpServer.cpp
        src/tftp/TftpFileSource.cpp
        "${SERIALCTL_GENERATED_DIR}/tftp32.rc"
    )
    serialctl_configure_native_target(tftp_packet_test CONSOLE)
    target_link_libraries(tftp_packet_test PRIVATE ws2_32)
    add_test(NAME tftp_packet COMMAND tftp_packet_test)
    set_tests_properties(tftp_packet PROPERTIES TIMEOUT 20)

    add_executable(session_dispatcher_load_test
        tests/unit/SessionDispatcherLoadTest.cpp
        src/terminal/TerminalParseScheduler.cpp
        src/terminal/TerminalModel.cpp
        src/xfer/TransferProtocol.cpp
    )
    serialctl_configure_native_target(session_dispatcher_load_test CONSOLE)
    target_include_directories(session_dispatcher_load_test PRIVATE src/app src/terminal src/connections src/xfer)
    add_test(NAME session_dispatcher_load COMMAND session_dispatcher_load_test)
    set_tests_properties(session_dispatcher_load PROPERTIES TIMEOUT 30)

    add_executable(logger_circular_audit_test
        tests/unit/LoggerCircularAuditTest.cpp
        src/logging/SessionLogger.cpp
        src/logging/OperationAuditLogger.cpp
    )
    serialctl_configure_native_target(logger_circular_audit_test CONSOLE)
    target_include_directories(logger_circular_audit_test PRIVATE src/logging src/connections)
    target_link_libraries(logger_circular_audit_test PRIVATE shell32 advapi32)
    add_test(NAME logger_circular_audit COMMAND logger_circular_audit_test)
    set_tests_properties(logger_circular_audit PROPERTIES TIMEOUT 20)

    add_executable(ui_style_metrics_test tests/unit/UiStyleMetricsTest.cpp)
    serialctl_configure_native_target(ui_style_metrics_test CONSOLE)
    target_include_directories(ui_style_metrics_test PRIVATE src/app)
    target_link_libraries(ui_style_metrics_test PRIVATE ole32 msimg32 gdiplus gdi32 user32 comctl32)
    add_test(NAME ui_style_metrics COMMAND ui_style_metrics_test)
    set_tests_properties(ui_style_metrics PROPERTIES TIMEOUT 20)

    # T1 Layered CTest labels: tier:fast / tier:integration / tier:desktop_full + mod:<module>
    set_tests_properties(serial_ports_model boot_interrupt session_receive_dispatcher connection_profile
        PROPERTIES LABELS "tier:fast;mod:serial")
    set_tests_properties(tftp_packet
        PROPERTIES LABELS "tier:fast;mod:tftp")
    set_tests_properties(session_dispatcher_load
        PROPERTIES LABELS "tier:fast;mod:serial;mod:terminal")
    set_tests_properties(logger_circular_audit
        PROPERTIES LABELS "tier:fast;mod:logger")
    set_tests_properties(ui_settings_writer tool_presentation ui_buffered_paint command_macro ui_style_metrics
        PROPERTIES LABELS "tier:fast;mod:ui")
    set_tests_properties(transfer_protocol
        PROPERTIES LABELS "tier:fast;mod:xfer")
    set_tests_properties(performance_metrics
        PROPERTIES LABELS "tier:fast;mod:perf")
    set_tests_properties(terminal_parse_scheduler terminal_model terminal_decoder terminal_preview
        PROPERTIES LABELS "tier:fast;mod:terminal")
    set_tests_properties(ai_protocol local_workspace ai_pet_model workspace_instructions gateway_ai_client
        PROPERTIES LABELS "tier:fast;mod:ai")
    set_tests_properties(api_response
        PROPERTIES LABELS "tier:fast;mod:network")
    set_tests_properties(sftp_model
        PROPERTIES LABELS "tier:fast;mod:sftp")

    set_tests_properties(cancellable_io queued_transfer cmd_connection queued_resize
        PROPERTIES LABELS "tier:integration;mod:serial")
    set_tests_properties(ssh_lifecycle ssh_credentials ssh_lifecycle_delayed_start putty_host_key
        PROPERTIES LABELS "tier:integration;mod:ssh")
    set_tests_properties(terminal_throughput_benchmark
        PROPERTIES LABELS "tier:integration;mod:terminal;mod:perf")
    set_tests_properties(ai_client ai_voice_input ai_device_bridge
        PROPERTIES LABELS "tier:integration;mod:ai")
    set_tests_properties(update_client update_installer
        PROPERTIES LABELS "tier:integration;mod:update")
    set_tests_properties(session_logger
        PROPERTIES LABELS "tier:integration;mod:logger")
    set_tests_properties(power_service power_connection_gate
        PROPERTIES LABELS "tier:integration;mod:power")
    set_tests_properties(transfer_controller
        PROPERTIES LABELS "tier:integration;mod:xfer")
    set_tests_properties(api_server tcp_connection network_connect api_client linux_gateway_client websocket_deadline
        PROPERTIES LABELS "tier:integration;mod:network")
    set_tests_properties(shared_serial_protocol udp_serial serial_share_backpressure multi_serial
        PROPERTIES LABELS "tier:integration;mod:network;mod:serial")
    set_tests_properties(shared_terminal_response
        PROPERTIES LABELS "tier:integration;mod:network;mod:terminal")
    set_tests_properties(sftp_client sftp_controller
        PROPERTIES LABELS "tier:integration;mod:sftp")
    set_tests_properties(tftp_server
        PROPERTIES LABELS "tier:integration;mod:tftp")
    set_tests_properties(mcp_server
        PROPERTIES LABELS "tier:integration;mod:mcp")

    set_tests_properties(gui_instance ui_dialog_viewport ui_viewport_reentry_scroll ui_viewport_reentry_reset
        ui_glyph_cache ui_combo_paint ui_popup_menu
        PROPERTIES LABELS "tier:desktop_full;mod:ui")
    set_tests_properties(ai_pet_pane ai_pane ai_composer ai_reply_format ai_voice_composer ai_pane_layout_audit ai_device
        PROPERTIES LABELS "tier:desktop_full;mod:ai;mod:ui")
    set_tests_properties(log_command_ui
        PROPERTIES LABELS "tier:desktop_full;mod:ui;mod:logger;mod:command")
    set_tests_properties(settings_shortcuts_ui
        PROPERTIES LABELS "tier:desktop_full;mod:ui;mod:terminal;mod:command;mod:mcp")
    set_tests_properties(terminal_register_ui terminal_async_paint
        PROPERTIES LABELS "tier:desktop_full;mod:ui;mod:terminal")
    set_tests_properties(serial_card_title
        PROPERTIES LABELS "tier:desktop_full;mod:ui;mod:serial")
    set_tests_properties(transfer_pane_layout
        PROPERTIES LABELS "tier:desktop_full;mod:ui;mod:xfer")
    set_tests_properties(ssh_save_layout
        PROPERTIES LABELS "tier:desktop_full;mod:ui;mod:ssh")
endif()

if(BUILD_TESTING)
    set_tests_properties(api_server multi_serial shared_serial_protocol serial_share_backpressure linux_gateway_client PROPERTIES RUN_SERIAL TRUE)
endif()
