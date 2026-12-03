// Sparse frame labels from an untimed replay. Both replays use absolute ITCH frame indices.
#pragma once

#include <cstdint>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace RuntimeDeoptResearchBenchmark {

struct FrameActivity
{
    uint64_t level_calls = 0;
    uint64_t top_calls = 0;
    uint64_t publications = 0;
};

inline void WriteLevelTrace(const std::string& path, const std::string& identity,
                            const std::vector<FrameActivity>& frames, size_t first)
{
    std::ofstream file(path);
    file << identity << '\n';
    size_t rows = 0;
    for (size_t i = first; i < frames.size(); ++i)
    {
        const auto& frame = frames[i];
        if (!frame.level_calls) continue;
        file << i << ' ' << frame.level_calls << ' ' << frame.top_calls << '\n';
        ++rows;
    }
    file << "end " << rows << '\n';
    file.close();
    if (!file) throw std::runtime_error("Cannot write level trace: " + path);
}

inline std::vector<FrameActivity> ReadLevelTrace(const std::string& path, const std::string& identity,
                                                  size_t first, size_t end)
{
    std::ifstream file(path);
    std::string line;
    if (!std::getline(file, line) || line != identity)
        throw std::runtime_error("Level trace does not match input, config, window or reference output");
    std::vector<FrameActivity> frames(end - first);
    size_t index, next = first, rows = 0;
    while (file >> std::ws && file.peek() != 'e')
    {
        uint64_t calls, top;
        if (!(file >> index >> calls >> top) || index < next || index >= end || !calls || top > calls)
            throw std::runtime_error("Invalid level trace row");
        frames[index - first] = {calls, top, 0};
        next = index + 1;
        ++rows;
    }
    size_t recorded;
    if (!(file >> line >> recorded) || line != "end" || recorded != rows || (file >> line))
        throw std::runtime_error("Incomplete level trace");
    return frames;
}
} // namespace RuntimeDeoptResearchBenchmark
