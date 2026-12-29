# Pertahankan NativeBridge — dipanggil dari native code
-keep class com.ck2droid.native.NativeBridge { *; }
-keepclasseswithmembernames class * {
    native <methods>;
}

# Gson
-keepattributes Signature
-keepattributes *Annotation*
-keep class com.ck2droid.model.** { *; }
-keep class com.ck2droid.store.** { *; }

-dontwarn java.lang.invoke.**
