#include "Fft.h"

#include <cmath>
#include <utility>

namespace overgrow
{

void Fft::Init (int order)
{
    size_ = 1 << order;
    bitReverse_.resize (static_cast<size_t> (size_));
    cos_.resize (static_cast<size_t> (size_ / 2));
    sin_.resize (static_cast<size_t> (size_ / 2));

    for (int i = 0; i < size_; ++i)
    {
        uint32_t r = 0;
        for (int b = 0; b < order; ++b)
            r |= ((static_cast<uint32_t> (i) >> b) & 1u) << (order - 1 - b);
        bitReverse_[static_cast<size_t> (i)] = r;
    }

    for (int k = 0; k < size_ / 2; ++k)
    {
        const double angle = 2.0 * 3.14159265358979323846 * k / size_;
        cos_[static_cast<size_t> (k)] = static_cast<float> (std::cos (angle));
        sin_[static_cast<size_t> (k)] = static_cast<float> (std::sin (angle));
    }
}

void Fft::Inverse (float* re, float* im) const noexcept
{
    Transform (re, im, true);
    const float scale = 1.0f / static_cast<float> (size_);
    for (int i = 0; i < size_; ++i)
    {
        re[i] *= scale;
        im[i] *= scale;
    }
}

void Fft::Transform (float* re, float* im, bool inverse) const noexcept
{
    const int n = size_;

    for (int i = 0; i < n; ++i)
    {
        const auto j = static_cast<int> (bitReverse_[static_cast<size_t> (i)]);
        if (j > i)
        {
            std::swap (re[i], re[j]);
            std::swap (im[i], im[j]);
        }
    }

    const float sign = inverse ? 1.0f : -1.0f;

    for (int span = 2; span <= n; span <<= 1)
    {
        const int half = span >> 1;
        const int stride = n / span;

        for (int start = 0; start < n; start += span)
        {
            for (int j = 0; j < half; ++j)
            {
                const float wr = cos_[static_cast<size_t> (j * stride)];
                const float wi = sign * sin_[static_cast<size_t> (j * stride)];

                const int a = start + j;
                const int b = a + half;
                const float tr = re[b] * wr - im[b] * wi;
                const float ti = re[b] * wi + im[b] * wr;

                re[b] = re[a] - tr;
                im[b] = im[a] - ti;
                re[a] += tr;
                im[a] += ti;
            }
        }
    }
}

} // namespace overgrow
