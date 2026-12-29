package com.enzo.reversewave;

/** Pure CPU fallback and the reference implementation of the audio transformation. */
public final class Dsp {
    private Dsp() {
    }

    /**
     * Inverts polarity without changing the position of a sample in time.
     * PCM16 has one more negative value than positive value; saturate that
     * single case instead of overflowing back to a negative sample.
     */
    public static short invertSample(short sample) {
        return sample == Short.MIN_VALUE ? Short.MAX_VALUE : (short) -sample;
    }

    public static void invertCpu(short[] input, short[] output, int count) {
        if (input == null || output == null) {
            throw new IllegalArgumentException("Audio buffers must not be null");
        }
        if (count < 0 || count > input.length || count > output.length) {
            throw new IllegalArgumentException("Invalid audio buffer length");
        }
        for (int i = 0; i < count; i++) {
            output[i] = invertSample(input[i]);
        }
    }
}
