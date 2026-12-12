#pragma once
#include <cstdint>

namespace serialctl::qt::protocol {
// Little-endian stdin frames. 1..1 MiB are raw keyboard payload lengths.
constexpr std::uint32_t Resize = 0;
constexpr std::uint32_t Begin = 0xfffffff1; // UTF-16 selection endpoints, interval, UTF-8 length + document
constexpr std::uint32_t Next = 0xfffffff2;
constexpr std::uint32_t Stop = 0xfffffff3;
constexpr std::uint32_t Interrupt = 0xfffffff4;
constexpr std::uint32_t CmdSubmit = 0xfffffff5; // byte counts of completed lines and draft, then UTF-8
constexpr std::uint32_t BeginRepeat = 0xfffffff6; // Same payload as Begin, explicit opt-in per run
constexpr std::uint32_t Sftp = 0xfffffff7; // byte count followed by UTF-8 JSON
constexpr std::uint32_t MaxDocument = 4 * 1024 * 1024;
}
