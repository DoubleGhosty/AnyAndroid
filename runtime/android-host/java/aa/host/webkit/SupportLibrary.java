package aa.host.webkit;

import android.net.Uri;
import android.webkit.WebView;
import java.lang.reflect.InvocationHandler;
import java.lang.reflect.InvocationTargetException;
import java.lang.reflect.Method;
import java.lang.reflect.Proxy;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.concurrent.Callable;
import org.json.JSONException;
import org.json.JSONObject;

/**
 * The provider's side of androidx.webkit (Chromium's support_library): what WebViewCompat adds to WebView. The two sides
 * share no class. Each gives the other InvocationHandlers for the interfaces of org.chromium.support_lib_boundary, which
 * the application carries, and a call is its method's name and arguments. The library uses only the features that
 * getSupportedFeatures names:
 *
 * <ul>
 *   <li>WEB_MESSAGE_LISTENER: an object of the pages whose postMessage reaches the application, with an answer. The
 *       origin it is told is WebView2's word, not the page's. Text only; the ports a page adds are left out, and a frame
 *       without a URL of its own (about:blank, srcdoc) has origin "null".
 *   <li>DOCUMENT_START_SCRIPT: a script run before the page's own.
 * </ul>
 */
public final class SupportLibrary {
  private static final String[] FEATURES = {"WEB_MESSAGE_LISTENER", "DOCUMENT_START_SCRIPT:1"};

  /** Whether one of the rules `r` matches the document's origin (OriginRule.matches, self.origin). */
  private static final String ALLOWED =
      "(function(r){var u=null;try{u=new URL(self.origin)}catch(e){}"
          + "var s=(u||location).protocol.slice(0,-1),h=u?u.hostname:'',p=u?+(u.port||{http:80,https:443}[s]||-1):-1;"
          + "return r.some(function(x){return !x||x[0]===s&&(!x[1]||x[2]===p&&(x[1][0]==='*'?h.endsWith(x[1].slice(1)):x[1]===h));});})";

  /** The object of a message listener (Chromium's JsBinding); $RULES and $NAME are replaced. */
  private static final String LISTENER =
      "(function(){if(!" + ALLOWED + "($RULES))return;var w=window.chrome&&chrome.webview;if(!w)return;"
          + "var name=$NAME,post=w.postMessage.bind(w),listeners=[],on=null,o={"
          + "postMessage:function(m,ports){if(typeof m!=='string')throw new TypeError('message must be a string');"
          + "if(ports&&ports.length)console.warn(name+'.postMessage: ports are not supported');post({aaListener:name,data:m});},"
          + "addEventListener:function(t,l){if(t==='message'&&typeof l==='function'&&listeners.indexOf(l)<0)listeners.push(l);},"
          + "removeEventListener:function(t,l){var i=listeners.indexOf(l);if(t==='message'&&i>=0)listeners.splice(i,1);}};"
          + "Object.defineProperty(o,'onmessage',{enumerable:true,get:function(){return on;},"
          + "set:function(l){on=typeof l==='function'?l:null;}});"
          + "function tell(l,e){try{l.call(o,e);}catch(x){setTimeout(function(){throw x;});}}"
          + "w.addEventListener('message',function(e){var d=e.data;if(!d||d.aaReply!==name)return;var event={data:d.data};"
          + "if(on)tell(on,event);listeners.slice().forEach(function(l){if(listeners.indexOf(l)>=0)tell(l,event);});});"
          + "Object.defineProperty(window,name,{value:o,configurable:true,enumerable:true,writable:true});})();";

  private SupportLibrary() {}

  /** An object given to the application's side. */
  private abstract static class Side implements InvocationHandler {
    abstract Object call(String method, Object[] args) throws Exception;

    @Override
    public final Object invoke(Object proxy, Method method, Object[] args) throws Throwable {
      if (method.getDeclaringClass() == Object.class) {
        switch (method.getName()) {
          case "equals":
            return args[0] != null && Proxy.isProxyClass(args[0].getClass()) && Proxy.getInvocationHandler(args[0]) == this;
          case "hashCode":
            return System.identityHashCode(this);
          default:
            return toString();
        }
      }
      return call(method.getName(), args);
    }

    static Object unknown(String method) {
      System.err.println("W/WebView: androidx.webkit : " + method + " n'est pas fourni par l'hôte");
      throw new UnsupportedOperationException(method);
    }
  }

  public static InvocationHandler factory() {
    return new Side() {
      @Override
      Object call(String method, Object[] args) {
        switch (method) {
          case "getSupportedFeatures":
            return FEATURES.clone();
          case "createWebView":
            return ((HostWebView) ((WebView) args[0]).getWebViewProvider()).supportLibrary();
          default:
            return unknown(method);
        }
      }
    };
  }

  private static final class Listener {
    List<OriginRule> rules;
    long script;
    InvocationHandler handler;
    // The answers of the last documents: the same object for the same document (JsReplyProxyImpl is its peer).
    final Map<Long, Side> replies = new LinkedHashMap<Long, Side>() {
      @Override
      protected boolean removeEldestEntry(Map.Entry<Long, Side> eldest) {
        return size() > 50;
      }
    };
  }

  /** WebViewProviderBoundaryInterface of a view. */
  static final class Page extends Side {
    private final HostWebView view;
    private final Map<String, Listener> listeners = new HashMap<>();
    private long nextScript = 1;

    Page(HostWebView view) {
      this.view = view;
    }

