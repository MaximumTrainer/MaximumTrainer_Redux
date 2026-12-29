#ifndef GROUPRIDERSMODEL_H
#define GROUPRIDERSMODEL_H

#include "groupprotocol.h"

#include <QAbstractListModel>

#include <optional>

/// Rows of the group riders column: you first, then the others in join order.
/// Holds each rider's latest telemetry and derives the status shown on the row.
class GroupRidersModel : public QAbstractListModel
{
    Q_OBJECT

public:
    enum class RowState { Connecting, Waiting, OnTarget, OffTarget, Paused, Finished, Stale };

    struct RiderRow {
        QString riderId;
        QString name;
        bool isHost = false;
        bool isYou = false;
        bool isReady = false;
        std::optional<GroupProtocol::RiderTelemetry> telemetry;
        qint64 lastTelemetryLocalMs = 0;
        QString lastChat;
        qint64 lastChatLocalMs = 0;
    };

    static constexpr qint64 kStaleAfterMs = 6000;
    static constexpr qint64 kGoneAfterMs = 20000;   // off the road too, in a group kept together
    /// A paused rider sends far less often (kPausedTelemetryIntervalMs).
    static constexpr qint64 kPausedStaleAfterMs = 25000;
    /// A chat line replaces the rider's detail line this long.
    static constexpr qint64 kChatShownMs = 8000;
    static constexpr int kOnTargetTolerancePercent = 5;
    static constexpr int kBehindThresholdSeconds = 5;

    explicit GroupRidersModel(QObject *parent = nullptr);

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role) const override;

    void setRoster(const QList<GroupProtocol::RosterEntry> &roster, const QString &yourRiderId);
    void updateTelemetry(const GroupProtocol::RiderTelemetry &telemetry, qint64 nowLocalMs);
    /// Your own numbers come from the workout, not the relay.
    void updateOwnTelemetry(const GroupProtocol::RiderTelemetry &telemetry, qint64 nowLocalMs);
    void setChat(const QString &riderId, const QString &text, qint64 nowLocalMs);
    /// The rider's chat line while it is still shown, else empty.
    QString recentChat(const RiderRow &row, qint64 nowLocalMs) const;
    /// Re-evaluates staleness; call about once a second.
    void tick(qint64 nowLocalMs);

    const RiderRow &rowAt(int row) const { return m_rows.at(row); }
    /// The numbers beside the name: "212 / 220 W".
    QString powerText(const RiderRow &row, qint64 nowLocalMs) const;
    RowState stateOf(const RiderRow &row, qint64 nowLocalMs) const;
    /// "105% FTP · 92 rpm · 0:24 behind" style second line.
    QString detailLine(const RiderRow &row, qint64 nowLocalMs) const;

private:
    int rowOf(const QString &riderId) const;
    std::optional<double> ownElapsedSeconds() const;

    QList<RiderRow> m_rows;
    QString m_yourRiderId;
    qint64 m_nowLocalMs = 0;
};

#endif // GROUPRIDERSMODEL_H
