package android.app;

public class PropertyInvalidatedCache<Query, Result> {
  public static class NonceStore {
    public NonceStore(long ptr, boolean mutable) {}

    public int storeName(String str) {
      throw new RuntimeException("stub");
    }

    public int getHandleForName(String str) {
      throw new RuntimeException("stub");
    }

    public boolean setNonce(int handle, long value) {
      throw new RuntimeException("stub");
    }

    public long getNonce(int handle) {
      throw new RuntimeException("stub");
    }
  }
}
