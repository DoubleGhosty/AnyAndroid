package android.hardware.common.fmq;

// Declaration of the framework class for javac only (see runtime/android-host/README.md).
public class MQDescriptor {
  public int flags;
  public GrantorDescriptor[] grantors;
  public android.hardware.common.NativeHandle handle;
  public int quantum;
}
