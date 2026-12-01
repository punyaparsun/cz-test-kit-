#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace vcore {

using i64 = std::int64_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;
using u8  = std::uint8_t;

struct State {
    i64 boundedState = 0;
    std::array<int, 4> behavior{{0, 0, 0, 0}};
    i64 alpha = 1, beta = 1, gamma = 0;
    i64 plusVector = 0, minusVector = 0;
    u32 token = 0xA7C39E21u;
};

struct HistoryCheckpoint {
    u64 chunkIdx = 0;
    u64 byteOffset = 0;
    u64 chunkBytes = 0;
    i64 czState = 0;
    u32 czToken = 0;
    u32 chunkHash = 0;
};

class BlackBox {
private:
    static constexpr i64 MOD = 10;
    static constexpr u32 TOKEN_MIX = 0xA7C39E21u;
    State s{};

    static constexpr std::array<std::array<int, 4>, 10> behaviorTable{{
        {{0,0,0,0}}, {{1,0,0,1}}, {{0,1,0,1}}, {{1,1,0,0}},
        {{0,0,1,1}}, {{1,0,1,0}}, {{0,1,1,0}}, {{1,1,1,1}},
        {{0,0,0,1}}, {{1,1,0,1}}
    }};

    static i64 mod10(i64 x) {
        i64 r = x % MOD;
        return r < 0 ? r + MOD : r;
    }

    static u32 rotl(u32 x, unsigned n) {
        n &= 31u;
        return n == 0 ? x : static_cast<u32>((x << n) | (x >> (32u - n)));
    }

    void finalize() {
        s.boundedState = mod10(s.boundedState);
        s.behavior = behaviorTable[static_cast<std::size_t>(s.boundedState)];
        u32 x = TOKEN_MIX ^ static_cast<u32>(s.boundedState);
        x ^= static_cast<u32>(s.behavior[0] | (s.behavior[1] << 1) |
                              (s.behavior[2] << 2) | (s.behavior[3] << 3)) << 4;
        x ^= static_cast<u32>(s.plusVector) ^ rotl(static_cast<u32>(s.minusVector), 11);
        x *= 0x9E3779B1u;
        s.token = rotl(x, 13);
    }

public:
    BlackBox() { reset(); }

    void reset() {
        s = State{};
        finalize();
    }

    void setCZCoefficients(i64 a, i64 b, i64 g) {
        s.alpha = a < 0 ? 0 : a;
        s.beta  = b < 0 ? 0 : b;
        s.gamma = g < 0 ? 0 : g;
        finalize();
    }

    // Restore CZ state directly from history checkpoint without reloading full file
    void restoreFromHistory(i64 savedState, i64 plusVec, i64 minusVec) {
        s.boundedState = mod10(savedState);
        s.plusVector = plusVec;
        s.minusVector = minusVec;
        finalize();
    }

    // Fast chunk-level CZ state step for low-load streaming on modest hardware (e.g. Raspberry Pi)
    void stepChunk(const u8* data, std::size_t len, u64 chunkIdx) {
        if (data == nullptr || len == 0) return;
        const i64 pIn = static_cast<i64>((data[0] >> 4) & 0x0fu) + static_cast<i64>(chunkIdx & 7u);
        const i64 mIn = static_cast<i64>(data[len - 1] & 0x0fu);
        s.plusVector  = pIn * s.alpha;
        s.minusVector = mIn * s.beta;
        s.boundedState = mod10(s.boundedState + s.plusVector - s.minusVector - s.gamma * s.boundedState);
        finalize();
    }

    // Optional byte-level state step for secret/compact mode
    void stepByte(u8 b) {
        s.plusVector  = static_cast<i64>((b >> 4) & 0x0fu) * s.alpha;
        s.minusVector = static_cast<i64>(b & 0x0fu) * s.beta;
        s.boundedState = mod10(s.boundedState + s.plusVector - s.minusVector - s.gamma * s.boundedState);
        finalize();
    }

    const State& inspect() const { return s; }
    u32 token() const { return s.token; }
};

class CZHistoryMap {
public:
    static u32 fastHash(const u8* data, std::size_t len) {
        u32 h = 2166136261u;
        for (std::size_t i = 0; i < len; ++i) {
            h ^= data[i];
            h *= 16777619u;
        }
        return h;
    }

