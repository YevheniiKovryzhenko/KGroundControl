/****************************************************************************
 *
 *    Copyright (C) 2026  Yevhenii Kovryzhenko. All rights reserved.
 *
 *    This program is free software: you can redistribute it and/or modify
 *    it under the terms of the GNU Affero General Public License as published by
 *    the Free Software Foundation, either version 3 of the License, or
 *    (at your option) any later version.
 *
 *    This program is distributed in the hope that it will be useful,
 *    but WITHOUT ANY WARRANTY; without even the implied warranty of
 *    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *    GNU Affero General Public License Version 3 for more details.
 *
 *    You should have received a copy of the
 *    GNU Affero General Public License Version 3
 *    along with this program.  If not, see <https://www.gnu.org/licenses/>.
 *
 *    1. Redistributions of source code must retain the above copyright
 *       notice, this list of conditions, and the following disclaimer.
 *    2. Redistributions in binary form must reproduce the above copyright
 *       notice, this list of conditions, and the following disclaimer in
 *       the documentation and/or other materials provided with the
 *       distribution.
 *    3. No ownership or credit shall be claimed by anyone not mentioned in
 *       the above copyright statement.
 *    4. Any redistribution or public use of this software, in whole or in part,
 *       whether standalone or as part of a different project, must remain
 *       under the terms of the GNU Affero General Public License Version 3,
 *       and all distributions in binary form must be accompanied by a copy of
 *       the source code, as stated in the GNU Affero General Public License.
 *
 ****************************************************************************/

#include "mavlink_communication/parameter_store.h"
#include "mavlink_communication/flight_mode_discovery.h"
#include "mavlink_communication/vehicle_reports.h"
#include <QDateTime>
#include <QMutexLocker>
#include <QTimer>
#include <QtEndian>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QUrl>
#include <QTextDocumentFragment>
#include <QSet>
#include <QMap>
#include <algorithm>
#include <cstring>
#include <lzma.h>
#include "parse/parser.h"
#include "parse/health_and_arming_checks.h"

namespace
{
constexpr int MaxFile = 2 * 1024 * 1024, MaxJson = 8 * 1024 * 1024;
QString textField(const char *data, size_t size)
{
    return QString::fromUtf8(data, std::find(data, data + size, '\0') - data);
}
uint32_t metadataCrc(const QByteArray &data)
{
    uint32_t crc = 0;
    for (unsigned char byte : data) {
        crc ^= byte;
        for (int bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320u : 0);
    }
    return crc;
}
QString resultName(uint8_t result)
{
    switch (result) {
    case MAV_RESULT_ACCEPTED:
        return "accepted";
    case MAV_RESULT_TEMPORARILY_REJECTED:
        return "temporarily rejected";
    case MAV_RESULT_DENIED:
        return "denied";
    case MAV_RESULT_UNSUPPORTED:
        return "unsupported";
    case MAV_RESULT_FAILED:
        return "failed";
    case MAV_RESULT_IN_PROGRESS:
        return "in progress";
    case MAV_RESULT_CANCELLED:
        return "cancelled";
    default:
        return QString("result %1").arg(result);
    }
}
QString commandName(uint16_t command)
{
    switch (command) {
    case MAV_CMD_COMPONENT_ARM_DISARM:
        return "Arm/disarm";
    case MAV_CMD_DO_SET_MODE:
    case MAV_CMD_DO_SET_STANDARD_MODE:
        return "Flight mode change";
    case MAV_CMD_NAV_TAKEOFF:
        return "Takeoff";
    case MAV_CMD_NAV_LAND:
        return "Land";
    case MAV_CMD_NAV_RETURN_TO_LAUNCH:
        return "Return";
    case MAV_CMD_MISSION_START:
        return "Mission start";
    default:
        return QString("Command %1").arg(command);
    }
}
QString sensorNames(uint64_t bits)
{
    const QStringList names{"Gyroscope",
                            "Accelerometer",
                            "Magnetometer",
                            "Absolute pressure",
                            "Differential pressure",
                            "GPS",
                            "Optical flow",
                            "Vision position",
                            "Laser position",
                            "External ground truth",
                            "Angular rate control",
                            "Attitude control",
                            "Yaw position control",
                            "Altitude control",
                            "Position control",
                            "Motor outputs",
                            "RC receiver",
                            "Second gyroscope",
                            "Second accelerometer",
                            "Second magnetometer",
                            "Geofence",
                            "AHRS",
                            "Terrain",
                            "Reverse motor",
                            "Logging",
                            "Battery",
                            "Proximity",
                            "Satellite communication",
                            "Pre-arm checks",
                            "Obstacle avoidance",
                            "Propulsion",
                            "Extension flags"};
    QStringList result;
    for (int bit = 0; bit < 64; ++bit)
        if (bits & (uint64_t(1) << bit))
            result << (bit < names.size() ? names[bit] : QString("Health flag %1").arg(bit));
    return result.join(", ");
}
} // namespace

class VehicleReportWorker : public QObject
{
public:
    VehicleReportWorker(VehicleReportStore *owner, std::shared_ptr<VehicleReportStore::State> state)
        : owner_(owner), state_(std::move(state))
    {
    }
    ParameterStore *parameters = new ParameterStore(this);
    uint8_t ourSystem = 254, ourComponent = 190;
    struct Partial
    {
        QMap<int, QByteArray> chunks;
        int last = -1;
        qint64 time = 0;
        uint8_t severity = 6;
    };
    struct Endpoint
    {
        quint64 connection = 0, session = 0;
        uint8_t system = 0, component = 0;
        qint64 touched = 0, metadataRequested = 0, deadline = 0;
        bool metadataAttempted = false, general = true, waitingMetadata = false, metadataFallback = false,
             ftpOpen = false;
        uint16_t ftpSequence = 0, requestSequence = 0;
        uint8_t ftpSession = 0, opcode = 0;
        int attempts = 0;
        uint32_t crc = 0, fileSize = 0;
        QByteArray file, request;
        QString uri, fallback;
        QString parameterUri;
        uint32_t parameterCrc = 0;
        bool parameterWanted = false, readingParameters = false, downloading = false;
        std::unique_ptr<events::parser::Parser> parser;
        events::HealthAndArmingChecks checks;
        QSet<QString> activeChecks;
        QMap<int, Partial> texts;
        QSet<uint16_t> seenEvents;
        QVector<uint16_t> eventOrder;
        QVector<QPair<mavlink_event_t, qint64>> pendingEvents;
        bool eventSequenceKnown = false;
        uint16_t latestEvent = 0;
        QSet<uint16_t> missingEvents;
        qint64 nextEventRequest = 0, metadataSince = 0;
        int eventRetries = 0;
        bool sensorsKnown = false;
        uint64_t failedSensors = 0;
        QMap<int, QPair<uint8_t, uint32_t>> batteries;
        int systemState = -1, armed = -1;
        QMap<int, mavlink_available_modes_t> modes;
        uint8_t modeSequence = 0, modeCount = 0;
        QMap<int, QList<QPair<qint64, QString>>> commands;
        QSet<int> ambiguousCommands;
    };
    QHash<QString, std::shared_ptr<Endpoint>> endpoints;

