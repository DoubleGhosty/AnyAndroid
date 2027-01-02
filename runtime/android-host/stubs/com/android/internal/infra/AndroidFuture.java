package com.android.internal.infra;

import java.util.concurrent.CompletableFuture;

public class AndroidFuture<T> extends CompletableFuture<T> {
  public AndroidFuture() {}

  @Override
  public boolean complete(T value) {
    throw new RuntimeException("stub");
  }

  @Override
  public boolean completeExceptionally(Throwable ex) {
    throw new RuntimeException("stub");
  }
}
