#include "tools/io_tools.hpp"
#include <vector>
#include <fstream>
#include <openssl/evp.h>

std::string IO::read_image_base64(const std::string& path) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f) return "";

    std::streamsize size = f.tellg();
    f.seekg(0, std::ios::beg);

    std::vector<uint8_t> data(static_cast<size_t>(size));
    if (size > 0 && !f.read(reinterpret_cast<char*>(data.data()), size)) {
        return "";
    }

    size_t out_len = 4 * ((data.size() + 2) / 3);
    std::string out(out_len, '\0');

    int written = EVP_EncodeBlock(
        reinterpret_cast<unsigned char*>(&out[0]),
        data.data(),
        static_cast<int>(data.size()));

    if (written < 0) return "";
    out.resize(static_cast<size_t>(written));
    return out;
}