    private static List<OriginRule> rules(String[] raw) {
      List<OriginRule> rules = new ArrayList<>();
      for (int i = 0; i < raw.length; i++) {
        if (raw[i] == null || raw[i].isEmpty()) throw new IllegalArgumentException("allowedOriginRules[" + i + "] is null or empty");
        OriginRule rule = OriginRule.parse(raw[i]);
        if (rule == null) throw new IllegalArgumentException("allowedOriginRules " + raw[i] + " is invalid");
        rules.add(rule);
      }
      return rules;
    }

    private static String json(List<OriginRule> rules) {
      StringBuilder out = new StringBuilder("[");
      for (OriginRule rule : rules) out.append(out.length() > 1 ? "," : "").append(rule.toJson());
      return out.append("]").toString();
    }

    @Override
    synchronized Object call(String method, Object[] args) {
      switch (method) {
        case "addWebMessageListener":
          if (args.length != 3) return unknown(method + " (monde à part)");
          add((String) args[0], rules((String[]) args[1]), (InvocationHandler) args[2]);
          return null;
        case "removeWebMessageListener": {
          Listener listener = listeners.remove((String) args[0]);
          if (listener != null) view.removeStartScript(listener.script);
          return null;
        }
        case "addDocumentStartJavaScript": {
          List<OriginRule> rules = rules((String[]) args[1]);
          boolean all = false;
          for (OriginRule rule : rules) all |= rule.any;
          long script = nextScript++;
          view.addStartScript(script, all ? (String) args[0] : "if(" + ALLOWED + "(" + json(rules) + ")){\n" + args[0] + "\n}");
          return new Side() {
            @Override
            Object call(String name, Object[] none) {
              if (!name.equals("remove")) return unknown(name);
              view.removeStartScript(script);
              return null;
            }
          };
        }
        default:
          return unknown(method);
      }
    }

    private void add(String name, List<OriginRule> rules, InvocationHandler handler) {
      if (name == null || name.isEmpty()) throw new IllegalArgumentException("jsObjectName shouldn't be null or empty string");
      if (listeners.containsKey(name)) throw new IllegalArgumentException("jsObjectName " + name + " was already added.");
      Listener listener = new Listener();
      listener.rules = rules;
      listener.handler = handler;
      listener.script = nextScript++;
      listeners.put(name, listener);
      view.addStartScript(listener.script, LISTENER.replace("$RULES", json(rules)).replace("$NAME", JSONObject.quote(name)));
    }

    /** A message of a page, on the view's thread; `document` names the one it comes from. */
    void onMessage(long document, String url, boolean mainFrame, String json) {
      String name, text;
      try {
        JSONObject message = new JSONObject(json);
        name = message.optString("aaListener");
        text = message.getString("data");
      } catch (JSONException e) {
        return;  // the page's own use of chrome.webview
      }
      OriginRule.Origin origin = OriginRule.Origin.of(url);
      Listener listener;
      Side reply;
      synchronized (this) {
        listener = listeners.get(name);
        if (listener == null) return;
        boolean allowed = false;
        for (OriginRule rule : listener.rules) allowed |= rule.matches(origin);
        if (!allowed) return;
        reply = listener.replies.get(document);
        if (reply == null) listener.replies.put(document, reply = new Reply(view, document, name));
      }
      post(listener.handler, view.webView, new Message(text), Uri.parse(origin.toString()), mainFrame, reply);
    }

    /** WebMessageListenerBoundaryInterface.onPostMessage; the interface is the application's. */
    private static void post(InvocationHandler handler, WebView view, Side message, Uri origin, boolean mainFrame, Side reply) {
      Method method;
      try {
        method = Class.forName("org.chromium.support_lib_boundary.WebMessageListenerBoundaryInterface", false, handler.getClass().getClassLoader())
            .getMethod("onPostMessage", WebView.class, InvocationHandler.class, Uri.class, boolean.class, InvocationHandler.class);
      } catch (ReflectiveOperationException e) {
        System.err.println("W/WebView: androidx.webkit : écouteur de messages sans son interface : " + e);
        return;
      }
      try {
        handler.invoke(null, method, new Object[] {view, message, origin, mainFrame, reply});
      } catch (Throwable t) {
        Throwable cause = t instanceof InvocationTargetException && t.getCause() != null ? t.getCause() : t;
        if (cause instanceof RuntimeException) throw (RuntimeException) cause;
        if (cause instanceof java.lang.Error) throw (java.lang.Error) cause;
        throw new RuntimeException(cause);
      }
    }
  }

  /** WebMessageBoundaryInterface, and the WebMessagePayloadBoundaryInterface of its text. */
  private static final class Message extends Side {
    private final String text;

    Message(String text) {
      this.text = text;
    }

    @Override
    Object call(String method, Object[] args) {
      switch (method) {
        case "getData":
        case "getAsString":
          return text;
        case "getMessagePayload":
          return this;
        case "getType":
          return 0;  // TYPE_STRING
        case "getPorts":
          return new InvocationHandler[0];
        case "getSupportedFeatures":
          return new String[0];
        default:
          return unknown(method);
      }
    }
  }

  /** JsReplyProxyBoundaryInterface: answers the page's object with a "message" event. */
  private static final class Reply extends Side {
    private final HostWebView view;
    private final long document;
    private final String name;
    private Object peer;

    Reply(HostWebView view, long document, String name) {
      this.view = view;
      this.document = document;
      this.name = name;
    }

    @Override
    Object call(String method, Object[] args) throws Exception {
      switch (method) {
        case "postMessage":
          view.postMessage(document, "{\"aaReply\":" + JSONObject.quote(name) + ",\"data\":" + JSONObject.quote((String) args[0]) + "}");
          return null;
        case "getOrCreatePeer":
          synchronized (this) {
            if (peer == null) peer = ((Callable<?>) args[0]).call();
            return peer;
          }
        default:
          return unknown(method);
      }
    }
  }
}
