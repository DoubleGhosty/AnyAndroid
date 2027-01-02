package android.content.pm;

import android.content.IntentFilter;

public class ResolveInfo {
  public ActivityInfo activityInfo;
  public ServiceInfo serviceInfo;
  public ProviderInfo providerInfo;
  public IntentFilter filter;
  public int match;
  public int priority;
  public int preferredOrder;
  public boolean isDefault;
  public boolean handleAllWebDataURI;
  public int labelRes;
  public CharSequence nonLocalizedLabel;
  public int icon;
  public int iconResourceId;
  public boolean system;
  public android.os.UserHandle userHandle;

  public ResolveInfo() {}

  public ResolveInfo(boolean autoResolutionAllowed) {}
}
