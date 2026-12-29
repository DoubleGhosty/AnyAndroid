package com.android.internal.os;

// Declaration of the framework class for javac only (see runtime/android-host/README.md).
public interface IResultReceiver extends android.os.IInterface {
  void send(int resultCode, android.os.Bundle resultData) throws android.os.RemoteException;
}
