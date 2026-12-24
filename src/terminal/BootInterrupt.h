#pragma once
#include <algorithm>
#include <cstdint>
#include <mutex>
#include <string>

namespace serialctl {
// Runs next to the receiving transport, before UI/model/network round trips.
// Bytes returned here are only submissions; success requires a fresh prompt.
class BootInterrupt {
public:
    struct Burst {std::string bytes;std::uint64_t generation=0;};
    struct Snapshot {
        std::string state = "idle", pattern, prompt, error, preset;
        unsigned submitted = 0, intervalMs = 80;
        bool matched = false, entered = false, untilStopped = false;
        std::uint64_t remainingMs = 0;
    };
    bool Arm(std::string pattern, std::string bytes, std::string prompt, unsigned seconds, std::uint64_t now) {
        const auto printable = [](const std::string &s) {
            return !s.empty() && std::all_of(s.begin(), s.end(), [](unsigned char c) { return c >= 32 && c < 127; });
        };
        if (!printable(pattern) || pattern.size() > 128 || !printable(bytes) || bytes.size() > 32 ||
            !printable(prompt) || prompt.size() > 128 || seconds < 1 || seconds > 120) return false;
        std::lock_guard<std::mutex> lock(mutex_);
        status_ = {};
        status_.state = "armed";
        ++generation_;
        status_.pattern = std::move(pattern);
        status_.prompt = std::move(prompt);
        continuous_ = false;
        bytes_ = std::move(bytes);
        tail_.clear();
        tailStartsLine_ = true;
        escapeState_ = 0;
        deadline_ = now + seconds * 1000ull;
        nextSend_ = 0;
        return true;
    }
    // Built-in U-Boot and UEFI strategies. Prepare before queuing reboot; no
    // interrupt bytes may precede an accepted restart command on that transport.
    static bool IsUefiPreset(const std::string& p) {
        return p == "phytium_uefi_f2" || p == "uefi_f2" || p == "uefi_f10" ||
               p == "uefi_f12" || p == "uefi_del" || p == "uefi_esc";
    }
    static bool IsUbootPreset(const std::string& p) {
        return p == "uboot_stop" || p == "uboot_space" || p == "uboot_ctrl_c";
    }
    bool PreparePreset(const std::string& preset, unsigned seconds, std::uint64_t now, unsigned intervalMs = 300) {
        const bool uboot = IsUbootPreset(preset);
        const bool uefi = IsUefiPreset(preset);
        if ((!uboot && !uefi) || seconds > 120 ||
            (intervalMs != 150 && intervalMs != 300 && intervalMs != 500)) return false;
        std::lock_guard<std::mutex> lock(mutex_);
        if (Active()) return false;
        status_ = {};
        status_.state = "prepared";
        ++generation_;
        ctrlcGrace_ = false;
        ctrlcArmed_ = true;
        sawBootProgress_ = false;
        restartAt_ = now;
        ctrlcFallbackAt_ = 0;
        if (preset == "uboot_stop" || preset == "uboot_space") {
            status_.preset = "uboot_stop";
            status_.intervalMs = 500;
            status_.prompt = "=>";
            bytes_ = " stop";
        } else if (preset == "uboot_ctrl_c") {
            status_.preset = "uboot_ctrl_c";
            // Rockchip/embedded U-Boot often uses bootdelay=0 (sub-2s total reboot);
            // 150ms cadence catches the narrow Hotkey window cleanly once reboot starts.
            status_.intervalMs = intervalMs == 500 ? 300 : 150;
            status_.prompt = "=>";
            bytes_ = "\x03";
            ctrlcGrace_ = true;
            ctrlcArmed_ = false;
        } else {
            status_.preset = preset;
            status_.intervalMs = intervalMs == 150 ? 300 : intervalMs;
            status_.prompt = "UEFI setup/boot menu";
            if (preset == "uefi_f10") bytes_ = "\x1b[21~";
            else if (preset == "uefi_f12") bytes_ = "\x1b[24~";
            else if (preset == "uefi_del") bytes_ = "\x1b[3~";
            else if (preset == "uefi_esc") bytes_ = "\x1b";
            else bytes_ = "\x1bOQ"; // phytium_uefi_f2 / uefi_f2: raw VT100 F2 (never GUI 232start)
        }
        continuous_ = true;
        tail_.clear(); tailStartsLine_ = true;
        escapeState_ = 0;
        deadline_ = seconds ? now + seconds * 1000ull : 0;
        nextSend_ = now;
        return true;
    }
    void RestartSubmitted(std::uint64_t now) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (status_.state != "prepared") return;
        status_.state = "interrupting";
        restartAt_ = now;
        if (ctrlcGrace_) {
            // Never transmit Ctrl+C at t=0ms right after "reboot\r" — on real Linux
            // that sends SIGINT to reboot/systemctl and aborts the reboot! Wait until
            // receive-path detects shutdown/boot progress, or a 2.5s quiet-reboot fallback.
            ctrlcArmed_ = false;
            ctrlcFallbackAt_ = now + 2500ull;
            nextSend_ = ctrlcFallbackAt_;
        } else {
            nextSend_ = now;
        }
        Recognize();
    }
    Burst FeedBurst(const char *data, size_t size, std::uint64_t now) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!Active() || (deadline_ && now >= deadline_)) return {Step(now),generation_};
        // Match across receive chunks while keeping a fixed bounded tail.
        for (size_t offset = 0; offset < size; offset += 512) {
            for(size_t i=offset;i<std::min(size,offset+512);++i) {
                const auto c=static_cast<unsigned char>(data[i]);
                if(escapeState_==1) {escapeState_=c=='['?2:c==']'?3:(c=='('||c==')')?5:0;continue;}
                if(escapeState_==2) {if(c>=0x40&&c<=0x7e)escapeState_=0;continue;}
                if(escapeState_==3) {if(c==7)escapeState_=0;else if(c==27)escapeState_=4;continue;}
                if(escapeState_==4) {escapeState_=c=='\\'?0:3;continue;}
                if(escapeState_==5) {escapeState_=0;continue;}
                if(c==27) {escapeState_=1;continue;}
                if(c=='\b'||c==127) {if(!tail_.empty()&&tail_.back()!='\r'&&tail_.back()!='\n')tail_.pop_back();continue;}
                if(c>=32||c=='\r'||c=='\n')tail_.push_back(static_cast<char>(c));
                else if(c=='\t')tail_.push_back(' ');
            }
            if (status_.state != "prepared" && Recognize()) return {};
            if (ctrlcGrace_ && status_.state == "interrupting") {
                if (!sawBootProgress_ && HasBootTransition()) {
                    sawBootProgress_ = true;
                    if (!ctrlcArmed_) {
                        ctrlcArmed_ = true;
                        nextSend_ = now;
                    }
                } else if (ctrlcArmed_ && !sawBootProgress_ && now >= restartAt_ + 6000ull &&
                           status_.submitted >= 10 && CountToken("^C") >= 5) {
                    status_.state = "failed";
                    status_.error = "Reboot did not start (Linux shell is still echoing ^C); stopped automatically";
                    ++generation_;
                    return {};
                }
            }
            if (!continuous_ && !status_.matched && tail_.find(status_.pattern) != std::string::npos) {
                status_.matched = true;
                status_.state = "interrupting";
                nextSend_ = now;
            }
            if (tail_.size() > 1024) {
                // After trimming, offset 0 is a real line start only if the dropped
                // byte before it was a line terminator.
                const size_t drop = tail_.size() - 1024;
                tailStartsLine_ = tail_[drop - 1] == '\r' || tail_[drop - 1] == '\n';
                tail_.erase(0, drop);
            }
        }
        return {Step(now),generation_};
    }
    std::string Feed(const char* data,size_t size,std::uint64_t now) {return FeedBurst(data,size,now).bytes;}
    Burst PollBurst(std::uint64_t now) {std::lock_guard<std::mutex> lock(mutex_);return {Step(now),generation_};}
    std::string Poll(std::uint64_t now) {
        return PollBurst(now).bytes;
    }
    bool CanSend(std::uint64_t generation) const {
        std::lock_guard<std::mutex> lock(mutex_);
        return generation==generation_&&status_.state=="interrupting";
    }
    void Delivery(bool accepted, std::string error,std::uint64_t generation=0) {
        if (accepted) return;
        std::lock_guard<std::mutex> lock(mutex_);
        if(!Active()||(generation&&generation!=generation_))return;
        status_.state = "failed";
        status_.error = std::move(error);
    }
    void Cancel() {
        std::lock_guard<std::mutex> lock(mutex_);
        if (Active()) {status_.state = "canceled";++generation_;}
    }
    Snapshot Status(std::uint64_t now) const {
        std::lock_guard<std::mutex> lock(mutex_);
        Snapshot result = status_;
        result.remainingMs = Active() && deadline_ && now < deadline_ ? deadline_ - now : 0;
        result.untilStopped = continuous_ && !deadline_;
        return result;
    }
