package aa.host.services;

import android.os.Bundle;
import java.util.ArrayList;
import java.util.List;

/**
 * The "usb" service (UsbService) of a device with no USB device attached, no accessory, no
 * gadget function enabled and no port HAL (USB_HAL_NOT_SUPPORTED, GADGET_HAL_NOT_SUPPORTED): the
 * host's USB is not the device's.
 */
public final class UsbService extends android.hardware.usb.IUsbManager.Stub {
  public UsbService() {
    super(LocalPermissionEnforcer.INSTANCE);
  }

  public void getDeviceList(Bundle devices) {}

  public android.hardware.usb.UsbAccessory getCurrentAccessory() {
    return null;
  }

  public long getCurrentFunctions() {
    return 0;  // FUNCTION_NONE
  }

  public long getScreenUnlockedFunctions() {
    return 0;
  }

  public boolean isFunctionEnabled(String function) {
    return false;
  }

  public List getPorts() {
    return new ArrayList<>();
  }

  public android.hardware.usb.UsbPortStatus getPortStatus(String portId) {
    return null;
  }

  public int getUsbHalVersion() {
    return -1;  // UsbManager.USB_HAL_NOT_SUPPORTED
  }

  public int getGadgetHalVersion() {
    return -1;  // UsbManager.GADGET_HAL_NOT_SUPPORTED
  }

  public int getCurrentUsbSpeed() {
    return 0;  // UsbSpeed.UNKNOWN
  }

  public boolean isModeChangeSupported(String portId) {
    return false;
  }

  public boolean isAccessoryFfsEnabled() {
    return false;
  }

  public boolean isUvcGadgetSupportEnabled() {
    return false;
  }

  public boolean isPciTunnelingEnabled() {
    return false;
  }

  public boolean hasDefaults(String packageName, int userId) {
    return false;
  }

  public void clearDefaults(String packageName, int userId) {}
}
