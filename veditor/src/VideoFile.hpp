#pragma once

// Pictures and videos as files, for the agents' tools: JPEG, and video as Motion JPEG in an .avi file, which needs
// no video encoder and which every player and ffmpeg read.

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace veditor {

/// A picture as a JPEG file.
/// @param rgba rows from the top, 4 bytes a pixel
/// @param quality 1 to 100
std::string encodeJpeg(int width, int height, const uint8_t* rgba, int quality);

/// Writes a video a frame at a time.
class VideoFile {
public:
    ~VideoFile() { close(); }
    /// Starts the file; its folder has to be there.
    /// @return false if it can't be written
    bool open(const std::filesystem::path& file, int width, int height, int framesPerSecond);
    /// The next frame.
    /// @param jpeg a JPEG file of the video's size
    /// @return false if the disk is full, or the video longer than an .avi file can be (2 GB)
    bool add(const std::string& jpeg);
    /// Completes the file.
    /// @return whether all of it was written
    bool close();
    int frames() const { return int(m_index.size()); } ///< Added so far.

private:
    struct Entry {
        uint32_t offset, size;
    };
    void header();

    std::ofstream m_out;
    int m_width = 0, m_height = 0, m_rate = 0;
    uint32_t m_largest = 0, m_end = 0; ///< the largest frame; the bytes in the "movi" list
    std::vector<Entry> m_index;
};

} // namespace veditor
