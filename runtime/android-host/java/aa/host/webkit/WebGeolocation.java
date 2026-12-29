package aa.host.webkit;

import aa.host.Reflect;
import android.location.Criteria;
import android.location.Location;
import android.location.LocationListener;
import android.os.Looper;
import android.webkit.GeolocationPermissions;
import android.webkit.WebChromeClient;
import java.util.HashMap;
import java.util.List;
import java.util.Map;
import org.json.JSONException;
import org.json.JSONObject;

/**
 * navigator.geolocation of a view's pages, as Android's WebView has it: the application answers for the origin
 * (WebChromeClient.onGeolocationPermissionsShowPrompt, or the answer GeolocationPermissions keeps), and the position is
 * the one LocationManager gives the application, with its permissions. A script put at the start of the documents replaces
 * the methods of Geolocation, so WebView2's own source, the PC's position with Windows' prompt, is never asked; the host
 * refuses it besides (webview_host.cpp).
 *
 * <p>From Chromium: AwContents.onGeolocationPermissionsShowPrompt for the answers, LocationProviderAndroid for the
 * requests. The page's side counts the requests, their timeouts and maximumAge; this side sees one request per document,
 * from its first to its last. Everything runs on the view's thread, but the application's answer, which may come from any.
 */
final class WebGeolocation {
  private static final long SCRIPT_NUMBER = Long.MAX_VALUE;  // SupportLibrary counts from 1

  // GeolocationPositionError: 1 PERMISSION_DENIED, 2 POSITION_UNAVAILABLE, 3 TIMEOUT.
  private static final String SCRIPT =
      "(function(){if(typeof Geolocation==='undefined')return;var P=Geolocation.prototype,w=window.chrome&&chrome.webview;"
          + "var post=w&&w.postMessage.bind(w),all=new Map(),next=1,last=null,on=false,high=false,granted=false;"
          + "function make(type,values){var o=Object.create(type?type.prototype:Object.prototype);"
          + "for(var k in values)Object.defineProperty(o,k,{value:values[k],enumerable:true});"
          + "Object.defineProperty(o,'toJSON',{value:function(){return values;}});return o;}"
          + "function call(f,v){if(typeof f==='function')try{f(v);}catch(x){setTimeout(function(){throw x;});}}"
          + "function drop(id){var r=all.get(id);if(r){clearTimeout(r.timer);all.delete(id);}update();}"
          + "function fail(id,code,message){var r=all.get(id);if(!r)return;if(r.once)drop(id);"
          + "call(r.error,make(window.GeolocationPositionError,{code:code,message:message}));}"
          + "function update(){var h=false;all.forEach(function(r){h=h||r.high;});"
          + "if(all.size?on&&h===high:!on)return;on=all.size>0;high=h;if(!on){granted=false;last=null;}"
          + "post({aaGeolocation:on?'start':'stop',high:high});}"
          + "function wait(id){var r=all.get(id);if(!r||!granted||r.timeout===Infinity)return;clearTimeout(r.timer);"
          + "r.timer=setTimeout(function(){fail(id,3,'Timeout expired');},r.timeout);}"
          + "function give(id,p){var r=all.get(id);if(!r)return;clearTimeout(r.timer);if(r.once)drop(id);call(r.success,p);}"
          + "function ask(once,success,error,o){if(typeof success!=='function')"
          + "throw new TypeError(\"Failed to execute '\"+(once?'getCurrentPosition':'watchPosition')+\"' on 'Geolocation': parameter 1 is not of type 'Function'.\");"
          + "o=o||{};var id=next++,t=o.timeout===undefined?Infinity:Math.max(0,+o.timeout||0),age=Math.max(0,+o.maximumAge||0);"
          + "all.set(id,{once:once,success:success,error:error,high:!!o.enableHighAccuracy,timeout:t>2147483647?Infinity:t,timer:0});"
          + "var no=!window.isSecureContext?'Only secure origins are allowed (see: https://goo.gl/Y0ZkNV).':"
          + "document.featurePolicy&&!document.featurePolicy.allowsFeature('geolocation')?"
          + "'Geolocation has been disabled in this document by permissions policy.':!post?'User denied Geolocation':null;"
          + "if(no){setTimeout(function(){var r=all.get(id);all.delete(id);if(r)call(r.error,make(window.GeolocationPositionError,{code:1,message:no}));});return id;}"
          + "if(last&&Date.now()-last.timestamp<=age){var p=last;setTimeout(function(){give(id,p);});}else wait(id);"
          + "update();return id;}"
          + "function put(name,f){Object.defineProperty(P,name,{value:f,configurable:true,enumerable:true,writable:true});}"
          + "put('getCurrentPosition',function getCurrentPosition(success,error,options){ask(true,success,error,options);});"
          + "put('watchPosition',function watchPosition(success,error,options){return ask(false,success,error,options);});"
          + "put('clearWatch',function clearWatch(id){var r=all.get(id);if(r&&!r.once)drop(id);});"
          + "if(w)w.addEventListener('message',function(e){var d=e.data;if(!d||!d.aaGeolocation||!on)return;"
          + "var ids=Array.from(all.keys());"
          + "if(d.aaGeolocation==='granted'){granted=true;ids.forEach(wait);}"
          + "else if(d.aaGeolocation==='error'&&d.code===1){var refused=Array.from(all.values());all.clear();update();"
          + "refused.forEach(function(r){clearTimeout(r.timer);call(r.error,make(window.GeolocationPositionError,{code:1,message:d.message}));});}"
          + "else if(d.aaGeolocation==='error')ids.forEach(function(id){fail(id,d.code,d.message);});"
          + "else if(d.aaGeolocation==='position'){last=make(window.GeolocationPosition,"
          + "{coords:make(window.GeolocationCoordinates,d.coords),timestamp:d.timestamp});var p=last;"
          + "ids.forEach(function(id){give(id,p);});}});})();";

