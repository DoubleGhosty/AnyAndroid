package com.android.internal.appwidget;

public interface IAppWidgetService {
  abstract class Stub extends android.os.Binder implements IAppWidgetService {
    public Stub() {}
  }

  void notifyProviderInheritance(android.content.ComponentName[] componentNames);
}
