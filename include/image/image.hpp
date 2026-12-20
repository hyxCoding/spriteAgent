#pragma once

#include <cstdlib>
#include <memory>
#include <string>
#include <vector>

struct Rect
{
    int x;
    int y;
    int w;
    int h;
};

class Image
{
   public:
    // 单边像素上限,工具层校验参数时共用同一个数
    static constexpr int MAX_IMAGE_DIMENSION = 8192;

    Image();
    Image(const std::string& path);
    ~Image() = default;

    Image(const Image& other);
    Image(Image&& other) noexcept;
    Image& operator=(const Image& other);
    Image& operator=(Image&& other) noexcept;

    // 直接写像素到文件。只写 png,不看扩展名;通道数必须是 4
    static bool
    save(int w, int h, int channels, const unsigned char* data, const std::string& path);

    // 用现成的 RGBA 像素构造图片,内部拷贝一份;参数不合法时返回空图
    static Image from_rgba(int w, int h, const unsigned char* data);

    // 只读文件头的 24 字节拿宽高,不解码像素。
    // 文件短于一个完整的 IHDR、签名不对、或尺寸超上限时返回 false
    static bool read_size(const std::string& path, int& w, int& h);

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

    bool empty() const
    {
        return !m_is_valid;
    }

    const unsigned char* data() const
    {
        return m_data.get();
    }

    unsigned char* mutableData()
    {
        return m_data.get();
    }

    bool resize(int w, int h);                 // 最近邻,像素风要的就是这个
    bool crop(int x, int y, int w, int h);     // 裁剪
    bool scale(float scale_x, float scale_y);  // 按比例缩放
    bool trim();                               // 按 alpha 裁掉四周空白,要求 4 通道

    std::vector<Image> crop_by_rects(const std::vector<Rect>& rects) const;

   private:
    struct StbiImageDeleter
    {
        void operator()(unsigned char* p) const noexcept
        {
            free(p);
        }
    };
    using StbiImagePtr = std::unique_ptr<unsigned char, StbiImageDeleter>;

    Image(int w, int h, int channels, StbiImagePtr&& data);

    int m_width = 0;
    int m_height = 0;
    int m_channels = 0;
    StbiImagePtr m_data = nullptr;
    bool m_is_valid = false;
};
