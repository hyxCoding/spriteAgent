#pragma once

#include "image.hpp"

class ImageStitcher {
public:
    ImageStitcher(int rows, int cols, int frame_width, int frame_height, int channels);
    ~ImageStitcher();

    ImageStitcher(const ImageStitcher&) = delete;
    ImageStitcher& operator=(const ImageStitcher&) = delete;
    ImageStitcher(ImageStitcher&&) = delete;
    ImageStitcher& operator=(ImageStitcher&&) = delete;

    int rows() const { return m_rows; }
    int cols() const { return m_cols; }
    int frameWidth() const { return m_frame_width; }
    int frameHeight() const { return m_frame_height; }
    int imageCount() const { return m_image_count; }
    float fillRatio() const { return m_fillRatio; }

    bool addImage(const Image& image);
    bool addImage(const std::string& path);
    bool setFillRatio(float ratio);
    bool setImageCount(int count);
    bool stitch(const std::string& path);
    
private:
    int m_rows;
    int m_cols;
    int m_frame_width;
    int m_frame_height;
    int m_image_count;
    int m_channels;
    float m_fillRatio;
    std::vector<Image> m_images;
};