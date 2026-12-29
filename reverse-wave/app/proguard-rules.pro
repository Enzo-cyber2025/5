# Native methods are called from Java; keep their names for JNI.
-keepclasseswithmembernames,includedescriptorclasses class com.enzo.reversewave.WaveProcessor {
    native <methods>;
}
