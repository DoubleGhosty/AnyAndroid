package android.content.pm;

public class PackageInfo {
  public String packageName;
  public String versionName;
  public ApplicationInfo applicationInfo;
  public ActivityInfo[] activities;
  public ActivityInfo[] receivers;
  public ServiceInfo[] services;
  public ProviderInfo[] providers;
}
