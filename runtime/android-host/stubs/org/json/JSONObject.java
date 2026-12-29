package org.json;

// Declaration of the library class for javac only (see ../../../README.md).
public class JSONObject {
  public static final Object NULL = null;
  public JSONObject() {}
  public JSONObject(String json) throws JSONException {}
  public JSONObject put(String name, Object value) throws JSONException {
    throw new RuntimeException("stub");
  }
  public JSONObject put(String name, int value) throws JSONException {
    throw new RuntimeException("stub");
  }
  public JSONObject put(String name, long value) throws JSONException {
    throw new RuntimeException("stub");
  }
  public JSONObject put(String name, double value) throws JSONException {
    throw new RuntimeException("stub");
  }
  public static String quote(String data) {
    throw new RuntimeException("stub");
  }
  public Object opt(String name) {
    throw new RuntimeException("stub");
  }
  public JSONObject optJSONObject(String name) {
    throw new RuntimeException("stub");
  }
  public org.json.JSONArray optJSONArray(String name) {
    throw new RuntimeException("stub");
  }
  public long optLong(String name) {
    throw new RuntimeException("stub");
  }
  public String getString(String name) throws JSONException {
    throw new RuntimeException("stub");
  }
  public String optString(String name) {
    throw new RuntimeException("stub");
  }
  public boolean optBoolean(String name) {
    throw new RuntimeException("stub");
  }
}
