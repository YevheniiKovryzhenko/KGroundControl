#ifndef VEHICLE_REPORTS_H
#define VEHICLE_REPORTS_H

#include <QObject>
#include <QThread>
#include <QMutex>
#include <QVector>
#include <memory>
#ifndef MAVLINK_USE_MESSAGE_INFO
#define MAVLINK_USE_MESSAGE_INFO
#endif
#include "all/mavlink.h"

struct VehicleReport
{
    quint64 id = 0;
    qint64 timestamp = 0;
    quint64 connection = 0, session = 0;
    uint8_t system = 0, component = 0, severity = MAV_SEVERITY_INFO;
    QString category, text;
    uint16_t command = 0;
    uint8_t commandResult = MAV_RESULT_ACCEPTED;
    uint32_t eventId = 0;
    QByteArray arguments;
};

class VehicleReportWorker;
class VehicleReportStore : public QObject
{
    Q_OBJECT
public:
    explicit VehicleReportStore(QObject *parent = nullptr);
    ~VehicleReportStore() override;
    void ingest(quint64 connection, quint64 session, const mavlink_message_t &message, qint64 timestamp);
    void noteCommand(quint64 connection, uint8_t system, uint8_t component, uint16_t command, float p1, float p2, float p3);
    QVector<VehicleReport> snapshot() const;
    void configure(int limit, uint8_t ourSystem, uint8_t ourComponent);
    void clear();
    int limit() const;
    static QString severityName(uint8_t severity);
signals:
    void changed();
    void outbound(quint64 connection, quint64 session, const QByteArray &bytes);
private:
    struct State {
        mutable QMutex mutex;
        QVector<VehicleReport> reports;
        int limit = 1000;
        quint64 epoch = 0, nextId = 1;
    };
    std::shared_ptr<State> state_;
    QThread thread_;
    VehicleReportWorker *worker_ = nullptr;
    friend class VehicleReportWorker;
};

#endif