    // A component serves both event and parameter definitions over one MAVFTP
    // session. Finish the current read before starting another on that link.
    void requestParameters(quint8 system, ParameterRoute route)
    {
        auto &e = endpointFor(route.port, route.session, system, MAV_COMP_ID_AUTOPILOT1);
        if (e.readingParameters)
            return;
        e.parameterWanted = true;
        if (!e.downloading && !e.waitingMetadata && e.parameterUri.isEmpty())
            requestMetadata(e);
    }

    void cancelParameters()
    {
        for (const auto &pointer : endpoints) {
            auto &e = *pointer;
            e.parameterWanted = false;
            if (!e.readingParameters)
                continue;
            if (e.ftpOpen)
                ftp(e, 1);
            e.deadline = 0;
            e.readingParameters = e.downloading = false;
            e.file.clear();
        }
    }

    void start()
    {
        timer_ = new QTimer(this);
        timer_->setInterval(250);
        connect(timer_, &QTimer::timeout, this, [this]() { tick(); });
        timer_->start();
    }
    void notify()
    {
        if (notificationPending_)
            return;
        notificationPending_ = true;
        QTimer::singleShot(50, this, [this]() {
            notificationPending_ = false;
            QMetaObject::invokeMethod(owner_, [owner = owner_]() { emit owner->changed(); }, Qt::QueuedConnection);
        });
    }
    void append(const Endpoint &e, qint64 timestamp, uint8_t severity, const QString &category,
                const QString &text, uint32_t event = 0, QByteArray arguments = {}, uint16_t command = 0,
                uint8_t result = MAV_RESULT_ACCEPTED)
    {
        if (text.trimmed().isEmpty())
            return;
        {
            QMutexLocker lock(&state_->mutex);
            if (epoch_ != state_->epoch)
                return;
            VehicleReport report;
            report.id = state_->nextId++;
            report.timestamp = timestamp;
            report.connection = e.connection;
            report.session = e.session;
            report.system = e.system;
            report.component = e.component;
            report.severity = std::min<uint8_t>(severity, 7);
            report.category = category;
            report.text = text.left(4096);
            report.eventId = event;
            report.arguments = arguments;
            report.command = command;
            report.commandResult = result;
            const auto position =
                std::upper_bound(state_->reports.begin(), state_->reports.end(), timestamp,
                                 [](qint64 time, const VehicleReport &item) { return time < item.timestamp; });
            state_->reports.insert(position, report);
            if (state_->reports.size() > state_->limit)
                state_->reports.remove(0, state_->reports.size() - state_->limit);
        }
        notify();
    }
    void send(const Endpoint &e, const mavlink_message_t &message)
    {
        uint8_t bytes[MAVLINK_MAX_PACKET_LEN];
        const int len = mavlink_msg_to_send_buffer(bytes, &message);
        const QByteArray copy(reinterpret_cast<const char *>(bytes), len);
        emit owner_->outbound(e.connection, e.session, copy);
    }
    void requestMetadata(Endpoint &e)
    {
        e.metadataAttempted = true;
        e.metadataRequested = QDateTime::currentMSecsSinceEpoch();
        e.waitingMetadata = true;
        e.metadataFallback = false;
        mavlink_message_t message{};
        mavlink_msg_command_long_pack_chan(ourSystem, ourComponent, MAVLINK_COMM_3, &message, e.system,
                                           e.component, MAV_CMD_REQUEST_MESSAGE, 0,
                                           MAVLINK_MSG_ID_COMPONENT_METADATA, 0, 0, 0, 0, 0, 0);
        send(e, message);
    }
    void requestEvents(Endpoint &e)
    {
        if (e.missingEvents.isEmpty())
            return;
        const uint16_t first = *e.missingEvents.cbegin();
        uint16_t last = first;
        for (int count = 1; count < 32 && e.missingEvents.contains(uint16_t(last + 1)); ++count)
            ++last;
        mavlink_message_t request{};
        mavlink_msg_request_event_pack_chan(ourSystem, ourComponent, MAVLINK_COMM_3, &request, e.system,
                                            e.component, first, last);
        send(e, request);
        e.nextEventRequest = QDateTime::currentMSecsSinceEpoch() + 250;
    }
    void noteSequence(Endpoint &e, uint16_t sequence, bool includesCurrent, qint64 timestamp)
    {
        if (!e.eventSequenceKnown) {
            e.eventSequenceKnown = true;
            e.latestEvent = sequence;
            return;
        }
        const int gap = int16_t(uint16_t(sequence - e.latestEvent));
        if (gap <= 0)
            return;
        const int missing = gap - (includesCurrent ? 0 : 1);
        if (missing > 256)
            append(e, timestamp, MAV_SEVERITY_WARNING, "Event stream",
                   QString("%1 vehicle events were missed").arg(missing));
        else
            for (int offset = 1; offset <= missing && e.missingEvents.size() < 256; ++offset)
                e.missingEvents.insert(uint16_t(e.latestEvent + offset));
        e.latestEvent = sequence;
        if (missing > 0 && !e.missingEvents.isEmpty()) {
            e.eventRetries = 0;
            requestEvents(e);
        }
    }
    // MAVFTP replies use the request sequence plus one. Retries reuse the
    // serialized request so a delayed response still matches its offset.
    void ftp(Endpoint &e, uint8_t opcode, const QByteArray &data = {}, uint32_t offset = 0)
    {
        QByteArray payload(251, '\0');
        e.ftpSequence += 2;
        e.requestSequence = e.ftpSequence;
        qToLittleEndian<uint16_t>(e.requestSequence, reinterpret_cast<uchar *>(payload.data()));
        payload[2] = e.ftpSession;
        payload[3] = opcode;
        payload[4] = opcode == 5 ? char(239) : char(data.size());
        qToLittleEndian<uint32_t>(offset, reinterpret_cast<uchar *>(payload.data() + 8));
        if (!data.isEmpty())
            std::memcpy(payload.data() + 12, data.constData(), std::min(data.size(), qsizetype(239)));
        mavlink_message_t message{};
        mavlink_msg_file_transfer_protocol_pack_chan(ourSystem, ourComponent, MAVLINK_COMM_3, &message, 0,
                                                     e.system, e.component,
                                                     reinterpret_cast<const uint8_t *>(payload.constData()));
        e.opcode = opcode;
        e.attempts = 0;
        e.deadline = QDateTime::currentMSecsSinceEpoch() + 750;
        uint8_t bytes[MAVLINK_MAX_PACKET_LEN];
        const int len = mavlink_msg_to_send_buffer(bytes, &message);
        e.request = QByteArray(reinterpret_cast<const char *>(bytes), len);
        send(e, message);
        if (opcode == 1)
            e.ftpOpen = false;
    }
    void fail(Endpoint &e, const QString &reason)
    {
        if (e.ftpOpen)
            ftp(e, 1);
        e.deadline = 0;
        e.waitingMetadata = false;
        e.file.clear();
        e.downloading = false;
        if (e.readingParameters) {
            e.readingParameters = false;
            return; // The browser can still group by parameter prefix.
        }
        if (e.general)
            e.parameterWanted = false;
        if (!e.general && !e.fallback.isEmpty()) {
            const QString fallback = e.fallback;
            e.fallback.clear();
            fetch(e, fallback, e.crc, false);
            return;
        }
        append(e, QDateTime::currentMSecsSinceEpoch(), MAV_SEVERITY_WARNING, "Metadata",
               "Readable event metadata unavailable: " + reason);
    }
    void fetch(Endpoint &e, const QString &uri, uint32_t crc, bool general)
    {
        e.downloading = true;
        e.uri = uri;
        e.crc = crc;
        e.general = general;
        e.file.clear();
        e.waitingMetadata = false;
        if (uri.startsWith("mftp://")) {
            const QByteArray path = uri.mid(7).toUtf8();
            if (path.isEmpty() || path.size() > 238 || path.contains('\0') || path.contains("..")) {
                fail(e, "invalid metadata path");
                return;
            }
            ftp(e, 4, path + '\0');
        } else if (QUrl(uri).scheme() == "https" || QUrl(uri).scheme() == "http") {
            if (!network_)
                network_ = new QNetworkAccessManager(this);
            QNetworkRequest request{QUrl(uri)};
            request.setTransferTimeout(5000);
            request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                                 QNetworkRequest::NoLessSafeRedirectPolicy);
            auto *reply = network_->get(request);
            const QString id = endpointKey(e);
            auto body = std::make_shared<QByteArray>();
            connect(reply, &QIODevice::readyRead, reply, [reply, body]() {
                body->append(reply->readAll());
                if (body->size() > MaxFile)
                    reply->abort();
            });
            const qint64 metadataSince = e.metadataSince;
            connect(reply, &QNetworkReply::finished, this, [this, reply, body, id, uri, crc, metadataSince]() {
                body->append(reply->readAll());
                if (endpoints.contains(id)) {
                    auto &endpoint = *endpoints[id];
                    if (endpoint.uri == uri && endpoint.crc == crc && endpoint.metadataSince == metadataSince) {
                        try {
                            if (reply->error() == QNetworkReply::NoError && body->size() <= MaxFile)
                                complete(endpoint, *body);
                            else
                                fail(endpoint, "metadata download failed");
                        }
                        catch (const std::exception &) {
                            fail(endpoint, "invalid event definitions");
                        }
                    }
                }
                reply->deleteLater();
            });
        } else
            fail(e, "unsupported metadata URI");
    }
    QString endpointKey(const Endpoint &e) const
    {
        return QString::number(e.connection) + "/" + QString::number(e.session) + "/" + QString::number(e.system) +
               "/" + QString::number(e.component);
    }
    void complete(Endpoint &e, const QByteArray &raw)
    {
        e.deadline = 0;
        QByteArray json = raw;
        if (raw.startsWith(QByteArray::fromHex("fd377a585a00"))) {
            json.resize(MaxJson);
            uint64_t memory = 128 * 1024 * 1024;
            size_t input = 0, output = 0;
            const auto result = lzma_stream_buffer_decode(
                &memory, 0, nullptr, reinterpret_cast<const uint8_t *>(raw.constData()), &input, raw.size(),
                reinterpret_cast<uint8_t *>(json.data()), &output, json.size());
            if (result != LZMA_OK || input != size_t(raw.size())) {
                fail(e, "invalid or oversized compressed metadata");
                return;
            }
            json.resize(output);
        }
        if (json.size() > MaxJson || (e.crc && metadataCrc(raw) != e.crc && metadataCrc(json) != e.crc)) {
            fail(e, "metadata checksum mismatch");
            return;
        }
        e.downloading = false;
        if (e.readingParameters) {
            e.readingParameters = false;
            parameters->setMetadata(e.system, json);
            return;
        }
        if (e.general) {
            const auto object = QJsonDocument::fromJson(json).object();
            QJsonObject events;
            for (const auto &entry : object.value("metadataTypes").toArray()) {
                const auto type = entry.toObject();
                if (type["type"].toInt() == 1) {
                    const auto uri = type["uri"].toString();
                    if (uri.startsWith("mftp://")) {
                        e.parameterUri = uri;
                        e.parameterCrc = uint32_t(type["fileCrc"].toDouble());
                    }
                }
                if (type["type"].toInt() == 4)
                    events = type;
            }
            if (e.parameterUri.isEmpty())
                e.parameterWanted = false;
            if (e.pendingEvents.isEmpty()) {
                e.metadataAttempted = bool(e.parser);
                return;
            }
            if (events.isEmpty()) {
                fail(e, "vehicle provided no event definitions");
                return;
            }
            e.fallback = events["uriFallback"].toString();
            fetch(e, events["uri"].toString(), uint32_t(events["fileCrc"].toDouble()), false);
            return;
        }
        auto parser = std::make_unique<events::parser::Parser>();
        parser->setProfile("normal");
        if (!parser->loadDefinitions(json.toStdString())) {
            fail(e, "invalid event definitions");
            return;
        }
        e.parser = std::move(parser);
        e.fallback.clear();
        // Replay health checks first so retained events include the resolved checks.
        const auto pending = std::move(e.pendingEvents);
        e.pendingEvents.clear();
        for (const auto &event : pending)
            parseEvent(e, event.first, event.second, true);
        {
            QMutexLocker lock(&state_->mutex);
            for (auto &report : state_->reports)
                if (report.connection == e.connection && report.session == e.session &&
                    report.system == e.system && report.component == e.component && report.eventId &&
                    report.timestamp >= e.metadataSince) {
                    events::EventType event;
                    event.id = report.eventId;
                    event.log_levels = report.severity;
                    std::memset(event.arguments, 0, sizeof(event.arguments));
                    std::memcpy(event.arguments, report.arguments.constData(),
                                std::min(size_t(report.arguments.size()), sizeof(event.arguments)));
                    if (const auto parsed = e.parser->parse(event)) {
                        report.text = eventText(*parsed, &e).left(4096);
                        report.eventId = 0;
                        report.arguments.clear();
                    }
                }
        }
        notify();
    }
    QString eventText(const events::parser::ParsedEvent &parsed, const Endpoint *endpoint = nullptr)
    {
        QString text = QTextDocumentFragment::fromHtml(QString::fromStdString(parsed.message())).toPlainText();
        if (endpoint && parsed.type() == "append_health_and_arming_messages" &&
            !endpoint->activeChecks.isEmpty()) {
            QStringList checks(endpoint->activeChecks.begin(), endpoint->activeChecks.end());
            checks.sort();
            text += "\nActive vehicle health/arming reports:\n" + checks.join('\n');
        }
        return text;
    }
    void parseEvent(Endpoint &e, const mavlink_event_t &event, qint64 timestamp, bool replay = false)
    {
        const uint8_t severity = event.log_levels & 15;
        if (e.parser) {
            if (auto parsed = e.parser->parse(events::EventType(event))) {
                if (e.checks.handleEvent(*parsed)) {
                    QSet<QString> current;
                    for (const auto &check : e.checks.results().checks()) {
                        const QString message =
                            QTextDocumentFragment::fromHtml(QString::fromStdString(check.message)).toPlainText();
                        current.insert(message);
                        if (!e.activeChecks.contains(message))
                            append(e, timestamp, std::min<uint8_t>(check.log_levels & 15, MAV_SEVERITY_WARNING),
                                   "Health / arming", message);
                    }
                    for (const QString &resolved : e.activeChecks)
                        if (!current.contains(resolved))
                            append(e, timestamp, MAV_SEVERITY_INFO, "Health / arming", "Resolved: " + resolved);
                    e.activeChecks = current;
                }
                if (severity < 8 && parsed->group() != "health" && parsed->group() != "arming_check" && !replay)
                    append(e, timestamp, severity, "Event", eventText(*parsed, &e));
                return;
            }
        }
        if (!replay) {
            if (e.pendingEvents.size() >= 256)
                e.pendingEvents.removeFirst();
            e.pendingEvents.append({event, timestamp});
            if (severity < 8)
                append(e, timestamp, severity, "Event",
                       QString("Event %1 (definitions pending), arguments: %2")
                           .arg(event.id)
                           .arg(QString::fromLatin1(
                               QByteArray(reinterpret_cast<const char *>(event.arguments), sizeof(event.arguments))
                                   .toHex(' '))),
                       event.id,
                       QByteArray(reinterpret_cast<const char *>(event.arguments), sizeof(event.arguments)));
            if (!e.metadataAttempted && !e.downloading)
                requestMetadata(e);
        }
    }
    Endpoint &endpointFor(quint64 connection, quint64 session, quint8 system, quint8 component)
    {
        const QString id = QString::number(connection) + "/" + QString::number(session) + "/" +
                           QString::number(system) + "/" + QString::number(component);
        if (!endpoints.contains(id)) {
            if (endpoints.size() >= 128) {
                auto oldest = endpoints.begin();
                for (auto it = endpoints.begin(); it != endpoints.end(); ++it)
                    if (it.value()->touched < oldest.value()->touched)
                        oldest = it;
                endpoints.erase(oldest);
            }
            auto endpoint = std::make_shared<Endpoint>();
            endpoint->connection = connection;
            endpoint->session = session;
            endpoint->system = system;
            endpoint->component = component;
            endpoints.insert(id, endpoint);
        }
        auto &e = *endpoints[id];
        e.touched = QDateTime::currentMSecsSinceEpoch();
        return e;
    }

    // Parameters have their own lifetime. Clearing report history must not
    // discard a parameter response already in the worker queue.
    void process(quint64 connection, quint64 session, const mavlink_message_t &message, qint64 timestamp,
                 quint64 epoch)
    {
        parameters->observe({connection, session}, message);
        if (message.msgid == MAVLINK_MSG_ID_PARAM_VALUE || message.msgid == MAVLINK_MSG_ID_AUTOPILOT_VERSION)
            return;
        {
            QMutexLocker lock(&state_->mutex);
            if (epoch != state_->epoch)
                return;
        }
        if (epoch_ != epoch) {
            for (const auto &e : endpoints) {
                e->texts.clear();
                e->pendingEvents.clear();
            }
            epoch_ = epoch;
        }
        auto &e = endpointFor(connection, session, message.sysid, message.compid);
        switch (message.msgid) {
        case MAVLINK_MSG_ID_AVAILABLE_MODES: {
            mavlink_available_modes_t mode{};
            mavlink_msg_available_modes_decode(&message, &mode);
            if (mode.mode_index && mode.mode_index <= mode.number_modes) {
                if (e.modeCount != mode.number_modes || (mode.seq && e.modeSequence && mode.seq != e.modeSequence))
                    e.modes.clear();
                e.modeCount = mode.number_modes;
                if (mode.seq)
                    e.modeSequence = mode.seq;
                e.modes[mode.mode_index] = mode;
            }
            break;
        }
        case MAVLINK_MSG_ID_AVAILABLE_MODES_MONITOR: {
            mavlink_available_modes_monitor_t monitor{};
            mavlink_msg_available_modes_monitor_decode(&message, &monitor);
            if (monitor.seq && monitor.seq != e.modeSequence) {
                e.modes.clear();
                e.modeSequence = monitor.seq;
            }
            break;
        }
        case MAVLINK_MSG_ID_STATUSTEXT: {
            mavlink_statustext_t text{};
            mavlink_msg_statustext_decode(&message, &text);
            const QByteArray chunk(text.text, std::find(std::begin(text.text), std::end(text.text), '\0') -
                                                  std::begin(text.text));
            if (!text.id) {
                append(e, timestamp, text.severity, "Vehicle", QString::fromUtf8(chunk));
                break;
            }
            if (e.texts.size() >= 128 && !e.texts.contains(text.id))
                e.texts.erase(e.texts.begin());
            auto &partial = e.texts[text.id];
            if (!partial.time)
                partial.time = timestamp;
            partial.severity = text.severity;
            partial.chunks[text.chunk_seq] = chunk;
            if (chunk.size() < 50)
                partial.last = text.chunk_seq;
            if (partial.last >= 0) {
                QByteArray complete;
                bool all = true;
                for (int index = 0; index <= partial.last; ++index) {
                    if (!partial.chunks.contains(index)) {
                        all = false;
                        break;
                    }
                    complete += partial.chunks[index];
                }
                if (all) {
                    append(e, partial.time, partial.severity, "Vehicle", QString::fromUtf8(complete));
                    e.texts.remove(text.id);
                }
            }
            break;
        }
        case MAVLINK_MSG_ID_EVENT: {
            mavlink_event_t event{};
            mavlink_msg_event_decode(&message, &event);
            if (e.seenEvents.contains(event.sequence))
                break;
            if (e.eventSequenceKnown && int16_t(uint16_t(event.sequence - e.latestEvent)) <= 0 &&
                !e.missingEvents.contains(event.sequence))
                break;
            noteSequence(e, event.sequence, false, timestamp);
            if (e.missingEvents.remove(event.sequence))
                e.eventRetries = 0;
            e.seenEvents.insert(event.sequence);
            e.eventOrder.append(event.sequence);
            if (e.eventOrder.size() > 256)
                e.seenEvents.remove(e.eventOrder.takeFirst());
            if ((!event.destination_system || event.destination_system == ourSystem) &&
                (!event.destination_component || event.destination_component == ourComponent))
                parseEvent(e, event, timestamp);
            break;
        }
        case MAVLINK_MSG_ID_CURRENT_EVENT_SEQUENCE: {
            mavlink_current_event_sequence_t sequence{};
            mavlink_msg_current_event_sequence_decode(&message, &sequence);
            if (sequence.flags & MAV_EVENT_CURRENT_SEQUENCE_FLAGS_RESET) {
                e.seenEvents.clear();
                e.eventOrder.clear();
                e.checks.reset();
                e.activeChecks.clear();
                e.missingEvents.clear();
                e.downloading = e.readingParameters = e.parameterWanted = false;
                e.parameterUri.clear();
                e.eventSequenceKnown = false;
                e.parser.reset();
                e.metadataAttempted = false;
                e.pendingEvents.clear();
                e.metadataSince = timestamp;
                if (e.ftpOpen)
                    ftp(e, 1);
                e.deadline = 0;
                e.waitingMetadata = false;
            }
            noteSequence(e, sequence.sequence, true, timestamp);
            break;
        }
        case MAVLINK_MSG_ID_RESPONSE_EVENT_ERROR: {
            mavlink_response_event_error_t error{};
            mavlink_msg_response_event_error_decode(&message, &error);
            if (error.target_system == ourSystem &&
                (!error.target_component || error.target_component == ourComponent) &&
                e.missingEvents.remove(error.sequence))
                append(e, timestamp, MAV_SEVERITY_WARNING, "Event stream",
                       QString("Vehicle could not resend event %1 (reason %2)")
                           .arg(error.sequence)
                           .arg(error.reason));
            break;
        }
        case MAVLINK_MSG_ID_COMPONENT_METADATA: {
            mavlink_component_metadata_t meta{};
            mavlink_msg_component_metadata_decode(&message, &meta);
            if (e.waitingMetadata)
                fetch(e, textField(meta.uri, sizeof(meta.uri)), meta.file_crc, true);
            break;
        }
        case MAVLINK_MSG_ID_COMPONENT_INFORMATION: {
            mavlink_component_information_t meta{};
            mavlink_msg_component_information_decode(&message, &meta);
            if (e.waitingMetadata)
                fetch(e, textField(meta.general_metadata_uri, sizeof(meta.general_metadata_uri)),
                      meta.general_metadata_file_crc, true);
            break;
        }
        case MAVLINK_MSG_ID_FILE_TRANSFER_PROTOCOL: {
            mavlink_file_transfer_protocol_t ftpMessage{};
            mavlink_msg_file_transfer_protocol_decode(&message, &ftpMessage);
            const auto *p = ftpMessage.payload;
            if (!e.deadline || ftpMessage.target_system != ourSystem ||
                (ftpMessage.target_component && ftpMessage.target_component != ourComponent) ||
                qFromLittleEndian<uint16_t>(p) != uint16_t(e.requestSequence + 1) || p[5] != e.opcode ||
                p[4] > 239)
                break;
            if (p[3] == 129) {
                fail(e, QString("MAVFTP error %1").arg(p[12]));
                break;
            }
            if (p[3] != 128)
                break;
            if (e.opcode == 4) {
                if (p[4] < 4) {
                    fail(e, "invalid MAVFTP open response");
                    break;
                }
                e.ftpSession = p[2];
                e.fileSize = qFromLittleEndian<uint32_t>(p + 12);
                e.ftpOpen = true;
                if (!e.fileSize || e.fileSize > MaxFile) {
                    fail(e, "metadata file exceeds size limit");
                    break;
                }
                ftp(e, 5, {}, 0);
            } else if (e.opcode == 5) {
                if (p[2] != e.ftpSession || qFromLittleEndian<uint32_t>(p + 8) != uint32_t(e.file.size()) ||
                    !p[4] || e.file.size() + p[4] > e.fileSize) {
                    fail(e, "invalid MAVFTP read response");
                    break;
                }
                e.file.append(reinterpret_cast<const char *>(p + 12), p[4]);
                if (e.file.size() == e.fileSize) {
                    const QByteArray data = std::move(e.file);
                    ftp(e, 1);
                    e.deadline = 0;
                    complete(e, data);
                } else
                    ftp(e, 5, {}, e.file.size());
            }
            break;
        }
        case MAVLINK_MSG_ID_COMMAND_ACK: {
            mavlink_command_ack_t ack{};
            mavlink_msg_command_ack_decode(&message, &ack);
            if (ack.command == MAV_CMD_REQUEST_MESSAGE)
                break;
            if ((ack.target_system && ack.target_system != ourSystem) ||
                (ack.target_component && ack.target_component != ourComponent))
                break;
            auto &pending = e.commands[ack.command];
            const qint64 now = QDateTime::currentMSecsSinceEpoch();
            while (!pending.isEmpty() && now - pending.first().first > 30000)
                pending.removeFirst();
            const QString action = pending.size() == 1 && !e.ambiguousCommands.contains(ack.command)
                                       ? pending.first().second
                                       : QString();
            QString text = action.isEmpty() ? commandName(ack.command) + ": " + resultName(ack.result)
                                            : action + (ack.result == MAV_RESULT_IN_PROGRESS
                                                            ? " is in progress"
                                                            : " has been " + resultName(ack.result));
            if (ack.result != MAV_RESULT_IN_PROGRESS && !pending.isEmpty())
                pending.removeFirst();
            if (pending.isEmpty())
                e.ambiguousCommands.remove(ack.command);
            if (ack.result == MAV_RESULT_IN_PROGRESS && ack.progress != 255)
                text += QString(" (%1%)").arg(ack.progress);
            if (ack.result_param2)
                text += QString("; vehicle detail %1").arg(ack.result_param2);
            append(e, timestamp,
                   ack.result == MAV_RESULT_ACCEPTED || ack.result == MAV_RESULT_IN_PROGRESS
                       ? MAV_SEVERITY_INFO
                       : MAV_SEVERITY_WARNING,
                   "Command", text, 0, {}, ack.command, ack.result);
            break;
        }
        case MAVLINK_MSG_ID_SYS_STATUS: {
            mavlink_sys_status_t status{};
            mavlink_msg_sys_status_decode(&message, &status);
            uint64_t present = status.onboard_control_sensors_present,
                     enabled = status.onboard_control_sensors_enabled,
                     healthy = status.onboard_control_sensors_health;
#if MAVLINK_MSG_ID_SYS_STATUS_LEN > 31
            present |= uint64_t(status.onboard_control_sensors_present_extended) << 32;
            enabled |= uint64_t(status.onboard_control_sensors_enabled_extended) << 32;
            healthy |= uint64_t(status.onboard_control_sensors_health_extended) << 32;
#endif
            const uint64_t failed = present & enabled & ~healthy & ~(uint64_t(1) << 31);
            if (failed & ~e.failedSensors)
                append(e, timestamp, MAV_SEVERITY_ERROR, "Sensor health",
                       "Unhealthy: " + sensorNames(failed & ~e.failedSensors));
            if (e.sensorsKnown && (e.failedSensors & ~failed))
                append(e, timestamp, MAV_SEVERITY_INFO, "Sensor health",
                       "Recovered or disabled: " + sensorNames(e.failedSensors & ~failed));
            e.sensorsKnown = true;
            e.failedSensors = failed;
            break;
        }
        case MAVLINK_MSG_ID_BATTERY_STATUS: {
            mavlink_battery_status_t battery{};
            mavlink_msg_battery_status_decode(&message, &battery);
            const QPair<uint8_t, uint32_t> state{uint8_t(battery.charge_state), uint32_t(battery.fault_bitmask)};
            if (e.batteries.contains(battery.id) && e.batteries[battery.id] == state)
                break;
            const bool known = e.batteries.contains(battery.id);
            e.batteries[battery.id] = state;
            if (battery.charge_state == MAV_BATTERY_CHARGE_STATE_UNDEFINED && !battery.fault_bitmask)
                break;
            if (battery.charge_state == MAV_BATTERY_CHARGE_STATE_OK && !known && !battery.fault_bitmask)
                break;
            QString stateName;
            uint8_t severity = MAV_SEVERITY_WARNING;
            switch (battery.charge_state) {
            case MAV_BATTERY_CHARGE_STATE_OK:
                stateName = "normal";
                severity = MAV_SEVERITY_INFO;
                break;
            case MAV_BATTERY_CHARGE_STATE_LOW:
                stateName = "low";
                break;
            case MAV_BATTERY_CHARGE_STATE_CRITICAL:
                stateName = "critical";
                severity = MAV_SEVERITY_CRITICAL;
                break;
            case MAV_BATTERY_CHARGE_STATE_EMERGENCY:
                stateName = "emergency";
                severity = MAV_SEVERITY_EMERGENCY;
                break;
            case MAV_BATTERY_CHARGE_STATE_FAILED:
                stateName = "failed";
                severity = MAV_SEVERITY_ERROR;
                break;
            case MAV_BATTERY_CHARGE_STATE_UNHEALTHY:
                stateName = "unhealthy";
                severity = MAV_SEVERITY_ERROR;
                break;
            case MAV_BATTERY_CHARGE_STATE_CHARGING:
                stateName = "charging";
                severity = MAV_SEVERITY_INFO;
                break;
            default:
                stateName = QString("state %1").arg(battery.charge_state);
                break;
            }
            QString text = QString("Battery %1: %2").arg(battery.id).arg(stateName);
            if (battery.battery_remaining >= 0)
                text += QString(" (%1% remaining)").arg(battery.battery_remaining);
            if (battery.fault_bitmask)
                text += QString("; reported fault flags 0x%1").arg(battery.fault_bitmask, 0, 16);
            if (battery.fault_bitmask)
                severity = std::min<uint8_t>(severity, MAV_SEVERITY_WARNING);
            append(e, timestamp, severity, "Battery", text);
            break;
        }
        case MAVLINK_MSG_ID_HEARTBEAT: {
            mavlink_heartbeat_t heartbeat{};
            mavlink_msg_heartbeat_decode(&message, &heartbeat);
            if (heartbeat.autopilot == MAV_AUTOPILOT_INVALID || heartbeat.type == MAV_TYPE_GCS)
                break;
            const bool armed = heartbeat.base_mode & MAV_MODE_FLAG_SAFETY_ARMED;
            if (e.armed != int(armed)) {
                append(e, timestamp, MAV_SEVERITY_INFO, "Vehicle state",
                       armed ? "Vehicle armed" : "Vehicle disarmed");
                e.armed = armed;
            }
            if (e.systemState != heartbeat.system_status) {
                if (heartbeat.system_status == MAV_STATE_CRITICAL ||
                    heartbeat.system_status == MAV_STATE_EMERGENCY ||
                    heartbeat.system_status == MAV_STATE_FLIGHT_TERMINATION)
                    append(e, timestamp,
                           heartbeat.system_status == MAV_STATE_CRITICAL ? MAV_SEVERITY_CRITICAL
                                                                         : MAV_SEVERITY_EMERGENCY,
                           "Vehicle state",
                           QString("Vehicle reports %1")
                               .arg(heartbeat.system_status == MAV_STATE_CRITICAL    ? "critical state"
                                    : heartbeat.system_status == MAV_STATE_EMERGENCY ? "emergency state"
                                                                                     : "flight termination"));
                e.systemState = heartbeat.system_status;
            }
            break;
        }
        default:
            break;
        }
    }
    void tick()
    {
        parameters->tick();
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        for (const auto &pointer : endpoints) {
            auto &e = *pointer;
            if (!e.downloading && !e.waitingMetadata) {
                if (!e.metadataAttempted && !e.pendingEvents.isEmpty())
                    requestMetadata(e);
                else if (e.parameterWanted && !e.parameterUri.isEmpty()) {
                    e.parameterWanted = false;
                    e.readingParameters = true;
                    fetch(e, e.parameterUri, e.parameterCrc, false);
                }
            }
            if (!e.missingEvents.isEmpty() && now >= e.nextEventRequest) {
                if (++e.eventRetries > 3) {
                    append(
                        e, now, MAV_SEVERITY_WARNING, "Event stream",
                        QString("%1 vehicle events remain unavailable after retries").arg(e.missingEvents.size()));
                    e.missingEvents.clear();
                } else
                    requestEvents(e);
            }
            if (e.waitingMetadata && now - e.metadataRequested > 1500) {
                if (e.metadataFallback) {
                    fail(e, "vehicle did not provide component metadata");
                    continue;
                }
                e.waitingMetadata = false;
                mavlink_message_t message{};
                mavlink_msg_command_long_pack_chan(ourSystem, ourComponent, MAVLINK_COMM_3, &message, e.system,
                                                   e.component, MAV_CMD_REQUEST_MESSAGE, 0,
                                                   MAVLINK_MSG_ID_COMPONENT_INFORMATION, 0, 0, 0, 0, 0, 0);
                send(e, message);
                // Keep accepting either metadata response, but stop requesting after this fallback.
                e.waitingMetadata = true;
                e.metadataRequested = now;
                e.metadataFallback = true;
            }
            if (e.deadline && now >= e.deadline) {
                if (++e.attempts > 3)
                    fail(e, "MAVFTP timeout");
                else {
                    e.deadline = now + 750;
                    emit owner_->outbound(e.connection, e.session, e.request);
                }
            }
            for (auto it = e.texts.begin(); it != e.texts.end();) {
                if (now - it->time > 5000) {
                    QByteArray partial;
                    for (const auto &chunk : it->chunks)
                        partial += chunk;
                    append(e, it->time, it->severity, "Vehicle",
                           QString::fromUtf8(partial) + " [incomplete message]");
                    it = e.texts.erase(it);
                } else
                    ++it;
            }
        }
    }

