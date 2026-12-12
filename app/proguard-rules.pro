# 原生部分与 OpenXR 反射调用全部保留
-keep class com.avplay.vr.** { *; }
-keepclasseswithmembernames class * { native <methods>; }
-dontwarn org.jetbrains.annotations.**
