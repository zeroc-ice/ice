# Android does not provide java.io.ObjectInputFilter. The Ice runtime uses it only when the application sets
# InitializationData.objectInputFilter, which an Android application cannot do.
-dontwarn java.io.ObjectInputFilter
-dontwarn java.io.ObjectInputFilter$*
