#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>
#ifdef _WIN32
#include "TransferProtocol.h"
#include "Win32Helpers.h"
#include <array>
#endif
namespace serialctl {
inline bool IsValidDbcsTrailByte(std::uint8_t byte) {
    return byte >= 0x40 && byte != 0x7f && byte != 0xff;
}

// Walk from a known boundary: DBCS trail bytes may look like lead bytes.
template <class IsLeadByte> size_t IncompleteDbcsTail(const std::vector<std::uint8_t> &bytes, IsLeadByte isLead) {
    size_t index = 0;
    while (index < bytes.size()) {
        if (isLead(bytes[index])) {
            if (index + 1 == bytes.size())
                return 1;
            if (IsValidDbcsTrailByte(bytes[index + 1]))
                index += 2;
            else
                ++index;
        } else
            ++index;
    }
    return 0;
}
inline bool IsValidUtf8TrailByte(std::uint8_t lead, size_t j, std::uint8_t b) {
    if ((b & 0xc0) != 0x80) return false;
    if (j == 1) {
        if (lead == 0xe0 && b < 0xa0) return false; // Overlong 3-byte
        if (lead == 0xed && b > 0x9f) return false; // Surrogate pair U+D800..U+DFFF
        if (lead == 0xf0 && b < 0x90) return false; // Overlong 4-byte
        if (lead == 0xf4 && b > 0x8f) return false; // Above U+10FFFF
    }
    return true;
}

inline size_t IncompleteUtf8Tail(const std::vector<std::uint8_t> &bytes) {
    size_t index = 0;
    while (index < bytes.size()) {
        auto lead = bytes[index];
        size_t length = lead >= 0xc2 && lead <= 0xdf   ? 2
                        : lead >= 0xe0 && lead <= 0xef ? 3
                        : lead >= 0xf0 && lead <= 0xf4 ? 4
                                                       : 1;
        size_t available = bytes.size() - index;
        bool valid = true;
        for (size_t j = 1; j < length && j < available; ++j)
            valid = valid && IsValidUtf8TrailByte(lead, j, bytes[index + j]);
        if (valid && available < length)
            return available;
        index += valid ? length : 1;
    }
    return 0;
}
#ifdef _WIN32
class TerminalDecoder {
  public:
    static constexpr UINT AutoChineseCodePage = 0xFFFFFFFFu;

    UINT DetectedCodePage() const { return autoResolvedPage_; }

    std::wstring Decode(const std::vector<std::uint8_t> &data, UINT page) {
        std::wstring result;
        if (page_ && page_ != page && !pending_.empty()) {
            result = L"\xfffd";
            pending_.clear();
            zmodemScanState_ = ZmodemScan::Idle;
            zmodemHexCount_ = 0;
        }
        page_ = page;
        size_t start = pending_.size();
        pending_.insert(pending_.end(), data.begin(), data.end());

        // ZMODEM HEX header trailing control byte normalization:
        // When detecting a ZMODEM HEX frame (**\x18B followed by hex digits),
        // normalize frame ending sequence (\r\x8a or \x8d\x8a) so 0x8a -> 0x0a ('\n')
        // and 0x8d -> 0x0d ('\r') without producing U+FFFD question marks.
        for (size_t i = start; i < pending_.size(); ++i) {
            std::uint8_t b = pending_[i];
            switch (zmodemScanState_) {
            case ZmodemScan::Idle:
                if (b == '*') zmodemScanState_ = ZmodemScan::Star1;
                break;
            case ZmodemScan::Star1:
                if (b == '*') zmodemScanState_ = ZmodemScan::Star2;
                else zmodemScanState_ = ZmodemScan::Idle;
                break;
            case ZmodemScan::Star2:
                if (b == 0x18) zmodemScanState_ = ZmodemScan::Zdle;
                else if (b == '*') zmodemScanState_ = ZmodemScan::Star2;
                else zmodemScanState_ = ZmodemScan::Idle;
                break;
            case ZmodemScan::Zdle:
                if (b == 'B') {
                    zmodemScanState_ = ZmodemScan::Hex;
                    zmodemHexCount_ = 0;
                } else {
                    zmodemScanState_ = (b == '*') ? ZmodemScan::Star1 : ZmodemScan::Idle;
                }
                break;
            case ZmodemScan::Hex:
                if (const int digit = HexDigit(b); digit >= 0 && zmodemHexCount_ < 2 * zmodemHeader_.size()) {
                    auto &byte = zmodemHeader_[zmodemHexCount_ / 2];
                    byte = static_cast<std::uint8_t>(zmodemHexCount_ % 2 ? byte | digit : digit << 4);
                    ++zmodemHexCount_;
                } else if (zmodemHexCount_ == 2 * zmodemHeader_.size() && (b == 0x0d || b == 0x8d) &&
                           xfer::Crc16(zmodemHeader_.data(), zmodemHeader_.size()) == 0) {
                    if (b == 0x8d) pending_[i] = 0x0d;
                    zmodemScanState_ = ZmodemScan::SawCr;
                } else {
                    zmodemScanState_ = (b == '*') ? ZmodemScan::Star1 : ZmodemScan::Idle;
                }
                break;
            case ZmodemScan::SawCr:
                if (b == 0x8a) {
                    pending_[i] = 0x0a;
                    zmodemScanState_ = ZmodemScan::Idle;
                } else if (b == 0x0d || b == 0x8d) {
                    if (b == 0x8d) pending_[i] = 0x0d;
                } else if (b == 0x0a) {
                    zmodemScanState_ = ZmodemScan::Idle;
                } else {
                    zmodemScanState_ = (b == '*') ? ZmodemScan::Star1 : ZmodemScan::Idle;
                }
                break;
            }
        }

        if (page == AutoChineseCodePage) {
            result += DecodeAutoPending();
            return result;
        }

        UINT effective = page == 20936 && !IsValidCodePage(20936) ? 936 : page;
        size_t tail = effective == CP_UTF8 ? IncompleteUtf8Tail(pending_)
                                           : IncompleteDbcsTail(pending_, [effective](std::uint8_t b) {
                                                 return IsDBCSLeadByteEx(effective, b) != FALSE;
                                             });
        size_t n = pending_.size() - tail;
        result += DecodeFixedRange(pending_.data(), n, effective);
        pending_.erase(pending_.begin(), pending_.begin() + n);
        return result;
    }
    void Reset() {
        pending_.clear();
        page_ = 0;
        autoResolvedPage_ = CP_UTF8;
        zmodemScanState_ = ZmodemScan::Idle;
        zmodemHexCount_ = 0;
    }

