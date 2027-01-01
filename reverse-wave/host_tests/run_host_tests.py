#!/usr/bin/env python3
"""Host-side checks that do not require an Android SDK or a physical GPU."""

from pathlib import Path
import shutil
import struct
import subprocess
import tempfile
import xml.etree.ElementTree as ET

ROOT = Path(__file__).resolve().parents[1]
NATIVE = ROOT / "app/src/main/jni"


def main() -> None:
    with tempfile.TemporaryDirectory(prefix="onda-reversa-tests-") as directory:
        binary = Path(directory) / "dsp_test"
        subprocess.run(
            [
                "g++", "-std=c++17", "-Wall", "-Wextra", "-Werror",
                f"-I{NATIVE}", str(ROOT / "host_tests/dsp_test.cpp"),
                "-o", str(binary),
            ],
            check=True,
        )
        subprocess.run([str(binary)], check=True)

        javac = shutil.which("javac")
        java = shutil.which("java")
        if javac and java:
            classes = Path(directory) / "java-classes"
            classes.mkdir()
            subprocess.run(
                [
                    javac,
                    "-d",
                    str(classes),
                    str(NATIVE.parent / "java/com/enzo/reversewave/Dsp.java"),
                    str(NATIVE.parent / "java/com/enzo/reversewave/DelayLine.java"),
                    str(NATIVE.parent / "java/com/enzo/reversewave/DigitalWaveVerifier.java"),
                    str(ROOT / "host_tests/JavaDspTest.java"),
                ],
                check=True,
            )
            subprocess.run([java, "-cp", str(classes), "JavaDspTest"], check=True)
        else:
            print("Java gain, delay and digital verification tests: SKIPPED (JDK not installed)")

    shader = (ROOT / "app/src/main/assets/invert.comp.spv").read_bytes()
    assert len(shader) >= 20 and len(shader) % 4 == 0
    words = struct.unpack(f"<{len(shader) // 4}I", shader)
    assert words[0] == 0x07230203, "invalid SPIR-V magic"
    assert words[1] <= 0x00010000, "shader must target SPIR-V 1.0"
    print(f"SPIR-V asset: valid header, {len(shader)} bytes")

    for xml_file in (ROOT / "app/src/main").rglob("*.xml"):
        ET.parse(xml_file)
    print("Android XML: all files parsed")

    native = (NATIVE / "wave_processor.cpp").read_text()
    assert 'dlopen("libvulkan.so"' in native
    assert "vkCmdDispatch" in native
    assert "onda::invertCpu" in native
    print("Native fallback and compute dispatch: present")


if __name__ == "__main__":
    main()
