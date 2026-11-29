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

class PiLoadRunner {
public:
    // Normal / Low-Load Mode: fast chunked read/write + CZ state tracking (no heavy per-byte loop)
    static bool runNormalLowLoad(const std::string& inPath, const std::string& outPath,
                                 std::size_t chunkBytes = 1048576) {
        std::ifstream fin(inPath, std::ios::binary);
        std::ofstream fout(outPath, std::ios::binary | std::ios::trunc);
        if (!fin || !fout) {
            std::cerr << "Error opening files for normal low-load mode.\n";
            return false;
        }

        BlackBox box;
        box.setCZCoefficients(1, 1, 0);

        std::vector<u8> buf(chunkBytes);
        u64 totalBytes = 0;
        u64 chunkIdx = 0;

        auto t0 = std::chrono::steady_clock::now();
        while (fin) {
            fin.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(buf.size()));
            const auto got = static_cast<std::size_t>(fin.gcount());
            if (got == 0) break;

            box.stepChunk(buf.data(), got, chunkIdx++);
            fout.write(reinterpret_cast<const char*>(buf.data()), static_cast<std::streamsize>(got));
            totalBytes += got;
        }
        fout.flush();
        auto t1 = std::chrono::steady_clock::now();

        const double ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
        const double mb = static_cast<double>(totalBytes) / (1024.0 * 1024.0);
        const double mbs = (ms > 0.0) ? (mb / (ms / 1000.0)) : 0.0;

        std::cout << std::fixed << std::setprecision(2);
        std::cout << "=== Raspberry Pi Normal Low-Load Mode ===\n"
                  << "Bytes Processed : " << totalBytes << " (" << mb << " MB)\n"
                  << "Chunks          : " << chunkIdx << "\n"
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
        return PiLoadRunner::runNormalLowLoad(argv[2], argv[3]) ? 0 : 1;
    }
    if (argc == 4 && std::string(argv[1]) == "--secret-pack") {
        return PiLoadRunner::packSecretIfSmaller(argv[2], argv[3]) ? 0 : 1;
    }
    std::cerr << "Usage:\n"
              << "  " << argv[0] << " --normal-stream INPUT_FILE OUT_FILE\n"
              << "  " << argv[0] << " --secret-pack INPUT_FILE OUT_CZS\n";
    return 2;
}