private:
    VehicleReportStore *owner_;
    std::shared_ptr<VehicleReportStore::State> state_;
    quint64 epoch_ = 0;
    QTimer *timer_ = nullptr;
    QNetworkAccessManager *network_ = nullptr;
    bool notificationPending_ = false;
};

VehicleReportStore::VehicleReportStore(QObject *parent) : QObject(parent), state_(std::make_shared<State>())
{
    worker_ = new VehicleReportWorker(this, state_);
    worker_->moveToThread(&thread_);
    state_->receiver = worker_;
    connect(parameters(), &ParameterStore::outbound, this, &VehicleReportStore::outbound, Qt::DirectConnection);
    connect(parameters(), &ParameterStore::metadataRequested, worker_, &VehicleReportWorker::requestParameters);
    connect(parameters(), &ParameterStore::cleared, worker_, &VehicleReportWorker::cancelParameters);
    connect(&thread_, &QThread::started, worker_, [worker = worker_]() { worker->start(); });
    connect(&thread_, &QThread::finished, worker_, &QObject::deleteLater);
    thread_.start();
}
VehicleReportStore::~VehicleReportStore()
{
    // A parser can outlive the view/manager during application shutdown.
    {
        QMutexLocker lock(&state_->mutex);
        state_->receiver = nullptr;
    }
    thread_.quit();
    thread_.wait();
}

