package aa.host.services;

import android.app.PropertyInvalidatedCache;
import com.android.internal.os.ApplicationSharedMemory;
import java.util.Random;
import java.util.concurrent.atomic.AtomicLong;

/**
 * Invalidation of the framework's binder caches (PropertyInvalidatedCache, IpcDataCache) by the
 * system services, as system_server does it.
 *
 * <p>On a phone, system_server writes the nonces of the "system" caches in the shared memory it
 * created, which every application maps read-only: an application calling invalidateCache gets
 * "write permission denied". AnyAndroid's process is both, and the application keeps its
 * read-only mapping; the host services write through a NonceStore on the writable mapping that
 * SystemServer created, with what PropertyInvalidatedCache.NonceHandler.invalidate and
 * NonceSharedMem.setNonceInternal do (android-17.0.0_r1): the name registered in the store, a new
 * nonce that is not one of the reserved values, none written to a disabled cache.
 */
public final class SystemCaches {
  /** PropertyInvalidatedCache.NONCE_DISABLED, MAX_RESERVED_NONCE; NonceStore.INVALID_NONCE_INDEX. */
  private static final long NONCE_DISABLED = 1;
  private static final long MAX_RESERVED_NONCE = 3;
  private static final int INVALID_NONCE_INDEX = -1;
  /** PropertyInvalidatedCache.NoPreloadHolder: consecutive nonces from a random start. */
  private static final AtomicLong NEXT_NONCE = new AtomicLong(new Random().nextLong());

  private static PropertyInvalidatedCache.NonceStore store;

  private SystemCaches() {}

  /** The writable mapping of system_server's shared memory. */
  public static synchronized void init(ApplicationSharedMemory memory) {
    store = new PropertyInvalidatedCache.NonceStore(memory.getSystemNonceBlock(), true);
  }

  /** PropertyInvalidatedCache.invalidateCache(MODULE_SYSTEM, api) from system_server. */
  public static synchronized void invalidate(String api) {
    store.storeName(api);
    int handle = store.getHandleForName(api);
    if (handle == INVALID_NONCE_INDEX) {
      throw new IllegalStateException("unable to assign nonce handle: " + api);
    }
    if (store.getNonce(handle) == NONCE_DISABLED) {
      return;
    }
    long value;
    do {
      value = NEXT_NONCE.getAndIncrement();
    } while (value >= 0 && value <= MAX_RESERVED_NONCE);
    store.setNonce(handle, value);
  }
}
