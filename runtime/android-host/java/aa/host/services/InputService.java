package aa.host.services;

import android.hardware.input.IInputManager;
import android.view.InputDevice;
import android.view.KeyCharacterMap;

/**
 * The "input" service (ADR-006 J8): the input devices of the emulated phone, as system_server's
 * InputReader reports them: the virtual keyboard (id -1, always present on Android), with the key
 * character map {@code Virtual.kcm} of the system image, and the PC's keyboard when the host gives
 * one, with {@code Generic.kcm} and the layout of Windows. The window's mouse and its keys reach the
 * application through its InputChannel.
 */
public final class InputService extends IInputManager.Stub {
  private static final String VIRTUAL_KEYBOARD_KCM = "/system/usr/keychars/Virtual.kcm";

  /** The PC's keyboard (bridge.h, kHostKeyboard). */
  private static final int HOST_KEYBOARD = 2;

  private static InputService instance;

  private InputDevice virtualKeyboard;
  private InputDevice hostKeyboard;
  /** EventHub and InputReader: another one each time the device changes. */
  private int generation = 1;

  /**
   * InputManagerService.getVelocityTrackerStrategy: the "persist.input.velocitytracker.strategy"
   * property, unset on a phone: empty, so VelocityTracker takes its default strategy.
   */
  public String getVelocityTrackerStrategy() {
    return "";
  }

  /** The registered listeners by calling pid (InputManagerService.mInputDevicesChangedListeners). */
  private final java.util.Map<Integer, android.hardware.input.IInputDevicesChangedListener> devicesListeners =
      new java.util.HashMap<>();

  /**
   * registerInputDevicesChangedListener: one listener per process (its pid), dropped when the
   * process dies (binderDied). Called when the PC's keyboard changes its layout.
   */
  public synchronized void registerInputDevicesChangedListener(android.hardware.input.IInputDevicesChangedListener listener) {
    if (listener == null) throw new IllegalArgumentException("listener must not be null");
    int pid = android.os.Binder.getCallingPid();
    if (devicesListeners.containsKey(pid)) {
      throw new SecurityException("The calling process has already registered an InputDevicesChangedListener.");
    }
    try {
      listener.asBinder().linkToDeath(() -> {
        synchronized (InputService.this) {
          devicesListeners.remove(pid);
        }
      }, 0);
    } catch (android.os.RemoteException e) {
      return;  // already dead
    }
    devicesListeners.put(pid, listener);
  }

  public InputService() {
    super(LocalPermissionEnforcer.INSTANCE);
    instance = this;
  }

  /** Whether the device has a hardware keyboard: the PC's. */
  static native boolean nativeHasHostKeyboard();

  /** The map of the PC's keyboard with its current layout. */
  private static native KeyCharacterMap nativeHostKeyboardMap(int deviceId);

  /**
   * The user chose another layout in Windows (bridge, on the input dispatcher's thread):
   * InputManagerService.deliverInputDevicesChanged, with the id and the generation of each device.
   */
  private static void hostKeyboardChanged() {
    InputService service = instance;
    if (service == null) return;
    java.util.List<android.hardware.input.IInputDevicesChangedListener> listeners;
    int[] devices;
    synchronized (service) {
      service.hostKeyboard = null;
      devices = new int[] {KeyCharacterMap.VIRTUAL_KEYBOARD, 0, HOST_KEYBOARD, ++service.generation};
      listeners = new java.util.ArrayList<>(service.devicesListeners.values());
    }
    for (android.hardware.input.IInputDevicesChangedListener listener : listeners) {
      try {
        listener.onInputDevicesChanged(devices);
      } catch (android.os.RemoteException e) {
        // Its process died: binderDied takes it out.
      }
    }
  }

  /** InputReader's map loading (EventHub, KeyCharacterMap::load), done by the bridge. */
  private static native KeyCharacterMap nativeLoadKeyCharacterMap(int deviceId, String path);

  @Override
  public synchronized InputDevice getInputDevice(int deviceId) {
    if (deviceId == HOST_KEYBOARD && nativeHasHostKeyboard()) {
      if (hostKeyboard == null) {
        hostKeyboard = new InputDevice.Builder()
            .setId(HOST_KEYBOARD)
            .setGeneration(generation)
            .setName("PC Keyboard")
            .setDescriptor("pc-keyboard")
            .setExternal(true)
            .setSources(InputDevice.SOURCE_KEYBOARD)
            .setKeyboardType(InputDevice.KEYBOARD_TYPE_ALPHABETIC)
            .setKeyCharacterMap(nativeHostKeyboardMap(HOST_KEYBOARD))
            .build();
      }
      return hostKeyboard;
    }
    if (deviceId != KeyCharacterMap.VIRTUAL_KEYBOARD) {
      return null;
    }
    if (virtualKeyboard == null) {
      virtualKeyboard = new InputDevice.Builder()
          .setId(KeyCharacterMap.VIRTUAL_KEYBOARD)
          .setName("Virtual")
          .setDescriptor("<virtual>")
          .setSources(InputDevice.SOURCE_KEYBOARD)
          .setKeyboardType(InputDevice.KEYBOARD_TYPE_ALPHABETIC)
          .setKeyCharacterMap(nativeLoadKeyCharacterMap(KeyCharacterMap.VIRTUAL_KEYBOARD, VIRTUAL_KEYBOARD_KCM))
          .setIsVirtualDevice(true)
          .build();
    }
    return virtualKeyboard;
  }

  @Override
  public int[] getInputDeviceIds() {
    return nativeHasHostKeyboard() ? new int[] {KeyCharacterMap.VIRTUAL_KEYBOARD, HOST_KEYBOARD}
        : new int[] {KeyCharacterMap.VIRTUAL_KEYBOARD};
  }

  /** InputManager.SWITCH_STATE_OFF: a phone, not a tablet folded over its keyboard. */
  @Override
  public int isInTabletMode() {
    return 0;
  }
}
