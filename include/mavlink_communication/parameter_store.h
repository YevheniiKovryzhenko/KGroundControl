#pragma once

#include <QElapsedTimer>
#include <QJsonObject>
#include <QMap>
#include <QObject>
#include <QSet>
#ifndef MAVLINK_USE_MESSAGE_INFO
#define MAVLINK_USE_MESSAGE_INFO
#endif
#include "all/mavlink.h"

// A connection generation identifies the actual device behind a reusable port.
struct ParameterRoute
{
    quint64 port = 0;
    quint64 session = 0;
    bool operator==(const ParameterRoute &) const = default;
};

struct ParameterValue
{
    quint8 type = 0;
    float wire = 0;
    QString text;
};

bool outsideParameterRange(const QJsonObject &metadata, double value);

struct ParameterSnapshot
{
    QMap<QString, ParameterValue> values;
    QHash<QString, QJsonObject> metadata;
    QString status, pending;
    int expected = 0, received = 0;
    bool fetching = false;
    ParameterRoute lastRoute;
};

// Lives on the vehicle worker. Widgets receive implicitly shared snapshots and
// submit requests by queued connection. A system has one list across all links.
class ParameterStore : public QObject
{
    Q_OBJECT
public:
    explicit ParameterStore(QObject *parent);
    void configure(quint8 system, quint8 component, bool autoFetch);
    void observe(ParameterRoute route, const mavlink_message_t &message);
    void setMetadata(quint8 system, const QByteArray &json);
    void tick();

public slots:
    void query(quint8 system);
    void fetch(quint8 system, ParameterRoute route);
    void read(quint8 system, ParameterRoute route, QString name);
    void edit(quint8 system, ParameterRoute route, QString name, QString previous, QString text,
              bool overrideRange = false);
    void clear();
    void disconnectPort(quint64 port);

signals:
    void snapshot(quint8 system, ParameterSnapshot data);
    void systemsChanged(QList<int> systems);
    void cleared();
    void outbound(quint64 port, quint64 session, const QByteArray &bytes);
    void metadataRequested(quint8 system, ParameterRoute route);

private:
    enum class Encoding
    {
        Unknown,
        Bytewise,
        Cast
    };
    struct Transfer
    {
        ParameterSnapshot data;
        QMap<QString, ParameterValue> previous;
        QSet<int> indices;
        qint64 deadline = 0;
        int retries = 0;
        float requested = 0;
        quint8 requestedType = 0;
        bool reading = false;
        bool dirty = false;
    };
    void send(ParameterRoute route, const mavlink_message_t &message);
    void stopDownload(Transfer &transfer, const QString &reason);
    void requestList(quint8 system, Transfer &transfer);
    void publish(quint8 system, Transfer &transfer);
    void setEncoding(quint8 system, Encoding encoding);
    QMap<int, Transfer> systems_;
    QHash<int, Encoding> encodings_;
    bool autoFetch_ = false;
    QHash<quint8, QSet<quint64>> connectedPorts_;
    QElapsedTimer clock_;
    quint8 ourSystem_ = 254, ourComponent_ = 190;
};
