// Native stand-in for the Web Bluetooth bridge so BtleHubWasm's parsing can be
// unit-tested without a browser. Only the notification callback is kept.
#include "webbluetooth_bridge.h"

namespace {
BleNotificationCallback g_notificationCallback;
}

namespace WebBluetoothBridge {
void setNotificationCallback(BleNotificationCallback cb) { g_notificationCallback = std::move(cb); }
void setConnectedCallback(BleConnectedCallback) {}
void setConnectionErrorCallback(BleConnectionErrorCallback) {}
void setDisconnectedCallback(BleDisconnectedCallback) {}
void setReconnectRequestCallback(BleReconnectRequestCallback) {}
void registerTestScanApi() {}
void scanForDevices() {}
void disconnectDevice() {}
void sendFtmsSetIndoorBikeSimulation(int) {}
void sendFtmsSetTargetPower(int) {}
void sendFtmsSetResistanceLevel(int) {}
void requestFtmsControl() {}
} // namespace WebBluetoothBridge
