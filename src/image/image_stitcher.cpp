#include "image/image_stitcher.hpp"
#include <algorithm>

ImageStitcher::ImageStitcher(int rows, int cols, int frame_width, int frame_height,int m_channels)
    : m_rows(rows)
    , m_cols(cols)
    , m_frame_width(frame_width)
    , m_frame_height(frame_height)
    , m_image_count(rows * cols)
    , m_channels(m_channels)
    , m_fillRatio(0.8f)
    , m_images() {
    m_images.reserve(m_image_count);
}

ImageStitcher::~ImageStitcher() {}

bool ImageStitcher::addImage(const Image& image) {
    if (image.empty() || m_images.size() >= m_image_count || image.channels() != m_channels){
        return false;
    }
    m_images.push_back(image);
    return true;
}

bool ImageStitcher::addImage(const std::string& path) {
    if (m_images.size() >= m_image_count) {
        return false;
    }
    Image image;
    if (image.load(path)) {
        if(image.channels() == m_channels) {
            m_images.push_back(image);
            return true;
        }
    }
    return false;
}

bool ImageStitcher::setFillRatio(float ratio) {
    if (ratio < 0.0f || ratio > 1.0f) {
        return false;
    }
    m_fillRatio = ratio;
    return true;
}

bool ImageStitcher::setImageCount(int count) {
    if (count <= 0 || count > m_image_count) {
        return false;
    }
    m_image_count = count;
    return true;
}

bool ImageStitcher::stitch(const std::string& path) {
    if (m_images.empty()) {
        return false;
    }

    int w = m_frame_width * m_fillRatio;
    int h = m_frame_height * m_fillRatio;
    int offset_x = (m_frame_width - w) / 2;
    int offset_y = (m_frame_height - h) / 2;
    int merged_w = m_cols * m_frame_width;
    int merged_h = m_rows * m_frame_height;
    std::vector<unsigned char> merged_data(merged_w * merged_h * m_channels, 0);
    for(auto& image : m_images) {
        image.removeBackground();
        if(!image.trim()) {
            continue;
        }
        image.resize(w, h);
    }

    int size = m_images.size();
    for(int i = 0; i < size; ++i) {
        auto data = m_images[i].m_data.get();
        int x = i % m_cols;
        int y = i / m_cols;
        int begin_x = x * m_frame_width + offset_x;
        int begin_y = y * m_frame_height + offset_y;
        for(int j = 0; j < w; ++j) {
            for(int k = 0; k < h; ++k) {
                int index1 = (begin_y + k) * merged_w * m_channels + (begin_x + j) * m_channels;
                int index2 = k * w * m_channels + j * m_channels;
                for(int l = 0; l < m_channels; ++l) {
                    merged_data[index1 + l] = data[index2 + l];
                }
            }
        }
    }
    return Image::save(merged_w, merged_h, m_channels, merged_data.data(), path);
}