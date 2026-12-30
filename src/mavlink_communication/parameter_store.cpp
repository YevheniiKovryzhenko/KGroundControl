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
#include <QJsonArray>
#include <QJsonDocument>
#include <bit>
#include <charconv>
#include <cmath>
#include <limits>

namespace
{
constexpr int Autopilot = MAV_COMP_ID_AUTOPILOT1;
constexpr int ResponseMs = 2000;

// PX4 packs integer bits into a float. ArduPilot transmits a numeric cast.
// Never round-trip an integer through a floating point conversion on PX4.
QString display(float wire, int type, bool cast, bool known)
{
    if (type == MAV_PARAM_TYPE_REAL32) {
        // Use the shortest decimal which round-trips to this exact float.
        char buffer[48];
        const auto result = std::to_chars(buffer, buffer + sizeof(buffer), wire);
        return QString::fromLatin1(buffer, result.ptr - buffer);
    }
    if (!known || type < MAV_PARAM_TYPE_UINT8 || type > MAV_PARAM_TYPE_INT32)
        return {};
    if (cast)
        return QString::number(double(wire), 'g', 12);
    const auto bits = std::bit_cast<quint32>(wire);
    switch (type) {
    case MAV_PARAM_TYPE_UINT8:
        return QString::number(quint8(bits));
    case MAV_PARAM_TYPE_INT8:
        return QString::number(qint8(bits));
    case MAV_PARAM_TYPE_UINT16:
        return QString::number(quint16(bits));
    case MAV_PARAM_TYPE_INT16:
        return QString::number(qint16(bits));
    case MAV_PARAM_TYPE_UINT32:
        return QString::number(bits);
    default:
        return QString::number(qint32(bits));
    }
}

bool encode(double number, int type, bool cast, float &wire)
{
    if (!std::isfinite(number))
        return false;
    if (type == MAV_PARAM_TYPE_REAL32) {
        if (std::abs(number) > std::numeric_limits<float>::max())
            return false;
        wire = float(number);
        return !number || wire != 0;
    }
    if (type < MAV_PARAM_TYPE_UINT8 || type > MAV_PARAM_TYPE_INT32 || std::trunc(number) != number)
        return false;
    const int bits = 8 << ((type - 1) / 2);
    const bool signedType = type % 2 == 0;
    const qint64 limit = qint64(1) << (bits - int(signedType));
    if (number < (signedType ? -limit : 0) || number >= limit)
        return false;
    if (cast) {
        wire = float(number);
        return double(wire) == number;
    }
    const auto mask = (quint64(1) << bits) - 1;
    wire = std::bit_cast<float>(quint32(qint64(number) & mask));
    return true;
}
} // namespace

ParameterStore::ParameterStore(QObject *parent) : QObject(parent)
{
    clock_.start();
}

void ParameterStore::configure(quint8 system, quint8 component, bool autoFetch)
{
    ourSystem_ = system;
    ourComponent_ = component;
    autoFetch_ = autoFetch;
}

void ParameterStore::send(ParameterRoute route, const mavlink_message_t &message)
{
    quint8 bytes[MAVLINK_MAX_PACKET_LEN];
    const int size = mavlink_msg_to_send_buffer(bytes, &message);
    emit outbound(route.port, route.session, QByteArray(reinterpret_cast<const char *>(bytes), size));
}

void ParameterStore::query(quint8 system)
{
    emit systemsChanged(systems_.keys());
    auto it = systems_.find(system);
    if (it == systems_.end())
        emit snapshot(system, {});
    else
        publish(system, *it);
}

void ParameterStore::publish(quint8 system, Transfer &transfer)
{
    transfer.dirty = false;
    // Keeping a shared map in a window during a download would force a full
    // detach on each progress update. Only publish the count until it stops.
    auto data = transfer.data;
    data.received = data.values.size();
    if (data.fetching)
        data.values.clear();
    emit snapshot(system, data);
}

void ParameterStore::clear()
{
    systems_.clear();
    emit cleared();
    emit systemsChanged({});
}

