#pragma once


#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace skkbot2::gui::gif {

struct Frame {
    std::vector<unsigned char> rgba;
    int delayMs = 0;
};

struct Result {
    bool ok = false;
    bool truncated = false;
    std::string error;
    int width = 0;
    int height = 0;
    int loop = -1;
    std::vector<Frame> frames;
};

bool looksLikeGif(const unsigned char* data, size_t size);

Result decode(const unsigned char* data, size_t size);

}
