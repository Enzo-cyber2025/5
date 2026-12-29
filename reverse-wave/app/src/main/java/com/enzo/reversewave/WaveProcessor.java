package com.enzo.reversewave;

import android.content.Context;
import android.util.Log;

import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.io.InputStream;

/**
 * Owns the native DSP context. Vulkan is attempted once; any initialization or
 * runtime failure permanently falls back to the exact CPU implementation.
 */
public final class WaveProcessor implements AutoCloseable {
    private static final String TAG = "OndaReversa";

    private long nativeHandle;
    private String backend = "CPU";
    private String detail = "Processamento na CPU";

    public WaveProcessor(Context context, int maxFrames) {
        if (maxFrames <= 0) {
            throw new IllegalArgumentException("maxFrames must be positive");
        }
        byte[] shader = readShader(context);
        try {
            System.loadLibrary("wave_processor");
            nativeHandle = nativeCreate(maxFrames, shader);
            if (nativeHandle != 0) {
                backend = nativeBackend(nativeHandle);
                detail = nativeDetail(nativeHandle);
            }
        } catch (Throwable error) {
            // A missing native library or an incompatible device must not prevent
            // the app from working. Dsp.invertCpu is the final fallback.
            Log.w(TAG, "Native DSP unavailable; using CPU", error);
            nativeHandle = 0;
            backend = "CPU";
            detail = "CPU (biblioteca nativa indisponível)";
        }
    }

    public String getBackend() {
        return backend;
    }

    public String getDetail() {
        return detail;
    }

    /** Converts one mono PCM16 block. The output may be the same size as input. */
    public void process(short[] input, short[] output, int count) {
        if (nativeHandle != 0) {
            int usedGpu = nativeProcess(nativeHandle, input, output, count);
            String currentBackend = usedGpu == 1 ? "Vulkan GPU" : "CPU";
            if (!currentBackend.equals(backend)) {
                backend = currentBackend;
                detail = nativeDetail(nativeHandle);
            }
            return;
        }
        Dsp.invertCpu(input, output, count);
    }

    @Override
    public void close() {
        if (nativeHandle != 0) {
            nativeDestroy(nativeHandle);
            nativeHandle = 0;
        }
        backend = "CPU";
    }

    private static byte[] readShader(Context context) {
        try (InputStream stream = context.getAssets().open("invert.comp.spv");
             ByteArrayOutputStream output = new ByteArrayOutputStream()) {
            byte[] buffer = new byte[4096];
            int read;
            while ((read = stream.read(buffer)) != -1) {
                output.write(buffer, 0, read);
            }
            return output.toByteArray();
        } catch (IOException error) {
            Log.w(TAG, "Vulkan shader asset unavailable; using CPU", error);
            return new byte[0];
        }
    }

    private native long nativeCreate(int maxFrames, byte[] shaderSpirv);
    private native void nativeDestroy(long handle);
    private native int nativeProcess(long handle, short[] input, short[] output, int count);
    private native String nativeBackend(long handle);
    private native String nativeDetail(long handle);
}