private:
    bool Active() const { return status_.state == "prepared" || status_.state == "armed" || status_.state == "interrupting"; }
    bool HasPrompt(const std::string& prompt) const {
        for(auto at=tail_.find(prompt);at!=std::string::npos;at=tail_.find(prompt,at+1)) {
            auto start=at;while(start&&(tail_[start-1]==' '||tail_[start-1]=='\t'))--start;
            const auto end=at+prompt.size();
            if(((start==0&&tailStartsLine_)||(start>0&&(tail_[start-1]=='\r'||tail_[start-1]=='\n')))&&
               (end==tail_.size()||tail_[end]==' '||tail_[end]=='\t'||tail_[end]=='\r'||tail_[end]=='\n'))return true;
        }
        return false;
    }
    bool Recognize() {
        bool found = false;
        if (IsUefiPreset(status_.preset)) {
            // A vendor/UEFI banner or "Press F2" instruction is not entry.
            // Require actual, distinctive menu content or a fresh shell prompt.
            found = (tail_.find("Boot Manager") != std::string::npos &&
                     tail_.find("Boot Maintenance Manager") != std::string::npos) ||
                    (tail_.find("Setup Utility") != std::string::npos && tail_.find("Main") != std::string::npos &&
                     tail_.find("Advanced") != std::string::npos && tail_.find("Save & Exit") != std::string::npos) ||
                    (tail_.find("Select Boot Device") != std::string::npos &&
                     tail_.find("UEFI") != std::string::npos);
        } else {
            found=HasPrompt(status_.prompt);
            if(!found && IsUbootPreset(status_.preset)) {
                // Match a real line prompt, including ANSI-colored prompts and
                // named U-Boot consoles. Banners/countdown prose are not entry.
                for(const auto* prompt:{"U-Boot>","U-Boot#","U-Boot #","hisilicon #","HiSilicon #"}) {
                    const std::string candidate=prompt;
                    if(HasPrompt(candidate)) {
                        found=true;status_.prompt=candidate;break;
                    }
                }
            }
        }
        if (found) { status_.state = "entered"; status_.entered = true; }
        return found;
    }
    bool HasBootTransition() const {
        for (const char* marker : {
                 "Restarting system", "System Reboot", "reboot:", "Stopping ", "Power down",
                 "DDR ", "LPDDR", "U-Boot", "SPL:", "Trusted Firmware", "BL31",
                 "Hotkey", "Hit key", "Hit any key", "autoboot"}) {
            if (tail_.find(marker) != std::string::npos) return true;
        }
        return false;
    }
    unsigned CountToken(const char* token) const {
        unsigned count = 0;
        const std::string needle(token);
        for (size_t pos = tail_.find(needle); pos != std::string::npos; pos = tail_.find(needle, pos + needle.size()))
            ++count;
        return count;
    }
    std::string Step(std::uint64_t now) {
        if (!Active()) return {};
        if (deadline_ && now >= deadline_) { status_.state = "timed_out"; return {}; }
        if (status_.state == "prepared" || (!continuous_ && (!status_.matched || status_.submitted >= 3))) return {};
        if (ctrlcGrace_ && !ctrlcArmed_) {
            if (now < ctrlcFallbackAt_) return {};
            ctrlcArmed_ = true;
            nextSend_ = now;
        }
        if (now < nextSend_) return {};
        ++status_.submitted;
        nextSend_ = now + status_.intervalMs;
        return bytes_;
    }
    mutable std::mutex mutex_;
    Snapshot status_;
    std::string bytes_, tail_;
    bool tailStartsLine_ = true;
    bool continuous_ = false;
    bool ctrlcGrace_ = false;
    bool ctrlcArmed_ = true;
    bool sawBootProgress_ = false;
    std::uint64_t deadline_ = 0, nextSend_ = 0, restartAt_ = 0, ctrlcFallbackAt_ = 0;
    std::uint64_t generation_ = 0;
    int escapeState_ = 0;
};
} // namespace serialctl
