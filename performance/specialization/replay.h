#pragma once

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <iomanip>
#include <iterator>
#include <limits>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>
#ifdef __linux__
#include <sched.h>
#endif

namespace RuntimeDeoptResearchBenchmark {
using Clock = std::chrono::steady_clock;

inline uint64_t HashBytes(const uint8_t* data, size_t size)
{
    uint64_t value = 14695981039346656037ULL;
    for (size_t i = 0; i < size; ++i) value = (value ^ data[i]) * 1099511628211ULL;
    return value;
}

inline std::string Hex(uint64_t value)
{
    std::ostringstream stream;
    stream << std::hex << std::setw(16) << std::setfill('0') << value;
    return stream.str();
}

inline bool IsBookOperation(char type)
{
    return std::string_view("AFECXDU").find(type) != std::string_view::npos;
}

inline size_t MessageSize(char type)
{
    switch (type)
    {
        case 'S': return 12; case 'R': return 39; case 'H': return 25;
        case 'Y': return 20; case 'L': return 26; case 'V': return 35;
        case 'W': return 12; case 'K': return 28; case 'A': return 36;
        case 'F': return 40; case 'E': return 31; case 'C': return 36;
        case 'X': return 23; case 'D': return 19; case 'U': return 35;
        case 'P': return 44; case 'Q': return 40; case 'B': return 19;
        case 'I': return 50; case 'N': return 20; case 'J': return 35;
        default: throw std::runtime_error("Unsupported ITCH message type: " + std::to_string(static_cast<unsigned char>(type)));
    }
}

struct Frame { size_t offset; size_t size; };
struct Input
{
    std::vector<uint8_t> bytes;
    std::vector<Frame> frames;
    std::map<char, size_t> types;
    size_t book_operations = 0;
    uint64_t hash = 0;
};

inline Input LoadInput(const std::string& path)
{
    std::ifstream file(path, std::ios::binary);
    if (!file) throw std::runtime_error("Cannot open input: " + path);
    Input input;
    input.bytes.assign(std::istreambuf_iterator<char>(file), {});
    if (file.bad() || input.bytes.empty()) throw std::runtime_error("Empty or unreadable input");
    size_t offset = 0;
    while (offset < input.bytes.size())
    {
        if (input.bytes.size() - offset < 2) throw std::runtime_error("Truncated ITCH length prefix");
        const size_t size = (static_cast<size_t>(input.bytes[offset]) << 8) | input.bytes[offset + 1];
        offset += 2;
        if ((size == 0) || (size > input.bytes.size() - offset))
            throw std::runtime_error("Truncated or empty ITCH frame at byte " + std::to_string(offset));
        const char type = static_cast<char>(input.bytes[offset]);
        if (size != MessageSize(type)) throw std::runtime_error("Invalid ITCH message size at byte " + std::to_string(offset));
        input.frames.push_back({offset, size});
        ++input.types[type];
        input.book_operations += IsBookOperation(type);
        offset += size;
    }
    input.hash = HashBytes(input.bytes.data(), input.bytes.size());
    return input;
}

inline uint64_t Now()
{
    std::atomic_signal_fence(std::memory_order_seq_cst);
    const auto value = std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now().time_since_epoch()).count();
    std::atomic_signal_fence(std::memory_order_seq_cst);
    return static_cast<uint64_t>(value);
}

inline std::string Quote(const std::string& text)
{
    std::ostringstream stream;
    stream << '"';
    for (unsigned char byte : text)
    {
        if ((byte == '"') || (byte == '\\')) stream << '\\' << static_cast<char>(byte);
        else if (byte < 32) stream << "\\u" << std::hex << std::setw(4) << std::setfill('0') << static_cast<int>(byte) << std::dec;
        else stream << static_cast<char>(byte);
    }
    stream << '"';
    return stream.str();
}

inline std::string Stats(std::vector<uint64_t>& values)
{
    std::sort(values.begin(), values.end());
    if (values.empty()) return "null";
    const auto percentile = [&](double p)
    {
        return values[static_cast<size_t>(std::ceil(p * static_cast<double>(values.size()))) - 1];
    };
    std::ostringstream stream;
    stream << "{\"count\":" << values.size() << ",\"min_ns\":" << values.front()
           << ",\"p50_ns\":" << percentile(0.5) << ",\"p90_ns\":" << percentile(0.9)
           << ",\"p99_ns\":" << percentile(0.99) << ",\"p99_9_ns\":" << percentile(0.999)
           << ",\"max_ns\":" << values.back() << '}';
    return stream.str();
}

inline size_t Number(const std::string& text)
{
    if (text.empty() || (text.find_first_not_of("0123456789") != std::string::npos))
        throw std::runtime_error("Expected nonnegative integer: " + text);
    size_t consumed = 0;
    const auto value = std::stoull(text, &consumed);
    if ((consumed != text.size()) || (value > std::numeric_limits<size_t>::max())) throw std::runtime_error("Integer out of range");
    return static_cast<size_t>(value);
}

inline void PinCpu(int cpu)
{
    if (cpu < 0) return;
#ifdef __linux__
    if (cpu >= CPU_SETSIZE) throw std::runtime_error("CPU exceeds CPU_SETSIZE");
    cpu_set_t set;
    CPU_ZERO(&set);
    CPU_SET(cpu, &set);
    if (sched_setaffinity(0, sizeof(set), &set) != 0) throw std::runtime_error("sched_setaffinity failed");
#else
    throw std::runtime_error("--cpu is supported on Linux only");
#endif
}

} // namespace RuntimeDeoptResearchBenchmark
