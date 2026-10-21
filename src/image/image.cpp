#include "image/image.hpp"
#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>
#include <onnxruntime_cxx_api.h>
#include <algorithm>

Image::Image() : m_width(0), m_height(0), m_channels(0), m_data(nullptr) {}

bool Image::save(int w, int h, int channels, unsigned char* data, const std::string& path) {
    if (w <= 0 || h <= 0 || channels <= 0) {
        return false;
    }
    return stbi_write_png(path.c_str(), w, h, channels, data, w * channels);
}

Image::Image(const std::string& path) {
    if(!load(path)) {
        m_width = 0;
        m_height = 0;
        m_channels = 0;
        m_data = nullptr;
    }
}

Image::~Image() {
}

Image::Image(const Image& other) {
    m_width = other.m_width;
    m_height = other.m_height;
    m_channels = other.m_channels;
    m_data.reset((unsigned char*)malloc(sizeof(unsigned char) * m_width * m_height * m_channels));
    memcpy(m_data.get(),other.m_data.get(), m_width * m_height * m_channels);
}

Image::Image(Image&& other) {
    m_width = other.m_width;
    m_height = other.m_height;
    m_channels = other.m_channels;
    m_data = std::move(other.m_data);
    other.m_width = 0;
    other.m_height = 0;
    other.m_channels = 0;
    other.m_data = nullptr;
}

Image& Image::operator=(const Image& other) {
    if (this != &other) {
        m_width = other.m_width;
        m_height = other.m_height;
        m_channels = other.m_channels;
        m_data.reset((unsigned char*)malloc(sizeof(unsigned char) * m_width * m_height * m_channels));
        memcpy(m_data.get(), other.m_data.get(), m_width * m_height * m_channels);
    }
    return *this;
}

Image& Image::operator=(Image&& other) {
    if (this != &other) {
        m_width = other.m_width;
        m_height = other.m_height;
        m_channels = other.m_channels;
        m_data = std::move(other.m_data);
        other.m_width = 0;
        other.m_height = 0;
        other.m_channels = 0;
        other.m_data = nullptr;
    }
    return *this;
}

bool Image::load(const std::string& path) {
    int w, h, c;
    unsigned char* data = stbi_load(path.c_str(), &w, &h, &c, 0);
    if (!data) {
        return false;
    }
    m_width = w;
    m_height = h;
    m_channels = c;
    m_data.reset(data);
    return true;
}

bool Image::save(const std::string& path) {
    return stbi_write_png(path.c_str(), m_width, m_height, m_channels, m_data.get(), m_width * m_channels);
}

bool Image::resize(int w, int h) {
    if(w <= 0 || h <= 0) {
        return false;
    }

    unsigned char* copy_data = m_data.release();
    m_data.reset((unsigned char*)malloc(sizeof(unsigned char) * w * h * m_channels));
    for (int i = 0; i < w * h; ++i) {
        int x = i % w;
        int y = i / h;
        int nx = x * m_width / w;
        int ny = y * m_height / h;
        for (int c = 0; c < m_channels; ++c) {
            m_data.get()[i * m_channels + c] = copy_data[ny * m_width * m_channels + nx * m_channels + c];
        }
    }
    m_width = w;
    m_height = h;
    free(copy_data);
    return true;
}

bool Image::crop(int x, int y, int w, int h) {
    if(x < 0 || y < 0 || w < 0 || h < 0 || x + w > m_width || y + h > m_height) {
        return false;
    }
    unsigned char* copy_data = (unsigned char*)malloc(sizeof(unsigned char) * w * h * m_channels);
    for (int i = 0; i < w * h; ++i) {
        int cx = i % w;
        int cy = i / w;
        for (int c = 0; c < m_channels; ++c) {
            copy_data[i * m_channels + c] = m_data.get()[(y + cy) * m_width * m_channels + (x + cx) * m_channels + c];
        }
    }
    m_width = w;
    m_height = h;
    m_data.reset(copy_data);
    return true;
}

bool Image::scale(float scale_x, float scale_y) {
    if(scale_x <= 0 || scale_y <= 0) {
        return false;
    }
    int w = (int)(m_width * scale_x);
    int h = (int)(m_height * scale_y);
    return resize(w, h);
}

bool Image::removeBackground() {
    if(m_channels < 4) {
        return false;
    }
    rembg();
    return true;
}

bool Image::trim() {
    int x1 = m_width;
    int y1 = m_height;
    int x2 = -1;
    int y2 = -1;
    for (int i = 0; i < m_height; ++i) {
        for (int j = 0; j < m_width; ++j) {
            if(m_data.get()[i * m_width * m_channels + j * m_channels + 3] != 0) {
                x1 = std::min(x1, j);
                y1 = std::min(y1, i);
                x2 = std::max(x2, j);
                y2 = std::max(y2, i);
            }
        }
    }
    if(x1 > x2 || y1 > y2) {
        return false;
    }
    this->crop(x1, y1, x2 - x1 + 1, y2 - y1 + 1);
    return true;
}