void ParameterStore::disconnectPort(quint64 port)
{
    for (auto it = connectedPorts_.begin(); it != connectedPorts_.end();) {
        it->remove(port);
        if (it->isEmpty())
            it = connectedPorts_.erase(it);
        else
            ++it;
    }
    for (auto it = systems_.begin(); it != systems_.end(); ++it) {
        auto &data = it->data;
        if (data.lastRoute.port != port || (!data.fetching && data.pending.isEmpty()))
            continue;
        stopDownload(*it, tr("Link closed. Fetch again to verify values."));
        data.pending.clear();
        publish(it.key(), *it);
    }
}

void ParameterStore::stopDownload(Transfer &transfer, const QString &reason)
{
    auto &data = transfer.data;
    data.fetching = false;
    transfer.indices.clear();
    data.status = reason;
    if (!transfer.previous.isEmpty()) {
        data.values = std::move(transfer.previous);
        data.expected = data.values.size();
        data.status += tr(" Showing previous values.");
    }
}

void ParameterStore::requestList(quint8 system, Transfer &transfer)
{
    mavlink_message_t request{};
    mavlink_msg_param_request_list_pack_chan(ourSystem_, ourComponent_, MAVLINK_COMM_3, &request, system,
                                             Autopilot);
    send(transfer.data.lastRoute, request);
    transfer.deadline = clock_.elapsed() + ResponseMs;
}

void ParameterStore::fetch(quint8 system, ParameterRoute route)
{
    if (!system || !route.port)
        return;
    const bool added = !systems_.contains(system);
    auto &transfer = systems_[system];
    if (transfer.data.fetching || !transfer.data.pending.isEmpty())
        return;
    auto previous = std::move(transfer.data.values);
    auto metadata = std::move(transfer.data.metadata);
    transfer = {};
    transfer.previous = std::move(previous);
    transfer.data.metadata = std::move(metadata);
    transfer.data.lastRoute = route;
    transfer.data.fetching = true;
    requestList(system, transfer);
    if (added)
        emit systemsChanged(systems_.keys());
    publish(system, transfer);
}

void ParameterStore::setEncoding(quint8 system, Encoding encoding)
{
    if (encodings_.value(system) == encoding)
        return;
    encodings_[system] = encoding;
    auto it = systems_.find(system);
    if (it == systems_.end())
        return;
    if (!it->data.fetching && !it->data.values.isEmpty() && it->data.metadata.isEmpty() &&
        encoding == Encoding::Bytewise)
        emit metadataRequested(system, it->data.lastRoute);
    for (auto &v : it->data.values)
        v.text = display(v.wire, v.type, encoding == Encoding::Cast, true);
    publish(system, *it);
}

