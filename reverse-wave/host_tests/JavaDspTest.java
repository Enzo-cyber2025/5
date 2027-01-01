import com.enzo.reversewave.DelayLine;
import com.enzo.reversewave.Dsp;

import java.util.Arrays;

/** Host-side tests for the pure Java calibration stages. */
public final class JavaDspTest {
    public static void main(String[] args) {
        short[] input = {1000, -1000, 32767, -32768};
        short[] output = new short[input.length];

        Dsp.scaleAndLimitCpu(input, output, input.length, 0.5f);
        assertArrayEquals(new short[]{500, -500, 16384, -16384}, output,
                "half gain");

        Dsp.scaleAndLimitCpu(input, output, input.length, 4.0f);
        assertArrayEquals(input, output, "gain is capped at one");

        Dsp.scaleAndLimitCpu(input, output, input.length, Float.NaN);
        assertArrayEquals(new short[input.length], output, "NaN gain is muted");

        DelayLine noDelay = new DelayLine(48000);
        noDelay.setDelayMs(0);
        noDelay.process(input, output, input.length);
        assertArrayEquals(input, output, "zero delay");

        DelayLine delayed = new DelayLine(1000);
        delayed.setDelayMs(2);
        delayed.process(input, output, input.length);
        assertArrayEquals(new short[]{0, 0, 1000, -1000}, output,
                "two millisecond delay");

        delayed.setDelayMs(1);
        delayed.process(new short[]{500, -500}, output, 2);
        assertArrayEquals(new short[]{-32768, 500}, Arrays.copyOf(output, 2),
                "delay across blocks");

        delayed.reset();
        delayed.process(new short[]{700}, output, 1);
        assertArrayEquals(new short[]{0}, Arrays.copyOf(output, 1),
                "reset clears history");

        System.out.println("Java gain and delay tests: PASS");
    }

    private static void assertArrayEquals(short[] expected, short[] actual, String label) {
        if (!Arrays.equals(expected, actual)) {
            throw new AssertionError(label + ": expected " + Arrays.toString(expected)
                    + " but got " + Arrays.toString(actual));
        }
    }
}
