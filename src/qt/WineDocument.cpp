// Linux test bridge only. The Windows Qt target links CommandDocument directly.
#include "CommandDocument.h"
#include "Win32Helpers.h"
#include <fcntl.h>
#include <io.h>
#include <iostream>
#include <iterator>

int wmain(int argc, wchar_t** argv) {
    if (argc != 3) return 2;
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
    std::wstring text, error;
    if (std::wstring(argv[1]) == L"read") {
        if (serialctl::ReadCommandDocument(argv[2], text, error)) {
            std::cout << serialctl::WideToMultiByte(text, CP_UTF8);
            return 0;
        }
    } else if (std::wstring(argv[1]) == L"write") {
        std::string bytes(std::istreambuf_iterator<char>{std::cin}, {});
        text = serialctl::MultiByteToWide(reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size(), CP_UTF8);
        if (serialctl::WriteCommandDocument(argv[2], text, error)) return 0;
    } else return 2;
    std::cout << serialctl::WideToMultiByte(error, CP_UTF8);
    return 1;
}