ParameterStore *VehicleReportStore::parameters() const
{
    return worker_->parameters;
}

VehicleReportStore::Input VehicleReportStore::input(quint64 connection) const
{
    return [state = state_, connection](quint64 session, const mavlink_message_t &message, qint64 timestamp) {
        switch (message.msgid) {
        case MAVLINK_MSG_ID_PARAM_VALUE:
        case MAVLINK_MSG_ID_AUTOPILOT_VERSION:
        case MAVLINK_MSG_ID_STATUSTEXT:
        case MAVLINK_MSG_ID_EVENT:
        case MAVLINK_MSG_ID_CURRENT_EVENT_SEQUENCE:
        case MAVLINK_MSG_ID_RESPONSE_EVENT_ERROR:
        case MAVLINK_MSG_ID_COMPONENT_METADATA:
        case MAVLINK_MSG_ID_COMPONENT_INFORMATION:
        case MAVLINK_MSG_ID_FILE_TRANSFER_PROTOCOL:
        case MAVLINK_MSG_ID_AVAILABLE_MODES_MONITOR:
        case MAVLINK_MSG_ID_AVAILABLE_MODES:
        case MAVLINK_MSG_ID_COMMAND_ACK:
        case MAVLINK_MSG_ID_SYS_STATUS:
        case MAVLINK_MSG_ID_BATTERY_STATUS:
        case MAVLINK_MSG_ID_HEARTBEAT:
            break;
        default:
            return;
        }
        QMutexLocker lock(&state->mutex);
        auto *worker = state->receiver;
        if (!worker || state->pending >= 4096)
            return;
        ++state->pending;
        QMetaObject::invokeMethod(
            worker,
            [worker, state, connection, session, message, timestamp, epoch = state->epoch] {
                {
                    QMutexLocker lock(&state->mutex);
                    --state->pending;
                }
                try {
                    worker->process(connection, session, message, timestamp, epoch);
                }
                catch (const std::exception &) {
                    VehicleReportWorker::Endpoint endpoint;
                    endpoint.connection = connection;
                    endpoint.session = session;
                    endpoint.system = message.sysid;
                    endpoint.component = message.compid;
                    worker->append(endpoint, timestamp, MAV_SEVERITY_WARNING, "Decoder",
                                   "Unable to decode this vehicle report");
                }
            },
            Qt::QueuedConnection);
    };
}