    // Maps each processed chunk in CZ history log (lightweight metadata, no duplicate raw payload)
    static bool appendCheckpoint(const std::string& historyPath, const HistoryCheckpoint& cp) {
        std::ofstream hlog(historyPath, std::ios::binary | std::ios::app);
        if (!hlog) return false;
        hlog.write(reinterpret_cast<const char*>(&cp.chunkIdx), sizeof(cp.chunkIdx));
        hlog.write(reinterpret_cast<const char*>(&cp.byteOffset), sizeof(cp.byteOffset));
        hlog.write(reinterpret_cast<const char*>(&cp.chunkBytes), sizeof(cp.chunkBytes));
        hlog.write(reinterpret_cast<const char*>(&cp.czState), sizeof(cp.czState));
        hlog.write(reinterpret_cast<const char*>(&cp.czToken), sizeof(cp.czToken));
        hlog.write(reinterpret_cast<const char*>(&cp.chunkHash), sizeof(cp.chunkHash));
        hlog.flush();
        return static_cast<bool>(hlog);
    }

    // Reads last valid checkpoint from CZ history to recover after crash
    static bool loadLastCheckpoint(const std::string& historyPath, HistoryCheckpoint& lastCp) {
        std::ifstream hlog(historyPath, std::ios::binary);
        if (!hlog) return false;

        constexpr std::size_t recSize =
            sizeof(u64) + sizeof(u64) + sizeof(u64) + sizeof(i64) + sizeof(u32) + sizeof(u32);

        HistoryCheckpoint cur{};
        bool found = false;
        while (hlog.peek() != std::char_traits<char>::eof()) {
            HistoryCheckpoint tmp{};
            if (!hlog.read(reinterpret_cast<char*>(&tmp.chunkIdx), sizeof(tmp.chunkIdx)) ||
                !hlog.read(reinterpret_cast<char*>(&tmp.byteOffset), sizeof(tmp.byteOffset)) ||
                !hlog.read(reinterpret_cast<char*>(&tmp.chunkBytes), sizeof(tmp.chunkBytes)) ||
                !hlog.read(reinterpret_cast<char*>(&tmp.czState), sizeof(tmp.czState)) ||
                !hlog.read(reinterpret_cast<char*>(&tmp.czToken), sizeof(tmp.czToken)) ||
                !hlog.read(reinterpret_cast<char*>(&tmp.chunkHash), sizeof(tmp.chunkHash))) {
                break; // Partial trailing record from a sudden crash is safely ignored
            }
            cur = tmp;
            found = true;
        }
        (void)recSize;
        if (found) lastCp = cur;
        return found;
    }

    static void printHistorySummary(const std::string& historyPath) {
        std::ifstream hlog(historyPath, std::ios::binary);
        if (!hlog) {
            std::cout << "No CZ history log found at: " << historyPath << "\n";
            return;
        }
        u64 count = 0;
        u64 totalMappedBytes = 0;
        HistoryCheckpoint last{};
        while (hlog.read(reinterpret_cast<char*>(&last.chunkIdx), sizeof(last.chunkIdx)) &&
               hlog.read(reinterpret_cast<char*>(&last.byteOffset), sizeof(last.byteOffset)) &&
               hlog.read(reinterpret_cast<char*>(&last.chunkBytes), sizeof(last.chunkBytes)) &&
               hlog.read(reinterpret_cast<char*>(&last.czState), sizeof(last.czState)) &&
               hlog.read(reinterpret_cast<char*>(&last.czToken), sizeof(last.czToken)) &&
               hlog.read(reinterpret_cast<char*>(&last.chunkHash), sizeof(last.chunkHash))) {
            ++count;
            totalMappedBytes += last.chunkBytes;
        }
        std::cout << "=== CZ History Map Summary ===\n"
                  << "History File      : " << historyPath << "\n"
                  << "Mapped Chunks     : " << count << "\n"
                  << "Mapped Bytes      : " << totalMappedBytes << "\n"
                  << "Last Byte Offset  : " << (count > 0 ? (last.byteOffset + last.chunkBytes) : 0ULL) << "\n"
                  << "Last CZ State     : " << (count > 0 ? last.czState : 0LL) << "\n"
                  << "Last CZ Token     : 0x" << std::hex << std::setw(8) << std::setfill('0')
                  << (count > 0 ? last.czToken : 0u) << std::dec << "\n";
    }
};