void ParameterStore::observe(ParameterRoute route, const mavlink_message_t &message)
{
    const quint8 system = message.sysid;
    if (!system || message.compid != Autopilot)
        return;
    if (message.msgid == MAVLINK_MSG_ID_HEARTBEAT) {
        const auto autopilot = mavlink_msg_heartbeat_get_autopilot(&message);
        if (autopilot == MAV_AUTOPILOT_PX4)
            setEncoding(system, Encoding::Bytewise);
        if (autopilot == MAV_AUTOPILOT_ARDUPILOTMEGA)
            setEncoding(system, Encoding::Cast);

        // Keep discovery separate from the cache so Clear all stays effective
        // until a manual fetch or a new connection, even on redundant links.
        if (autoFetch_ && route.port && autopilot != MAV_AUTOPILOT_INVALID) {
            auto &ports = connectedPorts_[system];
            const bool first = ports.isEmpty();
            ports.insert(route.port);
            if (first)
                fetch(system, route);
        }
        return;
    }
    if (message.msgid == MAVLINK_MSG_ID_AUTOPILOT_VERSION) {
        const auto flags = mavlink_msg_autopilot_version_get_capabilities(&message);
        if (flags & MAV_PROTOCOL_CAPABILITY_PARAM_ENCODE_BYTEWISE)
            setEncoding(system, Encoding::Bytewise);
        else if (flags & MAV_PROTOCOL_CAPABILITY_PARAM_ENCODE_C_CAST)
            setEncoding(system, Encoding::Cast);
        return;
    }
    if (message.msgid != MAVLINK_MSG_ID_PARAM_VALUE)
        return;
    auto it = systems_.find(system);
    if (it == systems_.end())
        return; // Explicit Fetch starts tracking. Late packets cannot undo Clear.
    auto &t = *it;
    auto &data = t.data;
    mavlink_param_value_t p{};
    mavlink_msg_param_value_decode(&message, &p);
    const QString name = QString::fromLatin1(p.param_id, sizeof(p.param_id)).section(QChar::Null, 0, 0);
    if (name.isEmpty() || name == "_HASH_CHECK")
        return;
    const bool indexed = p.param_index < p.param_count && p.param_count <= 32768;
    if (!data.values.contains(name) && (!data.fetching || !indexed))
        return;
    if (data.fetching && indexed) {
        if (!data.expected)
            data.expected = p.param_count;
        if (p.param_count != data.expected)
            return;
        if (!t.indices.contains(p.param_index)) {
            t.indices.insert(p.param_index);
            t.deadline = clock_.elapsed() + ResponseMs;
            t.retries = 0;
        } else if (!data.values.contains(name))
            return;
    }
    const auto encoding = encodings_.value(system);
    ParameterValue value{
        p.param_type, p.param_value,
        display(p.param_value, p.param_type, encoding == Encoding::Cast, encoding != Encoding::Unknown)};
    const auto old = data.values.constFind(name);
    if (old == data.values.cend() || old->type != value.type || old->text != value.text ||
        std::bit_cast<quint32>(old->wire) != std::bit_cast<quint32>(value.wire)) {
        data.values.insert(name, value);
        t.dirty = true;
    }

    if (data.pending == name && route == data.lastRoute) {
        const bool accepted = value.type == t.requestedType &&
                              std::bit_cast<quint32>(value.wire) == std::bit_cast<quint32>(t.requested);
        data.status = t.reading  ? tr("%1 read").arg(name)
                      : accepted ? tr("%1 confirmed").arg(name)
                                 : tr("%1 returned a different value").arg(name);
        data.pending.clear();
        publish(system, t);
    } else if (data.fetching && data.expected && t.indices.size() == data.expected) {
        data.fetching = false;
        t.indices.clear();
        t.previous.clear();
        data.status = data.values.size() == data.expected ? tr("Downloaded %1 parameters").arg(data.expected)
                                                          : tr("Duplicate names. Fetch again.");
        publish(system, t);
        if (data.metadata.isEmpty() && encoding == Encoding::Bytewise)
            emit metadataRequested(system, data.lastRoute);
    }
}

void ParameterStore::read(quint8 system, ParameterRoute route, QString name)
{
    auto it = systems_.find(system);
    if (it == systems_.end() || !route.port)
        return;
    auto &data = it->data;
    if (data.fetching || !data.pending.isEmpty() || !data.values.contains(name))
        return;

    // A negative index selects by the full 16-byte name, even if the vehicle
    // reordered its parameters since the last list download.
    mavlink_message_t request{};
    const auto id = name.toLatin1().leftJustified(16, '\0');
    mavlink_msg_param_request_read_pack_chan(ourSystem_, ourComponent_, MAVLINK_COMM_3, &request, system,
                                             Autopilot, id.constData(), -1);
    data.pending = name;
    data.lastRoute = route;
    data.status = tr("Reading %1…").arg(name);
    it->reading = true;
    it->deadline = clock_.elapsed() + 3000;
    send(route, request);
    publish(system, *it);
}

