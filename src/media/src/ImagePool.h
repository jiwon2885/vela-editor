// Internal (vela_media only): recycles the pixel buffers of frame-sized images.
//
// Images handed out keep a weak link to their pool; when the last reference goes away
// (on any thread) the buffer returns to the pool, which keeps at most `maxFree` buffers
// (bounded memory) and frees the rest. A recycled buffer holds stale pixels: the caller
// must overwrite every byte. This removes a large allocation, its zero fill and the page
// faults of fresh memory from every decoded and rendered frame.
#pragma once

#include "vela/media/Media.h"

#include <memory>
#include <mutex>
#include <vector>

namespace vela::detail {

class ImagePool : public std::enable_shared_from_this<ImagePool> {
public:
    static std::shared_ptr<ImagePool> create(size_t maxFree) {
        return std::shared_ptr<ImagePool>(new ImagePool(maxFree));
    }
    // A w x h image (pixels unspecified when recycled; zero when newly allocated).
    std::shared_ptr<Image> acquire(int w, int h) {
        const size_t bytes = size_t(w) * size_t(h) * 4;
        std::vector<uint8_t> buf;
        {
            std::lock_guard l(m_);
            for (auto it = free_.begin(); it != free_.end(); ++it)
                if (it->size() == bytes) {
                    buf = std::move(*it);
                    free_.erase(it);
                    break;
                }
        }
        auto* img = new Image;
        img->width = w;
        img->height = h;
        if (buf.size() == bytes) img->pixels = std::move(buf);
        else img->pixels.assign(bytes, 0);
        std::weak_ptr<ImagePool> pool = weak_from_this();
        return std::shared_ptr<Image>(img, [pool](Image* p) {
            if (auto self = pool.lock()) self->release(std::move(p->pixels));
            delete p;
        });
    }

private:
    explicit ImagePool(size_t maxFree) : max_(maxFree) {}
    void release(std::vector<uint8_t>&& pixels) {
        std::lock_guard l(m_);
        if (max_ == 0) return;
        if (free_.size() >= max_) free_.erase(free_.begin());  // keep the most recent (current size)
        free_.push_back(std::move(pixels));
    }

    std::mutex m_;
    std::vector<std::vector<uint8_t>> free_;
    size_t max_;
};

}  // namespace vela::detail
