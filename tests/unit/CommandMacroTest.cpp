#include "CommandMacroController.h"
#include "CommandDocument.h"
#include "FilePaths.h"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
using namespace serialctl;
namespace {
void Check(bool ok, const char* message) { if (!ok) throw std::runtime_error(message); }
void Write(const std::filesystem::path& path, const std::string& bytes) {
    std::ofstream file(path, std::ios::binary); file.write(bytes.data(), bytes.size());
    Check(file.good(), "write controlled command fixture");
}
std::string Read(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

void CheckIpCommandFiltering() {
    const struct { const wchar_t* input; const wchar_t* expected; } cases[] = {
        {L"//192.0.2.10", L"//192.0.2.10"},
        {L"//192.0.2.10/share", L"//192.0.2.10/share"},
        {L"//255.255.255.255", L"//255.255.255.255"},
        {L"//0.0.0.0/", L"//0.0.0.0/"},
        {L"//[2001:db8::10]", L"//[2001:db8::10]"},
        {L"//[2001:db8::10]/share", L"//[2001:db8::10]/share"},
        {L"//[::]", L"//[::]"},
        {L"//[::1]", L"//[::1]"},
        {L"//[2001:DB8::]", L"//[2001:DB8::]"},
        {L"//[2001:DB8:0:1:2:3:4:5]", L"//[2001:DB8:0:1:2:3:4:5]"},
        {L"//[::ffff:192.0.2.10]/share", L"//[::ffff:192.0.2.10]/share"},
        {L"//[ffff:ffff:ffff:ffff:ffff:ffff:255.255.255.255]/share",
         L"//[ffff:ffff:ffff:ffff:ffff:ffff:255.255.255.255]/share"},
        {L"mount -t cifs //192.0.2.10/share /mnt", L"mount -t cifs //192.0.2.10/share /mnt"},
        {L"\t//192.0.2.10\t//[::1]/share # note", L"\t//192.0.2.10\t//[::1]/share"},
        {L"//192.0.2.10/share // real note", L"//192.0.2.10/share"},
        {L"//[::1]\t/# real note", L"//[::1]"},
        {L"//192.0.2.10/share//leaf#tag", L"//192.0.2.10/share//leaf#tag"},
        {L"echo '//host //192.0.2.10' \"//[::1] # text\" // note",
         L"echo '//host //192.0.2.10' \"//[::1] # text\""},
        {LR"(echo \//host \#literal //192.0.2.10/share // note)",
         LR"(echo \//host \#literal //192.0.2.10/share)"},
        {LR"(echo "a\" //host" //192.0.2.10 /# note)", LR"(echo "a\" //host" //192.0.2.10)"},
        {L"curl https://host/path#tag // note 192.0.2.10", L"curl https://host/path#tag"},
        {L"", L""}, {L"   \t", L""}, {L"//", L""}, {L"//[]", L""},
        {L"// \u5907\u6ce8", L""}, {L"// 192.0.2.10 \u662f\u6d4b\u8bd5\u673a", L""},
        {L"// note mentions //192.0.2.10/share", L""}, {L"echo //note 192.0.2.10", L"echo"},
        {L"//host/share", L""}, {L"//192.0.2", L""}, {L"//192.0..10", L""},
        {L"//192.0.02.10", L""}, {L"//192.0.2.256/share", L""}, {L"//192.0.2.10.1", L""},
        {L"//192.0.2.10.example/share", L""}, {L"//255.255.255.255x", L""},
        {L"//192.0.2.10:445/share", L"//192.0.2.10:445/share"},
        {L"//172.20.160.1:7892", L"//172.20.160.1:7892"},
        {L"//172.20.160.1:7892 // proxy note", L"//172.20.160.1:7892"},
        {L"/run/user/1000", L"/run/user/1000"},
        {L"//[::1]:445/share", L"//[::1]:445/share"},
        {L"//192.0.2.10:0/share", L""}, {L"//192.0.2.10:080", L""},
        {L"//192.0.2.10:65536", L""}, {L"//192.0.2.10:abc", L""},
        {L"//192.0.2.10:", L""}, {L"//192.0.2.10, note", L""},
        {L"//2001:db8::10/share", L""}, {L"//[192.0.2.10]/share", L""},
        {L"//[2001:db8::10/share", L""}, {L"//[2001:db8::10]x/share", L""},
        {L"//[::1]:0/share", L""}, {L"//[::1]]/share", L""}, {L"//[::g]", L""},
        {L"//[:::1]", L""}, {L"//[1::2::3]", L""}, {L"//[1:2:3:4:5:6:7:]", L""},
        {L"//[1:2:3:4:5:6:7]", L""}, {L"//[1:2:3:4::5:6:7:8]", L""},
        {L"//[1:2:3:4:5:6:7:8:9]", L""}, {L"//[192.0.2.10::]", L""},
        {L"//[::ffff:192.0.2.256]", L""}, {L"//[12345::1]", L""},
        {L"//[fe80::1%3]/share", L""},
    };
    for (const auto& entry : cases) {
        const std::wstring line = entry.input;
        if (CommandLineText(line, {0, line.size(), line.size()}) != entry.expected) {
            std::wcerr << L"Unexpected IP command filter result for: " << line << L'\n';
            Check(false, "IP literal or remark boundary");
        }
    }

    const std::wstring doc = L"[[macro interval=500]]\r\n//192.0.2.10\n// note 192.0.2.10\r"
                             L"mount -t cifs //[2001:db8::10]/share /mnt // note\r\n[[/macro]]";
    const auto rows = CommandLines(doc);
    Check(FindCommandRemark(L"  \t# title") == 3, "indented whole-line marker offset");
    const std::wstring unicode = L"echo \U0001F680\u4e2d\t/# note";
    Check(FindCommandRemark(unicode) == 9 && StripCommandRemark(unicode) == L"echo \U0001F680\u4e2d",
          "remark offsets count UTF-16 code units and exclude preceding whitespace");
    Check(FindCommandRemark(L"[[macro interval=500]]") == std::wstring_view::npos &&
          FindCommandRemark(L"[[/macro]]") == std::wstring_view::npos,
          "filtered macro markers are not comments");
    const std::wstring mount = L"mount -t cifs //192.0.2.10/share /mnt // \u5907\u6ce8";
    Check(FindCommandRemark(mount) == mount.rfind(L"//"), "only the trailing marker starts the remark");
    const std::vector<std::wstring> expected{L"//192.0.2.10", L"mount -t cifs //[2001:db8::10]/share /mnt"};
    Check(CommandLineText(doc, rows[3]) == expected[1], "double-click row filter retains IP operand");
    Check(CommandSelection(doc, rows[1].start + 2, rows[1].start + 2) ==
          std::vector<std::wstring>{expected[0]}, "caret command keeps bare IP");
    Check(CommandSelection(doc, rows[3].start + 4, rows[1].start + 2) == expected,
          "reverse partial selection retains whole IP command rows only");

    CommandMacroController controller;
    CommandItem plan;
    plan.name = L"IP notebook fixture";
    plan.commands = CommandSelection(doc, 0, doc.size());
    Check(plan.commands == expected, "batch filters remarks and legacy macro markers");
    Check(controller.BeginPlan(std::move(plan), 42, 65001, L"\r\n"), "begin filtered notebook plan");
    for (int round = 0; round < 2; ++round) {
        for (const auto& command : expected) {
            std::wstring next;
            Check(controller.Next(42, true, next) && next == command + L"\r\n", "submit exact filtered plan step");
            controller.Accept();
        }
        Check(controller.Complete(), "filtered plan has no comment or marker step");
        if (round == 0) controller.RestartRound();
    }
    Check(controller.Stop(CommandMacroController::End::Submitted).accepted == expected.size(), "repeat round accounting");
    std::cout << "IP literal filtering, caret/row/selection and two simulated send rounds passed\n";
}
}
int main() {
    auto directory = std::filesystem::temp_directory_path() /
        (L"SerialCtl-macro-" + std::to_wstring(GetCurrentProcessId()));
    struct Cleanup { std::filesystem::path path; ~Cleanup() { std::error_code error; std::filesystem::remove_all(path, error); } } cleanup{directory};
    try {
        CheckIpCommandFiltering();
        std::filesystem::create_directories(directory);
        const auto path = directory / L"中文 commands.txt";
        // Real selection boundaries: partial text, reversed drags, CR/LF and Unicode offsets.
        const std::wstring document=L"# 标题\r\nuname -a\r\ncat /proc/cmdline\r\ndmesg | tail -n 20\r\n\r\n# 注释";
        const auto rows=CommandLines(document);
        const auto selected=CommandSelection(document,rows[1].start+3,rows[3].start+5);
        Check(selected==std::vector<std::wstring>{L"uname -a",L"cat /proc/cmdline",L"dmesg | tail -n 20"},"partial multiline selection expands to complete physical commands");
        Check(CommandSelection(document,rows[3].start+5,rows[1].start+3)==selected,"reverse selection retains source order");
        Check(CommandSelection(document,rows[1].start,rows[2].start)==std::vector<std::wstring>{L"uname -a"},"selection ending at next line column one excludes that untouched line");
        Check(CommandSelection(document,rows[2].start+4,rows[2].start+4)==std::vector<std::wstring>{L"cat /proc/cmdline"},"empty selection uses caret line");
        Check(CommandSelection(L"# note\n\n[[macro interval=500]]\rhelp\r[[/macro]]",0,1000)==std::vector<std::wstring>{L"help"},"comments, blanks and legacy macro delimiters never sent");
        const std::wstring notes = L"show version # board\r\ncat /proc/cmdline // note\r\n"
                                   L"help /# note\r\necho \"a # b // c\" # note\r\n"
                                   L"curl https://host/path#tag\r\n\\#literal\r\n// comment";
        Check(CommandSelection(notes, 0, notes.size()) == std::vector<std::wstring>{
                 L"show version", L"cat /proc/cmdline", L"help", L"echo \"a # b // c\"",
                 L"curl https://host/path#tag", L"#literal"}, "strip only standalone inline remark markers");
        std::wstring documentError;
        const auto plain=directory/L"笔记.txt";
        Check(WriteCommandDocument(plain.wstring(),document,documentError),"atomic notebook UTF8 save");
        std::wstring restored;
        Check(ReadCommandDocument(plain.wstring(),restored,documentError)&&restored==document,"notebook round trip preserves whitespace and comments");
        CommandMacroController controller;
        CommandItem plan(L"顺序提交", L"first"); plan.commands.push_back(L"second"); plan.intervalMs = 1;
        Check(controller.Replace({plan, {L"字面量", L"[[/macro]]"}}), "replace command list");
        Check(controller.Move(1, 0) && controller.Items()[0].name == L"字面量" && controller.Dirty(), "committed reorder belongs to controller");
        std::wstring error;
        Check(controller.SaveFile(path.wstring(), error), "atomic UTF-8 save");
        const auto saved = Read(path);
        Check(saved.rfind("\xef\xbb\xbf", 0) == 0 && saved.find("\\[[/macro]]\r\n") != std::string::npos,
              "BOM, CRLF and escaped literal markers retained");
        CommandMacroController loaded;
        Check(loaded.LoadFile(path.wstring(), error) && loaded.Items().size() == 2 &&
              loaded.Items()[0].commands.front() == L"[[/macro]]" && loaded.Items()[1].commands == plan.commands,
              "legacy command/macro format round trips");
        const auto invalid = directory / L"invalid.txt";
        for (const std::string bytes : {"[[macro interval=0]]\nfirst\n[[/macro]]\n", "[[macro interval=1]]\nfirst\n", "\xff\xfe", "[[/macro]]\n"}) {
            Write(invalid, bytes);
            Check(!loaded.LoadFile(invalid.wstring(), error) && loaded.Items().size() == 2 &&
                  loaded.Items()[0].commands.front() == L"[[/macro]]", "failed parsing retains active commands");
        }
        Check(SetFileAttributesW(path.c_str(), FILE_ATTRIBUTE_READONLY) != FALSE, "protect destination fixture");
        const bool refused = controller.SaveFile(path.wstring(), error);
        SetFileAttributesW(path.c_str(), FILE_ATTRIBUTE_NORMAL);
        Check(!refused && Read(path) == saved, "failed atomic replacement retains old file");
        for (const auto& file : std::filesystem::directory_iterator(directory))
            Check(file.path().extension() != L".tmp", "failed save removes only its unique temporary file");
        loaded.MarkSaved(); loaded.ProtectFile(true);
        Check(!loaded.ImportFile(path.wstring(), (directory / L"absent.txt").wstring(), error) &&
              loaded.FileProtected() && !loaded.Dirty(), "backup failure retains protected state and command list");
        Check(loaded.ImportFile(path.wstring(), path.wstring(), error) && loaded.Dirty() && !loaded.FileProtected(),
              "validated import creates backup before allowing replacement");
        Check(loaded.Begin(1, 42, 936, L"\r"), "begin binds immutable plan to one session and encoding");
        Check(!loaded.Move(0, 1) && !loaded.Erase(0) && !loaded.Replace({}), "running plan cannot be replaced or reordered");
        std::wstring next;
        Check(!loaded.Next(43, true, next) && !loaded.Next(42, false, next), "session change/disconnect cannot submit another step");
        Check(loaded.Next(42, true, next) && next == L"first\r" && loaded.Accepted() == 0, "reading next step never assumes acceptance");
        loaded.Accept();
        auto stopped = loaded.Stop(CommandMacroController::End::Interrupted, L"fixture write failure");
        Check(stopped.active && stopped.error && stopped.session == 42 && stopped.accepted == 1 && stopped.total == 2 &&
              stopped.message.find(L"执行状态未知") != std::wstring::npos && !loaded.Running(),
              "interruption records accepted steps without automatic retry");
        Check(!loaded.Stop(CommandMacroController::End::UserStopped).active, "repeated stop is inert");
        Check(loaded.Begin(1, 42, 65001, L"\r\n"), "restart is explicit");
        loaded.Accept(); loaded.Accept();
        Check(loaded.Complete() && loaded.Stop(CommandMacroController::End::Submitted).accepted == 2, "all accepted steps complete sequence");
        loaded.Activated(1, 42, 1000);
        Check(loaded.Duplicate(1, 42, 1100, 350) && !loaded.Duplicate(1, 43, 1100, 350) &&
              !loaded.Duplicate(1, 42, 1350, 350), "activation guard preserves session and exact repeat boundary");
        std::cout << "Command ownership, encoding/session plan, partial submission and safe legacy configuration passed\n";
    } catch (const std::exception& error) { std::cerr << "FAILED: " << error.what() << '\n'; return 1; }
    return 0;
}