bool Image::setPixels(const std::vector<Pixel>& pixels) {
    for(auto& pixel : pixels) {
        if(pixel.x < 0 || pixel.y < 0 || pixel.x >= m_width || pixel.y >= m_height) {
            return false;
        }
    }
    for(auto& pixel : pixels) {
        int index = pixel.y * m_width * m_channels + pixel.x * m_channels;
        m_data.get()[index + 0] = pixel.r;
        m_data.get()[index + 1] = pixel.g;
        m_data.get()[index + 2] = pixel.b;
        m_data.get()[index + 3] = pixel.a;
    }
    return true;
}

Image Image::resize_new(int w, int h) {
    if(w <= 0 || h <= 0) {
        return Image();
    }
    Image resized = *this;
    resized.resize(w, h);
    return resized;
}

Image Image::crop_new(int x, int y, int w, int h) {
    if(x < 0 || y < 0 || w < 0 || h < 0 || x + w > m_width || y + h > m_height) {
        return Image();
    }
    Image cropped = *this;
    cropped.crop(x, y, w, h);
    return cropped;
}

Image Image::scale_new(float scale_x,float scale_y) {
    if(scale_x <= 0 || scale_y <= 0) {
        return Image();
    }
    Image scaled = *this;
    scaled.scale(scale_x, scale_y);
    return scaled;
}

Image Image::removeBackground_new() {
    if(m_channels < 4) {
        return Image();
    }
    Image removed = *this;
    removed.removeBackground();
    return removed;
}

Image Image::trim_new() {
    Image trimmed = *this;
    if(trimmed.trim()) {
        return trimmed;
    }
    return Image();
}

Image Image::setPixels_new(const std::vector<Pixel>& pixels) {
    Image modified = *this;
    if(modified.setPixels(pixels)) {
        return modified;
    }
    return Image();
}

std::vector<float> Image::preprocess() {
    // 1. resize 到 320x320
    Image resized = this->resize_new(NET_INPUT_W, NET_INPUT_H);
    
    // 2. 归一化 + NCHW
    const float mean[3] = {0.485f, 0.456f, 0.406f};
    const float std_[3] = {0.229f, 0.224f, 0.225f};
    
    std::vector<float> res(3 * NET_INPUT_H * NET_INPUT_W);
    auto data = resized.m_data.get();
    for (int c = 0; c < 3; ++c) {
        for (int i = 0; i < NET_INPUT_H * NET_INPUT_W; ++i) {
            float v = data[i * m_channels + c] / 255.0f;
            v = (v - mean[c]) / std_[c];
            res[c * NET_INPUT_H * NET_INPUT_W + i] = v;
        }
    }
    return res;
}

void Image::rembg() {
    static Ort::Env env(ORT_LOGGING_LEVEL_WARNING, "rembg");
    static Ort::SessionOptions opts;
    static bool flag = true;
    if(flag) {
        opts.SetIntraOpNumThreads(4);
        opts.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_ALL);
        flag = false;
    }
#ifdef _WIN32
    static Ort::Session session(env, L"D:/models/u2netp.onnx", opts);
#else
    static Ort::Session session(env, "models/u2netp.onnx", opts);
#endif
    static Ort::AllocatorWithDefaultOptions allocator;
    static auto inputName = session.GetInputNameAllocated(0, allocator);
    static auto outputName = session.GetOutputNameAllocated(0, allocator);

    auto resized = preprocess();
    // ===== Tensor =====
    std::vector<int64_t> shape = {1, 3, NET_INPUT_H, NET_INPUT_W};
    auto memInfo = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
    Ort::Value inputTensor = Ort::Value::CreateTensor<float>(
        memInfo, resized.data(), 3 * NET_INPUT_W * NET_INPUT_H,
        shape.data(), shape.size());

    // ===== 推理 =====
    const char* inNames[] = {inputName.get()};
    const char* outNames[] = {outputName.get()};
    auto outputs = session.Run(Ort::RunOptions{nullptr},
        inNames, &inputTensor, 1, outNames, 1);   
    // ===== 取 mask =====
    float* maskData = outputs[0].GetTensorMutableData<float>();
    
    // 归一化到 0-255
    float minV = maskData[0], maxV = maskData[0];
    for (int i = 0; i < NET_INPUT_H * NET_INPUT_W; ++i) {
        minV = std::min(minV, maskData[i]);
        maxV = std::max(maxV, maskData[i]);
    }
    std::vector<unsigned char> mask8(NET_INPUT_H * NET_INPUT_W);
    for (int i = 0; i < NET_INPUT_H * NET_INPUT_W; ++i) {
        float v = (maskData[i] - minV) / (maxV - minV + 1e-8f);
        mask8[i] = (unsigned char)(v * 255.0f + 0.5f);
    }
    
    // ===== 生成 RGBA =====
    for (int i = 0; i < m_width * m_height; ++i) {
        int x = i % m_width;
        int y = i / m_width;
        int nx = x * NET_INPUT_W / m_width;
        int ny = y * NET_INPUT_H / m_height;
        m_data.get()[i * m_channels + 3] = mask8[ny * NET_INPUT_W + nx];  
    }
    return;
}
