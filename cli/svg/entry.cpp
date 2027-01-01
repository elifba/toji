#include "cli.h"
#include <cstdint>
#include <cstring>
#include <iostream>
#include <limits>
#include <vector>

namespace {
void append_u32_le(std::vector<std::uint8_t>& out, std::uint32_t value)
{
    out.push_back(static_cast<std::uint8_t>(value & 0xffU));
    out.push_back(static_cast<std::uint8_t>((value >> 8U) & 0xffU));
    out.push_back(static_cast<std::uint8_t>((value >> 16U) & 0xffU));
    out.push_back(static_cast<std::uint8_t>((value >> 24U) & 0xffU));
}
}

int main(int argc, char* argv[])
{
    try {
        std::vector<std::uint8_t> packed;
        for (int i = 1; i < argc; ++i) {
            const auto* arg = argv[i];
            const std::size_t len = std::strlen(arg);
            if (len > std::numeric_limits<std::uint32_t>::max()) {
                std::cerr << "toji: Argument exceeds supported length.\n";
                return 2;
            }
            append_u32_le(packed, static_cast<std::uint32_t>(len));
            const auto* bytes = reinterpret_cast<const std::uint8_t*>(arg);
            packed.insert(packed.end(), bytes, bytes + len);
        }
        if (blood_thread_enter() != 0) {
            std::cerr << "toji: Cannot initialize runtime.\n";
            return 2;
        }
        const std::int32_t status = toji_cli_run(packed.empty() ? nullptr : packed.data(), packed.size());
        const bool trapped = blood_last_trap_code() != 0;
        blood_thread_leave();
        if (trapped) {
            std::cerr << "toji: Operation failed.\n";
            return 2;
        }
        return static_cast<int>(status);
    } catch (...) {
        std::cerr << "toji: Operation failed.\n";
        return 2;
    }
}
