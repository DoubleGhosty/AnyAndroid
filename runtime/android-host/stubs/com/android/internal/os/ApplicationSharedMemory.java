package com.android.internal.os;

public class ApplicationSharedMemory {
  public static ApplicationSharedMemory create() {
    return null;
  }

  public static void setInstance(ApplicationSharedMemory instance) {}

  public void writeSystemFeaturesCache(int[] versions) {}

  public long getSystemNonceBlock() {
    throw new RuntimeException("stub");
  }
}
