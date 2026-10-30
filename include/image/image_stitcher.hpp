#pragma once

#include <vector>

#include "image.hpp"

class ImageStitcher
{
   public:
    ImageStitcher(int rows, int cols, int frame_width, int frame_height, int channels);
    ~ImageStitcher();

    ImageStitcher(const ImageStitcher&) = delete;
    ImageStitcher& operator=(const ImageStitcher&) = delete;
    ImageStitcher(ImageStitcher&&) = delete;
    ImageStitcher& operator=(ImageStitcher&&) = delete;

    int rows() const
    {
        return m_rows;
    }
    int cols() const
    {
        return m_cols;
    }
    int frameWidth() const
    {
        return m_frame_width;
    }
    int frameHeight() const
    {
        return m_frame_height;
    }
    int imageCount() const
    {
        return m_image_count;
    }
    float fillRatio() const
    {
        return m_fillRatio;
    }

    bool addImage(const Image& image);
    bool addImage(const std::string& path);
    bool setFillRatio(float ratio);
    bool setImageCount(int count);

    // 对齐锚点,归一化坐标 [0,1]。
    // (0.5,0.5) 内容中心(默认) / (0.5,1.0) 脚底中心 / (0.5,0.0) 头顶中心
    bool setPivot(float px, float py);

    // 拼接前是否自动裁掉四周空白。只裁边、不动像素,所以默认开。
    // 抠图是有损操作,不在这里做 —— 请在 addImage 之前自己调 removeBackground
    void setAutoTrim(bool on)
    {
        m_auto_trim = on;
    }
    bool autoTrim() const
    {
        return m_auto_trim;
    }

    bool stitch(const std::string& path);
    void clear()
    {
        m_images.clear();
    }  // 加错了图想重来

   private:
    int m_rows;
    int m_cols;
    int m_frame_width;
    int m_frame_height;
    int m_image_count;
    int m_channels;
    float m_fillRatio;
    float m_pivot_x = 0.5f;
    float m_pivot_y = 0.5f;
    bool m_auto_trim = true;
    std::vector<Image> m_images;
};