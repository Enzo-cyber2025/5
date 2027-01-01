package com.enzo.reversewave;

import java.util.Arrays;

/**
 * Delays an already inverted PCM stream so its phase can be calibrated on a
 * real headset. This class deliberately does not claim to measure the sound at
 * the ear: Android exposes no such reference signal to a single-microphone app.
 */
public final class DelayLine {
    public static final int MAX_DELAY_MS = 100;

    private final short[] buffer;
    private final int sampleRate;
    private int writeIndex;
    private int delayFrames;

    public DelayLine(int sampleRate) {
        if (sampleRate <= 0) {
            throw new IllegalArgumentException("sampleRate must be positive");
        }
        this.sampleRate = sampleRate;
        int maxFrames = (int) Math.ceil(sampleRate * (MAX_DELAY_MS / 1000.0));
        buffer = new short[maxFrames + 1];
    }

    public synchronized void setDelayMs(int delayMs) {
        int clamped = Math.max(0, Math.min(MAX_DELAY_MS, delayMs));
        delayFrames = (int) Math.round(sampleRate * (clamped / 1000.0));
    }

    public synchronized int getDelayMs() {
        return (int) Math.round(delayFrames * 1000.0 / sampleRate);
    }

    public synchronized void reset() {
        Arrays.fill(buffer, (short) 0);
        writeIndex = 0;
    }

    /**
     * Copies {@code count} samples through the delay line. A zero delay passes
     * the current sample; a positive delay reads the previous history first.
     */
    public synchronized void process(short[] input, short[] output, int count) {
        if (input == null || output == null) {
            throw new IllegalArgumentException("Audio buffers must not be null");
        }
        if (count < 0 || count > input.length || count > output.length) {
            throw new IllegalArgumentException("Invalid audio buffer length");
        }
        for (int i = 0; i < count; i++) {
            short current = input[i];
            short delayed = current;
            if (delayFrames > 0) {
                int readIndex = writeIndex - delayFrames;
                if (readIndex < 0) {
                    readIndex += buffer.length;
                }
                delayed = buffer[readIndex];
            }
            output[i] = delayed;
            buffer[writeIndex] = current;
            writeIndex++;
            if (writeIndex == buffer.length) {
                writeIndex = 0;
            }
        }
    }
}
