#include "infra/plain/lines.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <istream>
#include <string>

namespace Plain {
Line nextLine(std::istream &file, std::string &line, std::int64_t &length) {
    line.clear();
    length = 0;
    std::array<char, std::size_t{16} * 1024> piece{};
    // loop bound: the bytes of the file. Each pass reads some or returns.
    while (true) {
        // Through the stream, not its buffer, which throws when the disk fails.
        file.getline(piece.data(), static_cast<std::streamsize>(piece.size()));
        const std::streamsize read = file.gcount();
        length += read;
        if (file.bad())
            return Line::Unreadable;
        // The newline is counted but not kept.
        const bool newline = file.good();
        if (line.size() <= MaxLine)
            line.append(piece.data(), static_cast<std::size_t>(newline ? read - 1 : read));
        if (newline)
            return line.size() > MaxLine ? Line::Oversize : Line::Complete;
        if (file.eof())
            return length == 0 ? Line::End : Line::Partial;
        if (read == 0)
            return Line::Unreadable;
        file.clear();  // the piece is full, and the line goes on
    }
}
}
