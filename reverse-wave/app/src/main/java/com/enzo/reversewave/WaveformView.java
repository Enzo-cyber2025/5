package com.enzo.reversewave;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.Path;
import android.util.AttributeSet;
import android.view.View;

import java.util.Arrays;

/** Lightweight original/inverted PCM preview; no audio data leaves the device. */
public final class WaveformView extends View {
    private final Paint gridPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint originalPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint invertedPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Path originalPath = new Path();
    private final Path invertedPath = new Path();
    private short[] samples = new short[0];

    public WaveformView(Context context, AttributeSet attrs) {
        super(context, attrs);
        gridPaint.setColor(Color.rgb(228, 231, 236));
        gridPaint.setStrokeWidth(1f);
        originalPaint.setColor(Color.rgb(152, 162, 179));
        originalPaint.setStyle(Paint.Style.STROKE);
        originalPaint.setStrokeWidth(2f);
        invertedPaint.setColor(Color.rgb(0, 168, 150));
        invertedPaint.setStyle(Paint.Style.STROKE);
        invertedPaint.setStrokeWidth(2.5f);
    }

    public void setSamples(short[] newSamples, int count) {
        if (newSamples == null || count <= 0) {
            samples = new short[0];
        } else {
            samples = Arrays.copyOf(newSamples, Math.min(count, newSamples.length));
        }
        invalidate();
    }

    @Override
    protected void onDraw(Canvas canvas) {
        super.onDraw(canvas);
        float width = getWidth();
        float height = getHeight();
        if (width <= 0 || height <= 0) {
            return;
        }
        float middle = height / 2f;
        canvas.drawLine(0, middle, width, middle, gridPaint);
        canvas.drawLine(0, height * 0.2f, width, height * 0.2f, gridPaint);
        canvas.drawLine(0, height * 0.8f, width, height * 0.8f, gridPaint);
        if (samples.length < 2) {
            return;
        }

        originalPath.reset();
        invertedPath.reset();
        float amplitude = height * 0.40f / 32768f;
        for (int i = 0; i < samples.length; i++) {
            float x = i * width / (samples.length - 1);
            float value = samples[i] * amplitude;
            if (i == 0) {
                originalPath.moveTo(x, middle - value);
                invertedPath.moveTo(x, middle + value);
            } else {
                originalPath.lineTo(x, middle - value);
                invertedPath.lineTo(x, middle + value);
            }
        }
        canvas.drawPath(originalPath, originalPaint);
        canvas.drawPath(invertedPath, invertedPaint);
    }
}
