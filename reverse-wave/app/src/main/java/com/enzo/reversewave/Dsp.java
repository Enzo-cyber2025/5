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
        validateBuffers(input, output, count);
        for (int i = 0; i < count; i++) {
            output[i] = invertSample(input[i]);
        }
    }

    /**
     * Applies a safety gain without ever amplifying the signal. This is used
     * after the Vulkan/CPU inverter to reduce acoustic feedback and clipping.
     */
    public static void scaleAndLimitCpu(short[] input, short[] output, int count, float gain) {
        validateBuffers(input, output, count);
        if (Float.isNaN(gain) || gain <= 0) {
            gain = 0;
        } else if (gain > 1) {
            gain = 1;
        }
        for (int i = 0; i < count; i++) {
            int scaled = Math.round(input[i] * gain);
            output[i] = (short) Math.max(Short.MIN_VALUE, Math.min(Short.MAX_VALUE, scaled));
        }
    }

    private static void validateBuffers(short[] input, short[] output, int count) {
        if (input == null || output == null) {
            throw new IllegalArgumentException("Audio buffers must not be null");
        }
        if (count < 0 || count > input.length || count > output.length) {
            throw new IllegalArgumentException("Invalid audio buffer length");
        }
    }
}
