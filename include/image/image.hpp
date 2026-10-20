#pragma once

#include <string>
#include <utility>
#include <memory>
#include <vector>

class ImageStitcher;

struct Pixel {
    int x, y;
    unsigned char r, g, b, a;
};

class Image {
public:
    friend class ImageStitcher;
    Image();
    Image(const std::string& path);
    ~Image();

    Image(const Image& other);
    Image(Image&& other);
    Image& operator=(const Image& other);
    Image& operator=(Image&& other);

    static bool save(int w, int h, int channels, unsigned char* data, const std::string& path);

    [[nodiscard]] bool load(const std::string& path);
    [[nodiscard]] bool save(const std::string& path);

    int width() const { return m_width; }
    int height() const { return m_height; }
    int channels() const { return m_channels; }
    bool empty() const { return m_data == nullptr; }

    bool resize(int w, int h);// 修改尺寸
    bool crop(int x, int y, int w, int h);// 裁剪
    bool scale(float scale_x,float scale_y);// 缩放
    bool removeBackground();// 去除背景
    bool trim(); // 去除空白 
    bool setPixels(const std::vector<Pixel>& pixels);
    Image resize_new(int w, int h);// 返回新对象
    Image crop_new(int x, int y, int w, int h);
    Image scale_new(float scale_x,float scale_y);
    Image removeBackground_new();
    Image trim_new();
    Image setPixels_new(const std::vector<Pixel>& pixels);

private:

    struct StbiImageDeleter {
        void operator()(unsigned char* p) const noexcept { free(p); }
    };
    using StbiImagePtr = std::unique_ptr<unsigned char, StbiImageDeleter>;

    std::vector<float> preprocess();
    void rembg();
    static const int NET_INPUT_H = 320;
    static const int NET_INPUT_W = 320;
    int m_width;
    int m_height;
    int m_channels;
    StbiImagePtr m_data = nullptr;
};