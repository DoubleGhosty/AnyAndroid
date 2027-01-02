package android.print;

import android.os.Bundle;

public final class PrintJobInfo {
  public PrintJobInfo() {}

  public PrintJobId getId() {
    throw new RuntimeException("stub");
  }

  public void setId(PrintJobId id) {}

  public void setLabel(String label) {}

  public PrinterId getPrinterId() {
    throw new RuntimeException("stub");
  }

  public String getLabel() {
    throw new RuntimeException("stub");
  }

  public PrintAttributes getAttributes() {
    throw new RuntimeException("stub");
  }

  public PageRange[] getPages() {
    throw new RuntimeException("stub");
  }

  public int getCopies() {
    throw new RuntimeException("stub");
  }

  public int getState() {
    throw new RuntimeException("stub");
  }

  public void setState(int state) {}

  public int getAppId() {
    throw new RuntimeException("stub");
  }

  public void setAppId(int appId) {}

  public void setTag(String tag) {}

  public void setCreationTime(long creationTime) {}

  public void setCopies(int copyCount) {}

  public void setAttributes(PrintAttributes attributes) {}

  public void setAdvancedOptions(Bundle options) {}
}
