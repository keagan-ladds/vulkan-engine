#include "VideoFile.hpp"

#include <stb_image_write.h>

#include <algorithm>

namespace veditor {

std::string encodeJpeg(int width, int height, const uint8_t* rgba, int quality)
{
    std::string out;
    stbi_write_jpg_to_func([](void* to, void* data, int size) { static_cast<std::string*>(to)->append(static_cast<const char*>(data), size_t(size)); }, &out, width, height, 4, rgba, quality);
    return out;
}

namespace {

/// Text and little-endian numbers, as RIFF files have them.
struct Bytes {
    std::string text;
    Bytes& tag(const char* t)
    {
        text.append(t, 4);
        return *this;
    }
    Bytes& u32(uint32_t v)
    {
        for (int i = 0; i < 4; ++i) text += char(v >> (8 * i) & 255u);
        return *this;
    }
    Bytes& u16(uint32_t v)
    {
        text += char(v & 255u);
        text += char(v >> 8 & 255u);
        return *this;
    }
};

} // namespace

bool VideoFile::open(const std::filesystem::path& file, int width, int height, int framesPerSecond)
{
    close();
    m_width = width;
    m_height = height;
    m_rate = std::max(framesPerSecond, 1);
    m_largest = 0;
    m_end = 4;
    m_index.clear();
    m_out.open(file, std::ios::binary | std::ios::trunc);
    if (m_out) header(); // (again at the end, with the numbers)
    return bool(m_out);
}

void VideoFile::header()
{
    const uint32_t frames = uint32_t(m_index.size()), index = frames * 16;
    Bytes b;
    b.tag("RIFF").u32(4 + 8 + 192 + 8 + m_end + 8 + index).tag("AVI ");
    b.tag("LIST").u32(192).tag("hdrl");
    b.tag("avih").u32(56).u32(1000000u / uint32_t(m_rate)).u32(m_largest * uint32_t(m_rate)).u32(0).u32(0x10); // (it has an index)
    b.u32(frames).u32(0).u32(1).u32(m_largest).u32(uint32_t(m_width)).u32(uint32_t(m_height)).u32(0).u32(0).u32(0).u32(0);
    b.tag("LIST").u32(116).tag("strl");
    b.tag("strh").u32(56).tag("vids").tag("MJPG").u32(0).u32(0).u32(0).u32(1).u32(uint32_t(m_rate)).u32(0).u32(frames).u32(m_largest).u32(0xffffffffu).u32(0);
    b.u16(0).u16(0).u16(uint32_t(m_width)).u16(uint32_t(m_height));
    b.tag("strf").u32(40).u32(40).u32(uint32_t(m_width)).u32(uint32_t(m_height)).u16(1).u16(24).tag("MJPG").u32(uint32_t(m_width * m_height * 3)).u32(0).u32(0).u32(0).u32(0);
    b.tag("LIST").u32(m_end).tag("movi");
    m_out.write(b.text.data(), std::streamsize(b.text.size()));
}

bool VideoFile::add(const std::string& jpeg)
{
    if (!m_out.is_open() || uint64_t(m_end) + jpeg.size() + 16 * (m_index.size() + 1) > 2'000'000'000ull) return false;
    const uint32_t size = uint32_t(jpeg.size());
    Bytes b;
    b.tag("00dc").u32(size);
    m_out.write(b.text.data(), 8);
    m_out.write(jpeg.data(), std::streamsize(size));
    if (size & 1u) m_out.put('\0');
    m_index.push_back({m_end, size});
    m_end += 8 + size + (size & 1u);
    m_largest = std::max(m_largest, size);
    return bool(m_out);
}

bool VideoFile::close()
{
    if (!m_out.is_open()) return false;
    Bytes b;
    b.tag("idx1").u32(uint32_t(m_index.size() * 16));
    for (const Entry& e : m_index) b.tag("00dc").u32(0x10).u32(e.offset).u32(e.size); // (each a key frame)
    m_out.write(b.text.data(), std::streamsize(b.text.size()));
    m_out.seekp(0);
    header();
    const bool ok = bool(m_out);
    m_out.close();
    return ok;
}

} // namespace veditor
