#ifndef FLIGHT_MODE_DISCOVERY_H
#define FLIGHT_MODE_DISCOVERY_H
#include <QObject>
#include <QMap>
#include <QTimer>
#ifndef MAVLINK_USE_MESSAGE_INFO
#define MAVLINK_USE_MESSAGE_INFO
#endif
#include "all/mavlink.h"
// Tracks one autopilot's advertised modes. Discovery is restarted when its link,
// system, component or advertised mode sequence changes.
class FlightModeDiscovery : public QObject
{
    Q_OBJECT
public:
    explicit FlightModeDiscovery(QObject *parent = nullptr);
    void setTarget(const QString &port, quint64 connection, uint8_t system, uint8_t component, bool available);
    void observe(quint64 connection, const mavlink_message_t &message);
    void discover();
    struct Command
    {
        uint16_t id;
        float p1, p2, p3;
    };
    static Command modeCommand(const mavlink_available_modes_t &mode);
    bool canCommand() const { return available_ && vehicle_; }
    bool select(const mavlink_available_modes_t &mode);
    static QString key(const mavlink_available_modes_t &mode);
    static QString name(const mavlink_available_modes_t &mode);
    static QString standardName(uint8_t mode);
    const QMap<int, mavlink_available_modes_t> &modes() const { return modes_; }
    QString status() const { return status_; }
    bool ready() const { return available_ && px4_; }
    bool hasCurrent() const { return haveCurrent_; }
    uint32_t currentCustom() const { return currentCustom_; }
    uint8_t currentStandard() const { return currentStandard_; }
    int expected() const { return expected_; }
signals:
    bool sendCommand(QString port, uint8_t system, uint8_t component, uint16_t command, float p1, float p2,
                     float p3);
    void changed();
    void currentChanged();

private:
    void reset();
    void retryDiscovery();
    bool request(uint32_t message, int index = 0);
    void setDiscoveryStatus(const QString &text);
    QString port_, status_ = "Waiting for PX4 telemetry";
    quint64 connection_ = 0;
    uint8_t system_ = 0, component_ = 0;
    bool vehicle_ = false;
    bool available_ = false, px4_ = false, haveCurrent_ = false;
    uint32_t currentCustom_ = 0;
    uint8_t currentStandard_ = 0, sequence_ = 0;
    int expected_ = 0, retries_ = 0;
    QMap<int, mavlink_available_modes_t> modes_;
    QTimer discoveryTimer_;
};
#endif
