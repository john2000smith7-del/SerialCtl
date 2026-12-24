#include "BootInterrupt.h"
#include <iostream>
#include <stdexcept>
using serialctl::BootInterrupt;
static void Check(bool value,const char* note){if(!value)throw std::runtime_error(note);}
int main() {
    try {
        BootInterrupt boot;
        Check(boot.PreparePreset("uboot_space",0,100,300),"legacy preset must remain accepted");
        Check(boot.Status(100).preset=="uboot_stop"&&boot.Status(100).intervalMs==500,"legacy cadence migrates to requested 500ms");
        Check(boot.Poll(100).empty(),"prepared state must not precede restart");
        boot.RestartSubmitted(100);
        const auto burst=boot.PollBurst(100);
        Check(burst.bytes==" stop"&&boot.CanSend(burst.generation),"exact interrupt bytes and live generation");
        Check(boot.Poll(599).empty()&&boot.Poll(600)==" stop","500ms wire cadence");
        const std::string banner="\r\nU-Boot 2024\r\nHit any key to stop autoboot: 3\b2\b1\r\n";
        boot.Feed(banner.data(),banner.size(),601);
        Check(!boot.Status(601).entered,"banner and countdown cannot count as entry");
        const std::string prompt="\r\n \x1b[32m=>\x1b[0m stop";
        for(std::size_t i=0;i<prompt.size();++i)boot.Feed(prompt.data()+i,1,602+i);
        Check(boot.Status(700).entered&&boot.Status(700).state=="entered","fragmented colored/indented prompt must stop natively");
        Check(!boot.CanSend(burst.generation)&&boot.Poll(1200).empty(),"queued old bursts become invalid immediately");
        boot.Delivery(false,"a late queued write was cancelled");
        Check(boot.Status(1200).entered&&boot.Status(1200).state=="entered","late write cancellation cannot erase observed entry");
        Check(boot.PreparePreset("phytium_uefi_f2",0,1300),"next task may start after entered");
        boot.RestartSubmitted(1300);
        boot.Delivery(false,"late error from the previous cancelled task",burst.generation);
        Check(boot.Status(1300).state=="interrupting","old delivery error cannot stop a later generation");
        Check(!boot.CanSend(burst.generation)&&boot.Poll(1300)=="\x1bOQ"&&boot.Status(1300).intervalMs==300,"old generation cannot spill into unchanged UEFI strategy");
        boot.Cancel();
        for(const auto* named:{"U-Boot>","U-Boot #","hisilicon #"}) {
            Check(boot.PreparePreset("uboot_stop",0,2000),"named prompt prepare");
            boot.RestartSubmitted(2000);boot.Poll(2000);
            const std::string prose=std::string("\r\nexpected console prompt: ")+named+" \r\n";
            boot.Feed(prose.data(),prose.size(),2001);
            Check(!boot.Status(2001).entered,"quoted prompt in prose cannot stop");
            const std::string actual=std::string("\r\n")+named+" ";
            boot.Feed(actual.data(),actual.size(),2002);
            Check(boot.Status(2002).entered&&boot.Poll(3000).empty(),"named real prompt must stop");
        }
        Check(boot.PreparePreset("uboot_stop",0,4000),"OSC prepare");boot.RestartSubmitted(4000);boot.Poll(4000);
        const std::string title="\x1b]0;=> fake title\aBooting Linux\r\n";
        boot.Feed(title.data(),title.size(),4001);
        Check(!boot.Status(4001).entered,"OSC title cannot fake a prompt");
        boot.Cancel();
        Check(boot.Poll(5000).empty(),"explicit cancel stops all later output");
        // Verify U-Boot Ctrl+C holds off at t=0ms so Linux 'reboot' is never killed by SIGINT,
        // fires immediately on real reboot/boot transition output (catching RK3588 bootdelay=0),
        // and auto-stops with failure if Linux keeps echoing ^C without rebooting.
        {
            Check(boot.PreparePreset("uboot_ctrl_c", 0, 6000, 300), "uboot_ctrl_c must prepare");
            boot.RestartSubmitted(6000);
            Check(boot.PollBurst(6000).bytes.empty(), "uboot_ctrl_c must not emit ^C at t=0ms and kill Linux reboot");
            Check(boot.PollBurst(7000).bytes.empty(), "uboot_ctrl_c must hold off before reboot progress or 2.5s fallback");
            const std::string rebootMsg = "\r\n[123.45] reboot: Restarting system\r\nDDR d5483af87d\r\n";
            const auto triggered = boot.FeedBurst(rebootMsg.data(), rebootMsg.size(), 7100);
            Check(triggered.bytes == "\x03", "uboot_ctrl_c must fire ^C immediately once reboot/DDR output appears");
            const std::string prompt = "\r\n=> ";
            boot.Feed(prompt.data(), prompt.size(), 7500);
            Check(boot.Status(7500).entered && boot.Poll(8000).empty(), "uboot_ctrl_c must stop immediately on U-Boot prompt");

            // Stuck-shell auto-stop: fallback fires at +2.5s, repeated ^C past +6s auto-fails instead of looping forever.
            Check(boot.PreparePreset("uboot_ctrl_c", 0, 10000, 300), "stuck-shell prepare");
            boot.RestartSubmitted(10000);
            Check(boot.PollBurst(12499).bytes.empty() && boot.PollBurst(12500).bytes == "\x03", "quiet-reboot 2.5s fallback");
            for (int k = 1; k <= 12; ++k) {
                boot.PollBurst(12500 + k * 300);
                const std::string echo = "root@firefly:~# ^C\r\n";
                boot.Feed(echo.data(), echo.size(), 12500 + k * 300 + 10);
            }
            Check(boot.Status(16500).state == "failed" && boot.Poll(17000).empty(),
                  "uboot_ctrl_c must auto-stop if shell keeps echoing ^C without rebooting");
        }
        // Verify UEFI F2/F10/F12/Del/Esc presets send exact wire sequences (never GUI 232start).
        struct PresetExpect { const char* name; const char* bytes; bool uefi; };
        for (const PresetExpect& p : {
                PresetExpect{"uefi_f2", "\x1bOQ", true},
                PresetExpect{"uefi_f10", "\x1b[21~", true},
                PresetExpect{"uefi_f12", "\x1b[24~", true},
                PresetExpect{"uefi_del", "\x1b[3~", true},
                PresetExpect{"uefi_esc", "\x1b", true}}) {
            Check(boot.PreparePreset(p.name, 0, 20000, 300), "extended boot preset must prepare");
            boot.RestartSubmitted(20000);
            const auto b = boot.PollBurst(20000);
            Check(b.bytes == p.bytes, "extended boot preset must emit exact wire bytes");
            const std::string done = "\r\nBoot Manager\r\nBoot Maintenance Manager\r\n";
            boot.Feed(done.data(), done.size(), 20010);
            Check(boot.Status(20010).entered && boot.Poll(21000).empty(), "extended boot preset must stop immediately on entry");
        }
        std::cout<<"PASS: exact stop bytes/500ms, ANSI chunking, prompt evidence, cancellation generations and UEFI F2/F10/F12/Del/Esc\n";
        return 0;
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}

