package android.content;

public class ClipData {
  public ClipData(CharSequence label, String[] mimeTypes, Item item) {
    throw new RuntimeException("stub");
  }

  public void addItem(Item item) {
    throw new RuntimeException("stub");
  }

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
    public Item(CharSequence text) {
      throw new RuntimeException("stub");
    }

    public Item(android.net.Uri uri) {
      throw new RuntimeException("stub");
    }

    public Item(CharSequence text, String htmlText) {
      throw new RuntimeException("stub");
    }

    public String getHtmlText() {
      throw new RuntimeException("stub");
    }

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
