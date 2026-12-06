#pragma once

#include <cstdint>
#include <vector>

namespace overgrow
{

/**
    Small in-place radix-2 complex FFT. Tables are built in Init() (which
    allocates); Forward()/Inverse() never allocate.
*/
class Fft
{
public:
    void Init (int order);
    int Size() const noexcept { return size_; }

    /** In place. X[k] = sum x[n] e^{-2 pi i k n / N}. */
    void Forward (float* re, float* im) const noexcept { Transform (re, im, false); }

    /** In place, scaled by 1/N so Inverse(Forward(x)) == x. */
    void Inverse (float* re, float* im) const noexcept;

private:
    void Transform (float* re, float* im, bool inverse) const noexcept;

    int size_ = 0;
    std::vector<uint32_t> bitReverse_;
    std::vector<float> cos_;
    std::vector<float> sin_;
};

} // namespace overgrow
