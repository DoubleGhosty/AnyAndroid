package android.printservice;

public final class PrintJob {
  public android.print.PrintJobId getId() {
    throw new RuntimeException("stub");
  }

  public android.print.PrintJobInfo getInfo() {
    throw new RuntimeException("stub");
  }

  public PrintDocument getDocument() {
    throw new RuntimeException("stub");
  }

  public boolean start() {
    throw new RuntimeException("stub");
  }

  public boolean complete() {
    throw new RuntimeException("stub");
  }

  public boolean fail(String error) {
    throw new RuntimeException("stub");
  }

  public boolean cancel() {
    throw new RuntimeException("stub");
  }

  public void setProgress(float progress) {}
}
