#include "dsp.h"

#include <cassert>
#include <cstdint>
#include <iostream>
#include <vector>

int main() {
    // Exhaustively check every possible PCM16 input against a signed 32-bit
    // reference, including the asymmetric -32768 endpoint.
    for (int value = -32768; value <= 32767; ++value) {
        const int16_t input = static_cast<int16_t>(value);
        const int32_t expected = value == -32768 ? 32767 : -value;
        assert(onda::invertSample(input) == expected);
    }

    const std::vector<int16_t> input = {0, 1, -1, 32767, -32768, 12345, -12345};
    const std::vector<int16_t> expected = {0, -1, 1, -32767, 32767, -12345, 12345};
    std::vector<int16_t> output(input.size(), 99);
    onda::invertCpu(input.data(), output.data(), input.size());
    assert(output == expected);
    // The CPU block operation must not modify its input.
    assert(input[4] == -32768);

    std::cout << "PCM16 inversion: 65,536 values and block test passed\n";
    return 0;
}
