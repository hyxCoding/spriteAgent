#include "common/image_format.hpp"

#include "common/str_util.hpp"

namespace image_format
{

std::string mime_from_path(const std::string& path)
{
    if (str::file_ext(path) == "png")
        return "image/png";
    return "application/octet-stream";
}

bool is_png_path(const std::string& path)
{
    return str::file_ext(path) == "png";
}

}  // namespace image_format
