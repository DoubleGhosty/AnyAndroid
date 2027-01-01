package aa.host.services;

import android.hardware.input.IInputManager;
import android.view.InputDevice;
import android.view.KeyCharacterMap;
import android.view.PointerIcon;

/**
 * The "input" service (ADR-006 J8): the input devices of the emulated phone, as system_server's
 * InputReader reports them: the virtual keyboard (id -1, always present on Android), with the key
 * character map {@code Virtual.kcm} of the system image, and the PC's keyboard when the host gives
 * one, with {@code Generic.kcm} and the layout of Windows, and its mouse. What they do reaches the
 * application through its InputChannel.
 */
public final class InputService extends IInputManager.Stub {
  private static final String VIRTUAL_KEYBOARD_KCM = "/system/usr/keychars/Virtual.kcm";

  /** The PC's keyboard (bridge.h, kHostKeyboard). */
  private static final int HOST_KEYBOARD = 2;

  /** The phone's touchscreen (bridge.h, kTouchscreen): the left button of the mouse, and the fingers on the PC's. */
  private static final int TOUCHSCREEN = 1;

  /** The PC's mouse (bridge.h, kHostMouse). */
  private static final int HOST_MOUSE = 3;

  private static InputService instance;

  private InputDevice virtualKeyboard;
  private InputDevice hostKeyboard;
  private InputDevice hostMouse;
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
      ++service.generation;
      int[] ids = service.getInputDeviceIds();
      devices = new int[ids.length * 2];
      for (int i = 0; i < ids.length; i++) {
        devices[i * 2] = ids[i];
        devices[i * 2 + 1] = ids[i] == HOST_KEYBOARD ? service.generation : 0;
      }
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
    if (deviceId == TOUCHSCREEN) {
      int touch = InputDevice.SOURCE_TOUCHSCREEN;
      return new InputDevice.Builder()
          .setId(TOUCHSCREEN)
          .setName("Touchscreen")
          .setDescriptor("touchscreen")
          .setSources(touch)
          .setKeyCharacterMap(KeyCharacterMap.obtainEmptyMap(TOUCHSCREEN))
          // TouchInputMapper.populateDeviceInfo: AXIS_X, AXIS_Y, AXIS_PRESSURE, AXIS_SIZE
          .addMotionRange(0, touch, 0, DisplayService.width() - 1, 0, 0, 0)
          .addMotionRange(1, touch, 0, DisplayService.height() - 1, 0, 0, 0)
          .addMotionRange(2, touch, 0, 1, 0, 0, 0)
          .addMotionRange(3, touch, 0, 1, 0, 0, 0)
          .build();
    }
    if (deviceId == HOST_MOUSE && nativeHasHostMouse()) {
      if (hostMouse == null) {
        int mouse = InputDevice.SOURCE_MOUSE;
        hostMouse = new InputDevice.Builder()
            .setId(HOST_MOUSE)
            .setName("PC Mouse")
            .setDescriptor("pc-mouse")
            .setExternal(true)
            .setSources(mouse)
            .setKeyCharacterMap(KeyCharacterMap.obtainEmptyMap(HOST_MOUSE))  // what writeToParcel asks for
            // CursorInputMapper.populateDeviceInfo: AXIS_X, AXIS_Y, AXIS_PRESSURE, AXIS_VSCROLL, AXIS_HSCROLL
            .addMotionRange(0, mouse, 0, DisplayService.width() - 1, 0, 0, 0)
            .addMotionRange(1, mouse, 0, DisplayService.height() - 1, 0, 0, 0)
            .addMotionRange(2, mouse, 0, 1, 0, 0, 0)
            .addMotionRange(9, mouse, -1, 1, 0, 0, 0)
            .addMotionRange(10, mouse, -1, 1, 0, 0, 0)
            .build();
      }
      return hostMouse;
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
    java.util.stream.IntStream.Builder ids = java.util.stream.IntStream.builder().add(KeyCharacterMap.VIRTUAL_KEYBOARD)
        .add(TOUCHSCREEN);
    if (nativeHasHostKeyboard()) ids.add(HOST_KEYBOARD);
    if (nativeHasHostMouse()) ids.add(HOST_MOUSE);
    return ids.build().toArray();
  }

  /** Whether the PC's mouse is a device of the phone: with a window, or an input script that moves it. */
  private static native boolean nativeHasHostMouse();

  /** The shape of the PC's pointer over the window under it. */
  private static native void nativeSetPointerIcon(int type);

  /**
   * InputManagerService.setPointerIcon: the window under the mouse chose a shape. The shapes of Android
   * become those of Windows; a picture of the application's (TYPE_CUSTOM) stays an arrow.
   */
  @Override
  public boolean setPointerIcon(PointerIcon icon, int displayId, int deviceId, int pointerId, android.os.IBinder inputToken) {
    java.util.Objects.requireNonNull(icon);
    if (deviceId != HOST_MOUSE || !nativeHasHostMouse()) return false;
    nativeSetPointerIcon(icon.getType());
    return true;
  }

  /** InputManager.SWITCH_STATE_OFF: a phone, not a tablet folded over its keyboard. */
  @Override
  public int isInTabletMode() {
    return 0;
  }
}
