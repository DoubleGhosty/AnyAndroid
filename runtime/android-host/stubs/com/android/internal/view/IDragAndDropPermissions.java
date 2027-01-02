package com.android.internal.view;

import android.os.Binder;
import android.os.IBinder;

// Declaration of the framework class for javac only (see runtime/android-host/README.md).
public interface IDragAndDropPermissions {
  abstract class Stub extends Binder implements IDragAndDropPermissions {
    public Stub() {}
  }

  void take(IBinder activityToken);

  void takeTransient();

  void release();
}
