package android.os;

// Declaration of the framework class for javac only (see ../../../README.md).
public final class Message {
  public int what;
  public int arg1;
  public Messenger replyTo;

  public Message() {}

  public Bundle getData() {
    throw new RuntimeException("stub");
  }

  public void setData(Bundle data) {}
}
