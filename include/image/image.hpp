#pragma once

#include <cstdlib>
#include <memory>
#include <string>
#include <utility>
#include <vector>

class ImageStitcher;

class Image
{
   public:
    friend class ImageStitcher;

    // 单边像素上限。对外公开:工具层校验参数时要用同一个数,
    // 以前在 image_tool.cpp 里另抄了一份 8192,两边改一处就不同步了
    static constexpr int MAX_IMAGE_DIMENSION = 8192;

    Image();
    Image(const std::string& path);
    ~Image() = default;

    Image(const Image& other);
    Image(Image&& other) noexcept;
    Image& operator=(const Image& other);
    Image& operator=(Image&& other) noexcept;

    // 直接写像素到文件。格式按扩展名选(png/jpg/bmp/tga),认不出按 png
    static bool
    save(int w, int h, int channels, const unsigned char* data, const std::string& path);

    // 去背景模型路径,默认 "models/u2netp.onnx"(相对工作目录)。
    // 必须在第一次 removeBackground 之前调用才生效
    static void set_model_path(const std::string& path);
    static std::string model_path();

    [[nodiscard]] bool load(const std::string& path);
    [[nodiscard]] bool save(const std::string& path) const;

    int width() const
    {
        return m_width;
    }
    int height() const
    {
        return m_height;
    }
    int channels() const
    {
        return m_channels;
    }
    bool hasAlpha() const
    {
        return m_channels == 4;
    }
    bool empty() const
    {
        return !m_is_valid;
    }

    bool resize(int w, int h);                 // 改尺寸(最近邻,像素风要的就是这个)
    bool crop(int x, int y, int w, int h);     // 裁剪
    bool scale(float scale_x, float scale_y);  // 按比例缩放
    bool removeBackground();                   // 去背景,3 通道会自动补成 4 通道
    bool trim();                               // 按 alpha 裁掉四周空白,要求 4 通道
    bool convertToRGBA();                      // 3 通道 -> 4 通道(alpha 全 255)

    Image resize_new(int w, int h) const;
    Image crop_new(int x, int y, int w, int h) const;
    Image scale_new(float scale_x, float scale_y) const;
    Image removeBackground_new() const;
    Image trim_new() const;

   private:
    struct StbiImageDeleter
    {
        void operator()(unsigned char* p) const noexcept
        {
            free(p);
        }
    };
    using StbiImagePtr = std::unique_ptr<unsigned char, StbiImageDeleter>;

    std::vector<float> preprocess() const;
    bool rembg();

    static constexpr int NET_INPUT_H = 320;
    static constexpr int NET_INPUT_W = 320;

    int m_width = 0;
    int m_height = 0;
    int m_channels = 0;
    StbiImagePtr m_data = nullptr;
    bool m_is_valid = false;
};
