package com.android.internal.infra;

public class AndroidFuture<T> {
  public boolean complete(T value) {
    throw new RuntimeException("stub");
  }

  public boolean completeExceptionally(Throwable ex) {
    throw new RuntimeException("stub");
  }
}
