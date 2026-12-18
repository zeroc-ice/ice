- Added the `objectInputFilter` field to `InitializationData`. It holds a `java.io.ObjectInputFilter` that the
  communicator applies, in addition to the JVM-wide filter, when it unmarshals a `sequence<byte>` with the
  `java:serializable` metadata; unmarshaling data that the filter rejects throws `MarshalException`. When the field
  is not set, only the JVM-wide filter applies, as before. This field is not available on Android, which does not
  provide `java.io.ObjectInputFilter`. Do not use the `java:serializable` metadata with peers you do not trust, or
  on Android.