void VehicleReportStore::noteCommand(quint64 connection, uint8_t system, uint8_t component, uint16_t command,
                                     float p1, float p2, float p3)
{
    QMetaObject::invokeMethod(
        worker_,
        [worker = worker_, connection, system, component, command, p1, p2, p3]() {
            std::shared_ptr<VehicleReportWorker::Endpoint> latest;
            for (const auto &endpoint : worker->endpoints)
                if (endpoint->connection == connection && endpoint->system == system &&
                    endpoint->component == component && (!latest || endpoint->touched > latest->touched))
                    latest = endpoint;
            if (!latest)
                return;
            QString action;
            if (command == MAV_CMD_COMPONENT_ARM_DISARM)
                action = p1 > 0.5f ? "Arming request" : "Disarming request";
            if (command == MAV_CMD_DO_SET_MODE || command == MAV_CMD_DO_SET_STANDARD_MODE) {
                for (const auto &mode : latest->modes) {
                    const bool matches = command == MAV_CMD_DO_SET_STANDARD_MODE
                                             ? mode.standard_mode && static_cast<float>(mode.standard_mode) == p1
                                             : static_cast<float>((mode.custom_mode >> 16) & 255) == p2 &&
                                                   static_cast<float>((mode.custom_mode >> 24) & 255) == p3;
                    if (matches) {
                        action = "Flight mode change to " + FlightModeDiscovery::name(mode);
                        break;
                    }
                }
            }
            auto &pending = latest->commands[command];
            const qint64 now = QDateTime::currentMSecsSinceEpoch();
            while (!pending.isEmpty() && now - pending.first().first > 30000)
                pending.removeFirst();
            if (pending.isEmpty())
                latest->ambiguousCommands.remove(command);
            else
                latest->ambiguousCommands.insert(command);
            if (pending.size() >= 16)
                pending.removeFirst();
            pending.append({now, action});
        },
        Qt::QueuedConnection);
}
QVector<VehicleReport> VehicleReportStore::snapshot() const
{
    QMutexLocker lock(&state_->mutex);
    return state_->reports;
}
int VehicleReportStore::limit() const
{
    QMutexLocker lock(&state_->mutex);
    return state_->limit;
}
void VehicleReportStore::configure(int limit, uint8_t ourSystem, uint8_t ourComponent, bool autoFetch)
{
    {
        QMutexLocker lock(&state_->mutex);
        state_->limit = std::clamp(limit, 1, 10000);
        if (state_->reports.size() > state_->limit)
            state_->reports.remove(0, state_->reports.size() - state_->limit);
    }
    QMetaObject::invokeMethod(worker_, [worker = worker_, ourSystem, ourComponent, autoFetch]() {
        worker->parameters->configure(ourSystem, ourComponent, autoFetch);
        worker->ourSystem = ourSystem;
        worker->ourComponent = ourComponent;
    });
    emit changed();
}
void VehicleReportStore::clear()
{
    {
        QMutexLocker lock(&state_->mutex);
        ++state_->epoch;
        state_->reports.clear();
    }
    emit changed();
}
QString VehicleReportStore::severityName(uint8_t severity)
{
    static const QStringList names{"EMERGENCY", "ALERT",  "CRITICAL", "ERROR",
                                   "WARNING",   "NOTICE", "INFO",     "DEBUG"};
    return severity < names.size() ? names[severity] : QString("LEVEL %1").arg(severity);
}
