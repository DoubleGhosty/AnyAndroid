package com.android.internal.inputmethod;

import android.os.RemoteException;
import com.android.internal.infra.AndroidFuture;

public interface IRemoteInputConnection extends android.os.IInterface {
  void getCursorCapsMode(InputConnectionCommandHeader header, int reqModes, AndroidFuture future) throws RemoteException;
  void setComposingText(InputConnectionCommandHeader header, CharSequence text, int newCursorPosition)
      throws RemoteException;
  void finishComposingText(InputConnectionCommandHeader header) throws RemoteException;
  void commitText(InputConnectionCommandHeader header, CharSequence text, int newCursorPosition) throws RemoteException;
  void setSelection(InputConnectionCommandHeader header, int start, int end) throws RemoteException;
  void beginBatchEdit(InputConnectionCommandHeader header) throws RemoteException;
  void endBatchEdit(InputConnectionCommandHeader header) throws RemoteException;
  void requestCursorUpdates(InputConnectionCommandHeader header, int cursorUpdateMode, int imeDisplayId,
      AndroidFuture future) throws RemoteException;
}
