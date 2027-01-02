package com.android.internal.inputmethod;

import android.os.RemoteException;

public interface IInputMethodClient extends android.os.IInterface {
  void onStartInputResult(InputBindResult res, int startInputSeq) throws RemoteException;
  void onUnbindMethod(int sequence, int unbindReason) throws RemoteException;
  void setActive(boolean active, boolean fullscreen) throws RemoteException;
}
