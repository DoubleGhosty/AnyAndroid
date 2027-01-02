package android.content;

import android.net.Uri;
import java.util.Set;

public class Intent {
  public Intent(String action) {}

  public Intent(Intent o) {}

  public Intent() {}

  public int fillIn(Intent other, int flags) {
    throw new RuntimeException("stub");
  }

  public Intent putExtra(String name, int value) {
    return this;
  }

  public Intent putExtra(String name, String value) {
    throw new RuntimeException("stub");
  }

  public Intent putExtra(String name, boolean value) {
    throw new RuntimeException("stub");
  }

  public Intent putStringArrayListExtra(String name, java.util.ArrayList<String> value) {
    throw new RuntimeException("stub");
  }

  public java.util.ArrayList<String> getStringArrayListExtra(String name) {
    throw new RuntimeException("stub");
  }

  public Intent setDataAndType(Uri data, String type) {
    throw new RuntimeException("stub");
  }

  public Intent putExtras(android.os.Bundle extras) {
    throw new RuntimeException("stub");
  }

  public Intent addFlags(int flags) {
    throw new RuntimeException("stub");
  }

  public Intent setFlags(int flags) {
    throw new RuntimeException("stub");
  }

  public int getFlags() {
    throw new RuntimeException("stub");
  }

  public boolean filterEquals(Intent other) {
    throw new RuntimeException("stub");
  }

  public int filterHashCode() {
    throw new RuntimeException("stub");
  }

  public boolean hasFileDescriptors() {
    throw new RuntimeException("stub");
  }

  public final void removeExtendedFlags(int flags) {}

  public Intent replaceExtras(Intent src) {
    return this;
  }

  public final void setDefusable(boolean defusable) {}

  public String getAction() {
    return null;
  }

  public static boolean isAccessUriMode(int modeFlags) {
    throw new RuntimeException("stub");
  }

  public int getContentUserHint() {
    throw new RuntimeException("stub");
  }

  public ClipData getClipData() {
    throw new RuntimeException("stub");
  }

  public Intent setData(Uri data) {
    throw new RuntimeException("stub");
  }

  public Uri getData() {
    return null;
  }

  public String getScheme() {
    return null;
  }

  public String getType() {
    return null;
  }

  public CharSequence getCharSequenceExtra(String name) {
    throw new RuntimeException("stub");
  }

  public String getPackage() {
    return null;
  }

  public Intent getSelector() {
    throw new RuntimeException("stub");
  }

  public ComponentName getComponent() {
    return null;
  }

  public Set<String> getCategories() {
    return null;
  }

  public boolean hasCategory(String category) {
    throw new RuntimeException("stub");
  }

  public Intent setAction(String action) {
    throw new RuntimeException("stub");
  }

  public Intent addCategory(String category) {
    return this;
  }

  public Intent setPackage(String packageName) {
    return this;
  }

  public Intent setComponent(ComponentName component) {
    return this;
  }

  public String getStringExtra(String name) {
    throw new RuntimeException("stub");
  }

  public int getIntExtra(String name, int defaultValue) {
    throw new RuntimeException("stub");
  }

  public boolean getBooleanExtra(String name, boolean defaultValue) {
    throw new RuntimeException("stub");
  }

  public android.os.Bundle getBundleExtra(String name) {
    throw new RuntimeException("stub");
  }

  public <T> T getParcelableExtra(String name, Class<T> clazz) {
    throw new RuntimeException("stub");
  }

  public Intent putExtra(String name, float[] value) {
    throw new RuntimeException("stub");
  }
}
