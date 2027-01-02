package android.os;

// Declaration of the framework class for javac only (see runtime/android-host/README.md).
public class ParcelFileDescriptor {
  public static ParcelFileDescriptor open(java.io.File file, int mode) throws java.io.FileNotFoundException {
    throw new RuntimeException("stub");
  }

  public static ParcelFileDescriptor adoptFd(int fd) {
    throw new RuntimeException("stub");
  }

  public void close() throws java.io.IOException {}

  public static class AutoCloseOutputStream extends java.io.FileOutputStream {
    public AutoCloseOutputStream(ParcelFileDescriptor pfd) {
      super(new java.io.FileDescriptor());
    }
  }

  public static class AutoCloseInputStream extends java.io.InputStream {
    public AutoCloseInputStream(ParcelFileDescriptor pfd) {}

    @Override
    public int read() {
      throw new RuntimeException("stub");
    }
  }

  public java.io.FileDescriptor getFileDescriptor() {
    throw new RuntimeException("stub");
  }
}