bool outsideParameterRange(const QJsonObject &metadata, double value)
{
    if ((metadata["min"].isDouble() && value < metadata["min"].toDouble()) ||
        (metadata["max"].isDouble() && value > metadata["max"].toDouble()))
        return true;

    // An enum may have gaps, or no explicit min/max. An unlisted number
    // requires the same per-edit override as a value beyond the limits.
    const auto choices = metadata["values"].toArray();
    for (const auto &choice : choices) {
        bool ok = false;
        const double number = choice.toObject()["value"].toVariant().toDouble(&ok);
        if (ok && number == value)
            return false;
    }
    return !choices.isEmpty();
}

void ParameterStore::edit(quint8 system, ParameterRoute route, QString name, QString previous, QString text,
                          bool overrideRange)
{
    auto it = systems_.find(system);
    if (it == systems_.end() || !route.port)
        return;
    auto &t = *it;
    auto &data = t.data;
    if (data.fetching || !data.pending.isEmpty())
        return;
    const auto value = data.values.value(name);
    const auto meta = data.metadata.value(name);
    bool ok = false;
    const double number = text.toDouble(&ok);
    if (value.text.isEmpty() || value.text != previous) {
        data.status = tr("Value changed. Review the current value before editing.");
    } else if (!ok || !encode(number, value.type, encodings_.value(system) == Encoding::Cast, t.requested) ||
               (!overrideRange && outsideParameterRange(meta, number)) || meta["readOnly"].toBool()) {
        data.status = tr("Invalid or out-of-range value for %1").arg(name);
    } else if (std::bit_cast<quint32>(value.wire) == std::bit_cast<quint32>(t.requested)) {
        data.status = tr("Value unchanged");
    } else {
        mavlink_message_t request{};
        const auto id = name.toLatin1().leftJustified(16, '\0');
        mavlink_msg_param_set_pack_chan(ourSystem_, ourComponent_, MAVLINK_COMM_3, &request, system, Autopilot,
                                        id.constData(), t.requested, value.type);
        t.reading = false;
        t.requestedType = value.type;
        data.pending = name;
        data.lastRoute = route;
        data.status = tr("Waiting for %1 confirmation…").arg(name);
        t.deadline = clock_.elapsed() + 3000;
        send(route, request);
    }
    publish(system, t);
}

void ParameterStore::tick()
{
    const auto now = clock_.elapsed();
    for (auto it = systems_.begin(); it != systems_.end(); ++it) {
        auto &t = *it;
        auto &data = t.data;
        if (now >= t.deadline && !data.pending.isEmpty()) {
            data.status = it->reading ? tr("No response for %1.").arg(data.pending)
                                      : tr("No confirmation for %1. Read to verify.").arg(data.pending);
            data.pending.clear();
            t.dirty = true;
        }
        if (now >= t.deadline && data.fetching) {
            if (++t.retries > 3) {
                stopDownload(t, tr("Download incomplete. Fetch again."));
                t.dirty = true;
            } else if (!data.expected) {
                requestList(it.key(), t);
            } else {
                // Recover gaps in small batches without restarting a large download.
                int sent = 0;
                const char empty[16]{};
                for (int i = 0; i < data.expected && sent < 8; ++i) {
                    if (t.indices.contains(i))
                        continue;
                    mavlink_message_t msg{};
                    mavlink_msg_param_request_read_pack_chan(ourSystem_, ourComponent_, MAVLINK_COMM_3, &msg,
                                                             it.key(), Autopilot, empty, i);
                    send(data.lastRoute, msg);
                    ++sent;
                }
                t.deadline = now + ResponseMs;
            }
        }
        if (t.dirty)
            publish(it.key(), t);
    }
}

void ParameterStore::setMetadata(quint8 system, const QByteArray &json)
{
    auto it = systems_.find(system);
    if (it == systems_.end())
        return;
    const auto entries = QJsonDocument::fromJson(json).object()["parameters"].toArray();
    for (const auto &entry : entries) {
        const auto object = entry.toObject();
        const auto name = object["name"].toString();
        if (it->data.values.contains(name))
            it->data.metadata.insert(name, object);
    }
    publish(system, *it);
}
