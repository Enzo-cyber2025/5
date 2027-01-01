package com.enzo.reversewave;

/**
 * Verifies the digital polarity inversion independently of the audio hardware.
 * A block represents approximately 0.5 ms of captured audio; at 48 kHz it
 * contains exactly 24 frames. This is not a wall-clock timing guarantee or an
 * acoustic noise-cancellation measurement.
 */
public final class DigitalWaveVerifier {
    private static final double INTERVAL_SECONDS = 0.0005;

    private long blocksChecked;
    private long samplesChecked;
    private long saturatedSamples;
    private String lastError = "";

    public static int framesForInterval(int sampleRate) {
        if (sampleRate <= 0) {
            throw new IllegalArgumentException("sampleRate must be positive");
        }
        return Math.max(1, (int) Math.round(sampleRate * INTERVAL_SECONDS));
    }

    /**
     * Checks both the mathematical inverse in a widened integer domain and the
     * actual PCM16 output produced by Vulkan or the CPU fallback.
     */
    public synchronized boolean verify(short[] input, short[] inverted, int count) {
        return verify(input, inverted, 0, count);
    }

    public synchronized boolean verify(short[] input, short[] inverted, int offset, int count) {
        if (input == null || inverted == null || offset < 0 || count < 0
                || offset > input.length || count > input.length - offset
                || offset > inverted.length || count > inverted.length - offset) {
            return fail("buffers inválidos");
        }
        if (count == 0) {
            return true;
        }
        int blockSaturated = 0;
        for (int i = 0; i < count; i++) {
            int index = offset + i;
            int original = input[index];
            int widenedInverse = -original;
            if (original + widenedInverse != 0) {
                return fail("inversão widened falhou no índice " + index);
            }
            int expectedPcm = original == Short.MIN_VALUE
                    ? Short.MAX_VALUE : -original;
            if (inverted[index] != (short) expectedPcm) {
                return fail("saída PCM divergente no índice " + index);
            }
            if (original == Short.MIN_VALUE) {
                blockSaturated++;
            }
        }
        blocksChecked++;
        samplesChecked += count;
        saturatedSamples += blockSaturated;
        return true;
    }

    public synchronized String getLastError() {
        return lastError;
    }

    public synchronized String getStatus() {
        if (lastError.length() > 0) {
            return "Verificação digital: FALHA · " + lastError
                    + " · microfone MUTED";
        }
        if (blocksChecked == 0) {
            return "Verificação digital: aguardando blocos · microfone MUTED";
        }
        return "Verificação digital: PASS · blocos de ~0,5 ms de áudio · "
                + blocksChecked + " blocos · "
                + samplesChecked + " amostras · " + saturatedSamples
                + " saturações PCM16 · microfone MUTED";
    }

    public synchronized void reset() {
        blocksChecked = 0;
        samplesChecked = 0;
        saturatedSamples = 0;
        lastError = "";
    }

    private boolean fail(String message) {
        lastError = message;
        return false;
    }
}
