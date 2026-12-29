#ifndef ONDA_REVERSA_DSP_H
#define ONDA_REVERSA_DSP_H

#include <cstddef>
#include <cstdint>

namespace onda {

inline int16_t invertSample(int16_t value) {
    // PCM16's most negative value has no positive counterpart.
    return value == INT16_MIN ? INT16_MAX : static_cast<int16_t>(-value);
}

inline void invertCpu(const int16_t* input, int16_t* output, size_t count) {
    for (size_t i = 0; i < count; ++i) {
        output[i] = invertSample(input[i]);
    }
}

} // namespace onda

#endif
