package aa.host;

import android.content.Context;
import android.os.Handler;
import android.os.Looper;
import android.view.View;
import android.view.inputmethod.BaseInputConnection;
import android.view.inputmethod.EditorInfo;
import android.view.inputmethod.InputConnection;
import java.lang.reflect.Proxy;
import java.util.function.BiConsumer;

/**
 * Editors that the PC's input method writes in (e2e process-input-method), run in the process of platform-demo
 * (ProcessLauncher --probe), from the top: a text field, an editor that only knows its input connection (as those of
 * Jetpack Compose), a password, and a view without text, each of a quarter of the screen. What they get is told, and for
 * the fields their text once it has settled: composed text between braces, its converted clause between brackets, the
 * selection at the bars.
 */
public final class InputMethodProbe {
  private static final Handler main = new Handler(Looper.getMainLooper());

  private InputMethodProbe() {}

  private static void say(String line) {
    System.out.println("saisie : " + line);
  }

  private static Object listener(String type, BiConsumer<String, Object[]> called) {
    Class<?> cls = Reflect.type(type);
    return Proxy.newProxyInstance(InputMethodProbe.class.getClassLoader(), new Class<?>[] {cls}, (p, m, a) -> {
      switch (m.getName()) {
        case "hashCode":
          return 1;
        case "equals":
          return p == a[0];
        case "toString":
          return type;
        default:
          called.accept(m.getName(), a);
          return m.getReturnType() == boolean.class ? false : null;
      }
    });
  }

  private static String describe(Object field) {
    Object text = Reflect.call(field, "getText");
    String plain = text.toString();
    Class<?> base = Reflect.type("android.view.inputmethod.BaseInputConnection"), selection = Reflect.type("android.text.Selection");
    int from = (Integer) Reflect.callStatic(base, "getComposingSpanStart", text);
    int to = (Integer) Reflect.callStatic(base, "getComposingSpanEnd", text);
    int start = (Integer) Reflect.callStatic(selection, "getSelectionStart", text);
    int end = (Integer) Reflect.callStatic(selection, "getSelectionEnd", text);
    int targetStart = -1, targetEnd = -1;
    for (Object span : (Object[]) Reflect.call(text, "getSpans", 0, plain.length(), Reflect.type("android.text.style.BackgroundColorSpan"))) {
      targetStart = (Integer) Reflect.call(text, "getSpanStart", span);
      targetEnd = (Integer) Reflect.call(text, "getSpanEnd", span);
    }
    StringBuilder out = new StringBuilder();
    for (int i = 0; i <= plain.length(); i++) {
      if (i == targetEnd) out.append(']');
      if (i == to && from >= 0) out.append('}');
      if (i == start) out.append('|');
      if (i == end && end != start) out.append('|');
      if (i == from) out.append('{');
      if (i == targetStart) out.append('[');
      if (i < plain.length()) out.append(plain.charAt(i));
    }
    return out.toString();
  }

  private static Object field(Object activity, String name, int color) throws Exception {
    Object field = Class.forName("android.widget.EditText").getConstructor(Context.class).newInstance(activity);
    Reflect.call(field, "setBackgroundColor", color);
    Runnable tell = () -> say(name + " « " + describe(field) + " »");
    Object watcher = listener("android.text.TextWatcher", (called, a) -> {
      if (!called.equals("afterTextChanged")) return;
      main.removeCallbacks(tell);
      main.postDelayed(tell, 200);
      // The application changes its text itself.
      if (a[0].toString().contains("zz")) main.post(() -> Reflect.call(field, "setText", "remplacé"));
    });
    field.getClass().getMethod("addTextChangedListener", Class.forName("android.text.TextWatcher")).invoke(field, watcher);
    keys(field, name);
    return field;
  }

  private static void keys(Object view, String name) throws Exception {
    Object keys = listener("android.view.View$OnKeyListener", (called, a) -> {
      Object event = a[2];
      int action = (Integer) Reflect.call(event, "getAction");
      if (action != 1) {
        say(name + ", touche " + Reflect.callStatic(Reflect.type("android.view.KeyEvent"), "keyCodeToString", a[1])
            + (action == 2 ? " « " + Reflect.call(event, "getCharacters") + " »" : ""));
      }
    });
    view.getClass().getMethod("setOnKeyListener", Class.forName("android.view.View$OnKeyListener")).invoke(view, keys);
  }

  /** An editor without key listener nor Editable. */
  private static final class OwnEditor extends View {
    OwnEditor(Context context) {
      super(context);
    }

    @Override
    public boolean onCheckIsTextEditor() {
      return true;
    }

    @Override
    public InputConnection onCreateInputConnection(EditorInfo out) {
      out.inputType = 1;  // InputType.TYPE_CLASS_TEXT
      say("éditeur, connexion ouverte");
      return new BaseInputConnection(this, true) {
        @Override
        public boolean commitText(CharSequence text, int newCursorPosition) {
          say("éditeur, commitText « " + text + " » " + newCursorPosition);
          return true;
        }

        @Override
        public boolean setComposingText(CharSequence text, int newCursorPosition) {
          say("éditeur, setComposingText « " + text + " » " + newCursorPosition);
          return true;
        }

        @Override
        public boolean finishComposingText() {
          say("éditeur, finishComposingText");
          return true;
        }
      };
    }
  }

  /** When it is touched, as a text field does. */
  private static void takesFocus(View view) {
    view.setFocusableInTouchMode(true);
    Reflect.call(view, "setClickable", true);
  }

  public static Object run(Object app) throws Exception {
    Object thread = Reflect.callStatic(Class.forName("android.app.ActivityThread"), "currentActivityThread");
    Object record = ((java.util.Map<?, ?>) Reflect.get(thread, "mActivities")).values().iterator().next();
    Object activity = Reflect.get(record, "activity");

    Object text = field(activity, "texte", 0xFF2E7D32);
    View own = new OwnEditor((Context) activity);
    own.setBackgroundColor(0xFF1565C0);
    takesFocus(own);
    Object password = field(activity, "mot de passe", 0xFF6A1B9A);
    Reflect.call(password, "setInputType", 0x1 | 0x80);  // TYPE_CLASS_TEXT | TYPE_TEXT_VARIATION_PASSWORD
    View plain = new View((Context) activity);
    plain.setBackgroundColor(0xFFF9A825);
    takesFocus(plain);
    keys(plain, "vue");

    Object column = Class.forName("android.widget.LinearLayout").getConstructor(Context.class).newInstance(activity);
    Reflect.call(column, "setOrientation", 1);  // VERTICAL
    Class<?> params = Class.forName("android.widget.LinearLayout$LayoutParams");
    for (Object view : new Object[] {text, own, password, plain}) {
      column.getClass().getMethod("addView", View.class, Class.forName("android.view.ViewGroup$LayoutParams"))
          .invoke(column, view, params.getConstructor(int.class, int.class, float.class).newInstance(-1, 0, 1f));
    }
    activity.getClass().getMethod("setContentView", View.class).invoke(activity, column);
    Reflect.call(text, "requestFocus");
    return Boolean.FALSE;  // the input script goes on, and ends the run
  }
}
