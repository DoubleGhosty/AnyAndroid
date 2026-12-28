package android.media.session;

import android.os.Binder;
import java.util.List;
import java.util.function.Consumer;

public class ParcelableListBinder<T> extends Binder {
  public ParcelableListBinder(Class<T> listElementsClass, Consumer<List<T>> consumer) {}
}