class PiLoadRunner {
public:
    // Normal / Low-Load Mode + CZ History mapping (no duplicate payload reload)
    static bool runNormalLowLoad(const std::string& inPath, const std::string& outPath,
                                 const std::string& historyPath = "cz_history.log",
                                 std::size_t chunkBytes = 1048576,
                                 bool resumeFromHistory = false) {
        std::ifstream fin(inPath, std::ios::binary);
        if (!fin) {
            std::cerr << "Error opening input file for normal low-load mode.\n";
            return false;
        }

        BlackBox box;
        box.setCZCoefficients(1, 1, 0);

        u64 totalBytes = 0;
        u64 chunkIdx = 0;
        u64 startOffset = 0;

        if (resumeFromHistory) {
            HistoryCheckpoint lastCp{};
            if (CZHistoryMap::loadLastCheckpoint(historyPath, lastCp)) {
                startOffset = lastCp.byteOffset + lastCp.chunkBytes;
                chunkIdx = lastCp.chunkIdx + 1;
                totalBytes = startOffset;
                box.restoreFromHistory(lastCp.czState, 0, 0);
                fin.seekg(static_cast<std::streamoff>(startOffset), std::ios::beg);
                std::cout << "[CZ Recovery] Resuming from byte offset " << startOffset
                          << " (chunk " << chunkIdx << ", CZ state " << lastCp.czState << ")\n";
            }
        } else {
            // Fresh run clears stale history log
            std::ofstream clearLog(historyPath, std::ios::binary | std::ios::trunc);
        }

        std::ios::openmode outMode = std::ios::binary | (resumeFromHistory && startOffset > 0
            ? (std::ios::in | std::ios::out)
            : std::ios::trunc);
        std::ofstream fout(outPath, outMode);
        if (!fout.is_open() && resumeFromHistory && startOffset > 0) {
            fout.clear();
            fout.open(outPath, std::ios::binary | std::ios::app);
        }
        if (!fout) {
            std::cerr << "Error opening output file for normal low-load mode.\n";
            return false;
        }
        if (resumeFromHistory && startOffset > 0) {
            fout.seekp(static_cast<std::streamoff>(startOffset), std::ios::beg);
        }

        std::vector<u8> buf(chunkBytes);
        auto t0 = std::chrono::steady_clock::now();

        while (fin) {
            const u64 curOffset = static_cast<u64>(fin.tellg());
            fin.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(buf.size()));
            const auto got = static_cast<std::size_t>(fin.gcount());
            if (got == 0) break;

            box.stepChunk(buf.data(), got, chunkIdx);
            fout.write(reinterpret_cast<const char*>(buf.data()), static_cast<std::streamsize>(got));
            fout.flush();

            HistoryCheckpoint cp{};
            cp.chunkIdx = chunkIdx;
            cp.byteOffset = curOffset;
            cp.chunkBytes = static_cast<u64>(got);
            cp.czState = box.inspect().boundedState;
            cp.czToken = box.token();
            cp.chunkHash = CZHistoryMap::fastHash(buf.data(), got);
            CZHistoryMap::appendCheckpoint(historyPath, cp);

            totalBytes += got;
            ++chunkIdx;
        }

        auto t1 = std::chrono::steady_clock::now();
        const double ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
        const double mb = static_cast<double>(totalBytes) / (1024.0 * 1024.0);
        const double mbs = (ms > 0.0) ? (mb / (ms / 1000.0)) : 0.0;

