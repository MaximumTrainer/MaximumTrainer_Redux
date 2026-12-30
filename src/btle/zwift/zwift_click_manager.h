#ifndef ZWIFT_CLICK_MANAGER_H
#define ZWIFT_CLICK_MANAGER_H

#include <QObject>
#include <QBluetoothDeviceDiscoveryAgent>
#include <QBluetoothDeviceInfo>
#include <QElapsedTimer>
#include <QList>
#include <QSet>
#include <QString>

class ZwiftClickHub;

/*
 * ZwiftClickManager
 *
 * Owns the connected Zwift Click v2 controllers as a single logical input. It
 * connects a ZwiftClickHub to each shifter, drops the echo of a press (the linked
 * pair reports it on BOTH BLE devices) and a bouncing button, so one physical
 * press counts once and quick presses all count, and maps each button bit to a
 * high-level action signal.
 *
 * The connection is per-workout: the pre-workout sensor screen feeds it the
 * shifters it discovers (connectDevice) or it can scan itself (start), and the
 * workout owns it and frees it on close.
 *
 * Fixed button map (Zwift Click v2, right controller only — see
 * onButtonPressed for the authoritative dispatch):
 *   Y (6)             → shiftUp           B (5)  → shiftDown
 *   A (4)             → radioNext         Z (7)  → radioPrev
 *   right paddle (12) → startPauseWorkout
 *   Left-side inputs (d-pad, navigation, left paddle) are ignored.
 */
class ZwiftClickManager : public QObject
{
    Q_OBJECT
public:
    explicit ZwiftClickManager(QObject *parent = nullptr);

    /// Scan for Click v2 controllers and connect to each as it advertises (used
    /// by the standalone test harness). stop() tears everything down. With
    /// singleDevice, connect only the FIRST matching shifter (its side — left/
    /// right — is logged from the advertised manufacturer data) and stop
    /// discovering, to test whether one link reports every button (the linked
    /// pair may echo both units). Wake the unit you want to target first.
    void start(const QString &nameFilter = QString(), bool singleDevice = false);
    /// Connect a hub to one already-discovered shifter (fed from another screen's
    /// shared BLE scan, so we don't run a second discovery agent).
    void connectDevice(const QBluetoothDeviceInfo &info);
    /// Stop scanning but KEEP the connected hubs (used after the connection is
    /// handed to the workout — no need to keep discovering).
    void stopDiscovery();
    /// Scan again after stopDiscovery() if a controller is still missing.
    void resumeDiscovery();
    bool isDiscovering() const { return m_agent != nullptr; }
    void stop();

    int connectedCount() const;
    /// Which controllers are connected (side byte from the advertisement).
    bool rightConnected() const { return m_connectedSides.contains(kRightSide); }
    bool leftConnected() const  { return m_connectedSides.contains(kLeftSide); }

    static constexpr int kLeftSide  = 8;
    static constexpr int kRightSide = 7;

    /// True if a discovered device looks like a Click/Play shifter (and not the
    /// trainer), so a shared scan can decide which devices to feed us.
    static bool looksLikeShifter(const QBluetoothDeviceInfo &info,
                                 const QString &nameFilter = QString());

signals:
    // Mapped actions (one per physical button press, deduped across devices).
    void shiftUp();
    void shiftDown();
    void difficultyUp();
    void difficultyDown();
    void startPauseWorkout();
    void lap();
    void radioPrev();
    void radioNext();
    void radioVolumeUp();
    void radioVolumeDown();

    // Status / diagnostics.
    void deviceConnected(const QString &name, const QString &address);
    void deviceDisconnected(const QString &address);
    /// A controller connected or dropped; read rightConnected()/leftConnected().
    void connectionChanged();
    void unmappedButton(int bitIndex);

private:
    void onDeviceDiscovered(const QBluetoothDeviceInfo &info);
    void onButtonPressed(const ZwiftClickHub *hub, int bit);
    bool acceptButton(const ZwiftClickHub *hub, int bit);   // false for an echo or a bounce
    void restartDiscovery();      // (re)start the LE scan if not already running

    /// Zwift advertises controllers under company id 0x094A; the payload's first
    /// byte identifies the unit (8 = left/main, 7 = right). Returns -1 if absent.
    static int controllerSide(const QBluetoothDeviceInfo &info);

    QBluetoothDeviceDiscoveryAgent *m_agent = nullptr;
    QString                         m_nameFilter;
    QSet<QString>                   m_knownIds;  // device keys already handled (dedup)
    QList<ZwiftClickHub*>           m_hubs;
    QSet<int>                       m_connectedSides;  // kLeftSide / kRightSide
    bool                            m_scanWanted = false;  // start() called, not stop()
    bool                            m_singleDevice = false;  // connect only one (test)

    QElapsedTimer m_clock;
    qint64        m_lastButtonMs[32];
    const ZwiftClickHub *m_lastButtonHub[32] = {};   // compared only, never followed
    static constexpr qint64 BUTTON_ECHO_MS = 300;     // from the other device
    static constexpr qint64 BUTTON_BOUNCE_MS = 50;    // from the same one, released in between
};

#endif // ZWIFT_CLICK_MANAGER_H
