#include "common/image_format.hpp"

#include <cstddef>

#include "common/str_util.hpp"

namespace image_format
{

std::string mime_from_path(const std::string& path)
{
    const std::string ext = str::file_ext(path);
    if (ext.empty())
        return "application/octet-stream";

    if (ext == "png")
        return "image/png";
    if (ext == "jpg" || ext == "jpeg")
        return "image/jpeg";
    if (ext == "gif")
        return "image/gif";
    if (ext == "webp")
        return "image/webp";
    if (ext == "bmp")
        return "image/bmp";
    if (ext == "wav")
        return "audio/wav";
    if (ext == "mp3")
        return "audio/mpeg";
    return "application/octet-stream";
}

bool is_supported_input(const std::string& path)
{
    const std::string ext = str::file_ext(path);
    return ext == "png" || ext == "jpg" || ext == "jpeg" || ext == "webp";
}

std::string sniff(const std::string& bytes)
{
    // 越界读一律当 0,短到不足 4 字节的输入自然落到"认不出"
    const auto at = [&bytes](std::size_t i) -> unsigned char
    { return i < bytes.size() ? static_cast<unsigned char>(bytes[i]) : 0; };

    // PNG: 89 50 4E 47
    if (at(0) == 0x89 && at(1) == 'P' && at(2) == 'N' && at(3) == 'G')
        return "png";

    // JPEG: FF D8 FF(第四个字节是段标记,不固定)
    if (at(0) == 0xFF && at(1) == 0xD8 && at(2) == 0xFF)
        return "jpg";

    // WEBP: "RIFF" + 4 字节长度 + "WEBP"
    if (bytes.size() >= 12 && bytes.compare(0, 4, "RIFF") == 0 && bytes.compare(8, 4, "WEBP") == 0)
    {
        return "webp";
    }

    return std::string();
}

}  // namespace image_format