        std::cout << std::fixed << std::setprecision(2);
        std::cout << "=== Raspberry Pi Normal Low-Load Mode (with CZ History) ===\n"
                  << "Bytes Processed : " << totalBytes << " (" << mb << " MB)\n"
                  << "Chunks          : " << chunkIdx << "\n"
                  << "History Log     : " << historyPath << "\n"
                  << "Elapsed Time    : " << ms << " ms (" << (ms / 1000.0) << " s)\n"
                  << "Throughput      : " << mbs << " MB/s\n"
                  << "Final CZ State  : " << box.inspect().boundedState << "\n"
                  << "Final Token     : 0x" << std::hex << std::setw(8) << std::setfill('0')
                  << box.token() << std::dec << "\n";
        return true;
    }

    // Secret / Compact Mode: simple reversible RLE check only when size reduction is actually achieved
    static bool packSecretIfSmaller(const std::string& inPath, const std::string& outPath) {
        std::ifstream fin(inPath, std::ios::binary | std::ios::ate);
        if (!fin) {
            std::cerr << "Error opening input file for secret pack.\n";
            return false;
        }
        const u64 origSize = static_cast<u64>(fin.tellg());
        fin.seekg(0, std::ios::beg);

        std::vector<u8> data(static_cast<std::size_t>(origSize));
        if (origSize > 0 &&
            !fin.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(origSize))) {
            std::cerr << "Error reading input file.\n";
            return false;
        }

        BlackBox box;
        box.setCZCoefficients(1, 1, 0);

        std::vector<u8> rle;
        rle.reserve(data.size());
        std::size_t i = 0;
        while (i < data.size()) {
            const u8 val = data[i];
            std::size_t run = 1;
            while (i + run < data.size() && data[i + run] == val && run < 255) {
                ++run;
            }
            box.stepByte(val);
            rle.push_back(static_cast<u8>(run));
            rle.push_back(val);
            i += run;
        }

        const bool smaller = (rle.size() < data.size());
        std::ofstream fout(outPath, std::ios::binary | std::ios::trunc);
        if (!fout) {
            std::cerr << "Error opening output file for secret pack.\n";
            return false;
        }

        const u8 flag = smaller ? 1u : 0u;
        fout.write("CZS1", 4);
        fout.write(reinterpret_cast<const char*>(&flag), 1);
        fout.write(reinterpret_cast<const char*>(&origSize), sizeof(origSize));

        if (smaller) {
            const u64 rleSz = static_cast<u64>(rle.size());
            fout.write(reinterpret_cast<const char*>(&rleSz), sizeof(rleSz));
            if (!rle.empty()) {
                fout.write(reinterpret_cast<const char*>(rle.data()), static_cast<std::streamsize>(rle.size()));
            }
        } else {
            if (!data.empty()) {
                fout.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
            }
        }
        fout.flush();

        const u64 outBytes = static_cast<u64>(fout.tellp());
        std::cout << "=== Secret Mode Size Check ===\n"
                  << "Original Bytes : " << origSize << "\n"
                  << "Output Bytes   : " << outBytes << "\n"
                  << "Size Reduced   : " << (smaller ? "YES" : "NO (kept raw payload)") << "\n"
                  << "Final Token    : 0x" << std::hex << std::setw(8) << std::setfill('0')
                  << box.token() << std::dec << "\n";
        return true;
    }
};

} // namespace vcore

int main(int argc, char** argv) {
    using namespace vcore;
    if (argc == 4 && std::string(argv[1]) == "--normal-stream") {
        return PiLoadRunner::runNormalLowLoad(argv[2], argv[3], "cz_history.log", 1048576, false) ? 0 : 1;
    }
    if (argc == 4 && std::string(argv[1]) == "--recover") {
        return PiLoadRunner::runNormalLowLoad(argv[2], argv[3], "cz_history.log", 1048576, true) ? 0 : 1;
    }
    if (argc == 3 && std::string(argv[1]) == "--history") {
        CZHistoryMap::printHistorySummary(argv[2]);
        return 0;
    }
    if (argc == 4 && std::string(argv[1]) == "--secret-pack") {
        return PiLoadRunner::packSecretIfSmaller(argv[2], argv[3]) ? 0 : 1;
    }
    std::cerr << "Usage:\n"
              << "  " << argv[0] << " --normal-stream INPUT_FILE OUT_FILE\n"
              << "  " << argv[0] << " --recover INPUT_FILE OUT_FILE\n"
              << "  " << argv[0] << " --history HISTORY_LOG_FILE\n"
              << "  " << argv[0] << " --secret-pack INPUT_FILE OUT_CZS\n";
    return 2;
}