  private final HostWebView view;
  private final Map<Long, Request> requests = new HashMap<>();
  private boolean paused;

  WebGeolocation(HostWebView view) {
    this.view = view;
  }

  /** What one document asks, from its first pending request to its last. */
  private final class Request implements LocationListener {
    final long document;
    final String origin;
    boolean high, asked, allowed, listening;

    Request(long document, String origin) {
      this.document = document;
      this.origin = origin;
    }

    @Override
    public void onLocationChanged(Location location) {
      if (listening) position(this, location);
    }

    // Not in the interface's defaults for an application of before Android 11.
    @Override
    public void onProviderEnabled(String provider) {}

    @Override
    public void onProviderDisabled(String provider) {}
  }

  void start() {
    view.addStartScript(SCRIPT_NUMBER, SCRIPT);
  }

  void destroy() {
    for (Request r : requests.values()) listen(r, false);
    requests.clear();
  }

  void pause(boolean pause) {
    paused = pause;
    for (Request r : requests.values().toArray(new Request[0])) {
      if (r.allowed) listen(r, !pause);
    }
  }

  /** A document has gone, with what it was waiting for. */
  void gone(long document) {
    Request r = requests.remove(document);
    if (r == null) return;
    listen(r, false);
    WebChromeClient chrome = view.getWebChromeClient();
    if (r.asked && !r.allowed && chrome != null) chrome.onGeolocationPermissionsHidePrompt();
  }

  /** Whether the message was one of the script's. */
  boolean onMessage(long document, String url, String json) {
    String what;
    boolean high;
    try {
      JSONObject message = new JSONObject(json);
      what = message.optString("aaGeolocation");
      high = message.optBoolean("high");
    } catch (JSONException e) {
      return false;
    }
    if (what.isEmpty()) return false;
    if (what.equals("stop")) {
      gone(document);
    } else if (what.equals("start")) {
      Request r = requests.get(document);
      if (r == null) requests.put(document, r = new Request(document, HostWebData.Geolocation.key(url)));
      boolean changed = r.high != high;
      r.high = high;
      if (r.allowed) {
        if (changed && r.listening) {
          listen(r, false);
          listen(r, true);
        }
      } else if (!r.asked) {
        r.asked = true;
        ask(r);
      }
    }
    return true;
  }

  private void ask(Request r) {
    // An application for Android 7 or later is not asked for an origin that is not secure; the page may lie, not its URL.
    if (!secure(r.origin) || !((HostWebSettings) view.getSettings()).geolocationEnabled()) {
      answer(r, false);
      return;
    }
    Boolean kept = HostFactoryProvider.geolocation.answer(r.origin);
    if (kept != null) {
      answer(r, kept);
      return;
    }
    WebChromeClient chrome = view.getWebChromeClient();
    // WebViewContentsClientAdapter: a client that does not override the method refuses.
    if (chrome == null || !overrides(chrome)) {
      answer(r, false);
      return;
    }
    GeolocationPermissions.Callback callback = (origin, allow, retain) -> view.post(() -> {
      if (retain) HostFactoryProvider.geolocation.keep(origin, allow);
      if (requests.get(r.document) == r && !r.allowed && HostWebData.Geolocation.key(origin).equals(r.origin)) answer(r, allow);
    });
    chrome.onGeolocationPermissionsShowPrompt(r.origin, callback);
  }