  private:
    static std::wstring DecodeFixedRange(const std::uint8_t* ptr, size_t n, UINT effective) {
        std::wstring result;
        if (n == 0) return result;
        if (effective == CP_UTF8) {
            result += MultiByteToWide(ptr, n, effective);
        } else {
            size_t chunkStart = 0;
            size_t i = 0;
            while (i < n) {
                if (IsDBCSLeadByteEx(effective, ptr[i])) {
                    if (i + 1 < n && IsValidDbcsTrailByte(ptr[i + 1])) {
                        i += 2;
                    } else {
                        if (i > chunkStart)
                            result += MultiByteToWide(ptr + chunkStart, i - chunkStart, effective);
                        result += L'\xfffd';
                        ++i;
                        chunkStart = i;
                    }
                } else {
                    ++i;
                }
            }
            if (n > chunkStart)
                result += MultiByteToWide(ptr + chunkStart, n - chunkStart, effective);
        }
        return result;
    }

    std::wstring DecodeAutoPending() {
        std::wstring result;
        const size_t total = pending_.size();
        size_t pos = 0;
        while (pos < total) {
            if (pending_[pos] < 0x80) {
                size_t end = pos + 1;
                while (end < total && pending_[end] < 0x80) ++end;
                result.reserve(result.size() + (end - pos));
                for (size_t k = pos; k < end; ++k) result.push_back(static_cast<wchar_t>(pending_[k]));
                pos = end;
                continue;
            }
            // Scan a non-ASCII token up to a byte < 0x40 (unambiguous delimiter in both UTF-8 and GBK)
            // or two consecutive ASCII bytes (since GBK trail bytes consume at most one 0x40..0x7E byte).
            size_t tokenEnd = pos + 1;
            while (tokenEnd < total && (tokenEnd - pos) < 512) {
                const std::uint8_t b = pending_[tokenEnd];
                if (b < 0x40) break;
                if (b < 0x80 && pending_[tokenEnd - 1] < 0x80) break;
                ++tokenEnd;
            }
            const bool atStreamEnd = (tokenEnd == total) && ((tokenEnd - pos) < 512);
            const std::uint8_t* slice = pending_.data() + pos;
            const size_t len = tokenEnd - pos;

            // Analyze UTF-8 structural validity & trailing incomplete prefix.
            bool utf8Ok = true;
            size_t utf8Long = 0;
            size_t utf8Two = 0;
            size_t utf8Tail = 0;
            for (size_t j = 0; j < len;) {
                const std::uint8_t b = slice[j];
                if (b < 0x80) {
                    ++j;
                    continue;
                }
                const size_t seqLen = (b >= 0xc2 && b <= 0xdf) ? 2
                                    : (b >= 0xe0 && b <= 0xef) ? 3
                                    : (b >= 0xf0 && b <= 0xf4) ? 4
                                                               : 0;
                if (seqLen == 0) {
                    utf8Ok = false;
                    break;
                }
                const size_t avail = len - j;
                const size_t checkCount = avail < seqLen ? avail : seqLen;
                for (size_t k = 1; k < checkCount; ++k) {
                    if (!IsValidUtf8TrailByte(b, k, slice[j + k])) {
                        utf8Ok = false;
                        break;
                    }
                }
                if (!utf8Ok) break;
                if (avail < seqLen) {
                    utf8Tail = avail;
                    break;
                }
                if (seqLen >= 3) ++utf8Long;
                else ++utf8Two;
                j += seqLen;
            }

            // Analyze GBK/CP936 DBCS validity & trailing incomplete lead byte.
            bool gbkOk = true;
            size_t gbkPairs = 0;
            size_t gb2312C4PlusPairs = 0;
            size_t gbkTail = 0;
            for (size_t j = 0; j < len;) {
                const std::uint8_t b = slice[j];
                if (b >= 0x81 && b <= 0xfe) {
                    if (j + 1 == len) {
                        gbkTail = 1;
                        break;
                    }
                    const std::uint8_t trail = slice[j + 1];
                    if (IsValidDbcsTrailByte(trail)) {
                        ++gbkPairs;
                        if (b >= 0xc4 && b <= 0xdf && trail >= 0xa1 && trail <= 0xbf)
                            ++gb2312C4PlusPairs;
                        j += 2;
                    } else {
                        gbkOk = false;
                        ++j;
                    }
                } else if (b >= 0x80) {
                    gbkOk = false;
                    ++j;
                } else {
                    ++j;
                }
            }

            if (atStreamEnd) {
                if (utf8Ok && utf8Tail > 0) {
                    if (utf8Long > 0 && len > utf8Tail) {
                        autoResolvedPage_ = CP_UTF8;
                        result += DecodeFixedRange(slice, len - utf8Tail, CP_UTF8);
                        pos += len - utf8Tail;
                    }
                    break;
                }
                if (!utf8Ok && gbkTail > 0) {
                    if (len > gbkTail) {
                        if (gbkPairs > 0) autoResolvedPage_ = 936;
                        result += DecodeFixedRange(slice, len - gbkTail, 936);
                        pos += len - gbkTail;
                    }
                    break;
                }
            }

            UINT chosen = CP_UTF8;
            if (utf8Ok && utf8Tail == 0 && utf8Long > 0) {
                chosen = CP_UTF8;
                autoResolvedPage_ = CP_UTF8;
            } else if (!utf8Ok || utf8Tail > 0) {
                chosen = 936;
                if (gbkPairs > 0) autoResolvedPage_ = 936;
            } else if (utf8Two > 0) {
                // Disambiguate pure 2-byte sequences (C2..DF + 80..BF) where GB2312 Hanzi can overlap UTF-8 Latin-Ext.
                if (autoResolvedPage_ == 936 && gbkOk && gbkPairs > 0) {
                    chosen = 936;
                } else if (gbkOk && gbkPairs == utf8Two && gb2312C4PlusPairs == gbkPairs) {
                    chosen = 936;
                    autoResolvedPage_ = 936;
                } else {
                    chosen = CP_UTF8;
                }
            }

            size_t emitLen = len;
            if (atStreamEnd) {
                const size_t tail = chosen == CP_UTF8 ? utf8Tail : gbkTail;
                if (tail > 0 && tail < len) emitLen = len - tail;
            }
            result += DecodeFixedRange(slice, emitLen, chosen);
            pos += emitLen;
            if (emitLen < len) break;
        }
        pending_.erase(pending_.begin(), pending_.begin() + pos);
        return result;
    }

    static int HexDigit(std::uint8_t byte) {
        if (byte >= '0' && byte <= '9') return byte - '0';
        if (byte >= 'a' && byte <= 'f') return byte - 'a' + 10;
        if (byte >= 'A' && byte <= 'F') return byte - 'A' + 10;
        return -1;
    }
    enum class ZmodemScan { Idle, Star1, Star2, Zdle, Hex, SawCr };
    ZmodemScan zmodemScanState_ = ZmodemScan::Idle;
    // ZHEX has five header bytes followed by a big-endian CRC-16.
    std::array<std::uint8_t, 7> zmodemHeader_{};
    size_t zmodemHexCount_ = 0;
    std::vector<std::uint8_t> pending_;
    UINT page_ = 0;
    UINT autoResolvedPage_ = CP_UTF8;
};
#endif
} // namespace serialctl
