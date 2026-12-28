package android.content;

public class ClipData {
  public ClipDescription getDescription() {
    throw new RuntimeException("stub");
  }

  public int getItemCount() {
    throw new RuntimeException("stub");
  }

  public Item getItemAt(int index) {
    throw new RuntimeException("stub");
  }

  public static class Item {
    public Intent getIntent() {
      throw new RuntimeException("stub");
    }

    public android.net.Uri getUri() {
      throw new RuntimeException("stub");
    }

    public CharSequence getText() {
      throw new RuntimeException("stub");
    }
  }
}