  private static boolean overrides(WebChromeClient chrome) {
    try {
      return chrome.getClass().getMethod("onGeolocationPermissionsShowPrompt", String.class, GeolocationPermissions.Callback.class)
          .getDeclaringClass() != WebChromeClient.class;
    } catch (NoSuchMethodException e) {
      return false;
    }
  }

  static boolean secure(String origin) {
    OriginRule.Origin o = OriginRule.Origin.of(origin);
    return o.scheme.equals("https") || o.scheme.equals("file")
        || (o.scheme.equals("http") && (o.host.equals("localhost") || o.host.endsWith(".localhost") || o.host.equals("[::1]")
            || o.host.matches("127(\\.[0-9]{1,3}){3}")));
  }

  private void answer(Request r, boolean allow) {
    if (!allow) {
      requests.remove(r.document);
      error(r, 1, "User denied Geolocation");
      return;
    }
    r.allowed = true;
    tell(r, message("granted"));
    if (!paused) listen(r, true);
  }

  private Object manager() {
    return Reflect.call(view.webView.getContext(), "getSystemService", "location");
  }

  /** LocationProviderAndroid.registerForLocationUpdates, and its end. */
  private void listen(Request r, boolean on) {
    if (r.listening == on) return;
    Object manager = manager();
    if (manager == null) {
      if (on) error(r, 2, "");
      return;
    }
    r.listening = on;
    if (!on) {
      Reflect.call(manager, "removeUpdates", r);
      return;
    }
    try {
      List<?> providers = (List<?>) Reflect.call(manager, "getProviders", true);
      if (providers.size() == 1 && providers.get(0).equals("passive")) {
        Location last = (Location) Reflect.call(manager, "getLastKnownLocation", "passive");
        if (last != null) position(r, last);
        return;
      }
      Criteria criteria = new Criteria();
      if (r.high) Reflect.call(criteria, "setAccuracy", 1);  // Criteria.ACCURACY_FINE
      Reflect.call(manager, "requestLocationUpdates", 0L, 0f, criteria, r, Looper.myLooper());
    } catch (SecurityException e) {
      r.listening = false;
      error(r, 2, "application does not have sufficient geolocation permissions.");
    } catch (IllegalArgumentException e) {
      r.listening = false;
    }
  }

  /** LocationProviderAdapter.onNewLocationAvailable: the accuracy of the altitude is not told. */
  private void position(Request r, Location l) {
    JSONObject message = message("position");
    try {
      JSONObject coords = new JSONObject();
      coords.put("latitude", l.getLatitude());
      coords.put("longitude", l.getLongitude());
      coords.put("altitude", measure(l, "Altitude"));
      coords.put("accuracy", l.hasAccuracy() ? (double) l.getAccuracy() : 0.0);
      coords.put("altitudeAccuracy", JSONObject.NULL);
      coords.put("heading", measure(l, "Bearing"));
      coords.put("speed", measure(l, "Speed"));
      message.put("coords", coords);
      message.put("timestamp", l.getTime());
    } catch (JSONException e) {
      return;  // a number that is not one
    }
    tell(r, message);
  }

  private static Object measure(Location l, String what) {
    return (Boolean) Reflect.call(l, "has" + what) ? ((Number) Reflect.call(l, "get" + what)).doubleValue() : JSONObject.NULL;
  }

  private static JSONObject message(String what) {
    JSONObject message = new JSONObject();
    try {
      message.put("aaGeolocation", what);
    } catch (JSONException e) {
      throw new AssertionError(e);
    }
    return message;
  }

  private void error(Request r, int code, String text) {
    JSONObject message = message("error");
    try {
      message.put("code", code);
      message.put("message", text);
    } catch (JSONException e) {
      throw new AssertionError(e);
    }
    tell(r, message);
  }

  private void tell(Request r, JSONObject message) {
    view.postMessage(r.document, message.toString());
  }
}
