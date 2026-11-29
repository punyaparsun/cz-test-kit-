Vishwakarma CZ + Nano-Bytes Engine (Raspberry Pi & Linux C++17)

Standalone C++17 reference engine optimized for Raspberry Pi (ARM64/ARMv7) and Linux edge environments. Focused on low CPU load, fast read/write throughput, and deterministic state routing (--normal-stream), with an optional compact mode (--secret-pack) for sensitive payloads.

Requirements

Raspberry Pi OS (64-bit or 32-bit) / Debian / Ubuntu Linux

g++ with C++17 support (build-essential)

python3 and sha256sum (for sample file generation and bit-for-bit integrity checks)

Raspberry Pi / Debian Setup

sudo apt update
sudo apt install -y build-essential python3 coreutils


Build

Compile the C++17 binary directly on Raspberry Pi:

g++ -std=c++17 -O3 -Wall -Wextra vishwakarma_pi_engine.cpp -o vishwakarma_pi_engine


(Optional — if using build/test helper scripts)

chmod +x build.sh run_test.sh
./build.sh vishwakarma_pi_engine.cpp ./vishwakarma_pi_engine


Quick Start & Benchmarking

1. Normal Low-Load Mode (Fast Read/Write + CZ State Stream)

Ideal for large media, sensor feeds, and general high-throughput data without high processor strain:

./vishwakarma_pi_engine --normal-stream input_file.bin out_normal.bin
sha256sum input_file.bin out_normal.bin


2. Secret / Compact Mode (Reversible Size Reduction Check)

Ideal for sensitive/structured files where reducing disk/transmission footprint is beneficial:

./vishwakarma_pi_engine --secret-pack secret_file.bin out_secret.czs
ls -lh secret_file.bin out_secret.czs


3. Test on Your Own File (e.g., 300 MB or 1 GB Media / Binary File)

Measure exact wall time, system load (user/sys CPU), and memory (Max RSS) on Raspberry Pi:

/usr/bin/time -v ./vishwakarma_pi_engine --normal-stream /path/to/your_file.mp4 ./out_normal.mp4
sha256sum /path/to/your_file.mp4 ./out_normal.mp4


(If /usr/bin/time is not installed, run sudo apt install -y time or use built-in time)

Evaluation Note

Provided for technical evaluation on Raspberry Pi and Linux edge hardware. Please share actual elapsed time (ms), CPU load (user/sys), peak memory (Max RSS), throughput (MB/s), and SHA-256 verification results after testing.
