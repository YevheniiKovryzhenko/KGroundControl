#include <QSplitter>
#include <QScrollArea>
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

#include "mavlink_communication/source_selection.h"
#include "mavlink_communication/mavlink_inspector.h"
#include "mavlink_communication/parameter_store.h"
#include "hardware_io/joystick_manager.h"
#include "ui_mavlink_inspector.h"
#include <QStyledItemDelegate>
#include <QPainter>
#include <QScrollArea>
#include "mavlink_communication/keybinddialog.h"
#include "general/widget_helpers.h"
// Plotting registry for globally tagged signals
#include "plot/plot_signal_registry.h"
#include "plot/plot_signal_ui_helpers.h"

#include <QPushButton>
#include <QDebug>
#include <QDateTime>
#include <QTimer>
#include <QCloseEvent>
#include <cmath>
#include <algorithm>
#include <QTreeWidget>
#include <QTreeWidgetItem>
#include <QHeaderView>
#include <QMutexLocker>
#include <QSet>
#include <QPalette>
#include <functional>
#include <QCheckBox>
#include <QScrollBar>

void MessageSnapshot::record(const mavlink_message_t &packet, qint64 arrivalMs)
{
    constexpr int historySize = 50;
    message = packet;
    if (timestamps.size() == historySize) timestamps.removeFirst();
    timestamps.append(arrivalMs);
}

mavlink_data_aggregator::mavlink_data_aggregator(QObject *parent, uint8_t system,
                                               mavlink_enums::mavlink_component_id component)
    : QObject(parent), sysid(system), compid(component)
{
}

QString mavlink_data_aggregator::print_one_field(mavlink_message_t* msg, const mavlink_field_info_t* f, int idx)
{
#define PRINT_FORMAT(f, def) (f->print_format?f->print_format:def)
    std::string txt(300, '\0');

    switch (f->type) {
    case MAVLINK_TYPE_CHAR:
        std::sprintf(txt.data(), PRINT_FORMAT(f, "%c"), _MAV_RETURN_char(msg, f->wire_offset + idx * 1));
        break;
    case MAVLINK_TYPE_UINT8_T:
        std::sprintf(txt.data(), PRINT_FORMAT(f, "%u"), _MAV_RETURN_uint8_t(msg, f->wire_offset + idx * 1));
        break;
    case MAVLINK_TYPE_INT8_T:
        std::sprintf(txt.data(), PRINT_FORMAT(f, "%d"), _MAV_RETURN_int8_t(msg, f->wire_offset + idx * 1));
        break;
    case MAVLINK_TYPE_UINT16_T:
        std::sprintf(txt.data(), PRINT_FORMAT(f, "%u"), _MAV_RETURN_uint16_t(msg, f->wire_offset + idx * 2));
        break;
    case MAVLINK_TYPE_INT16_T:
        std::sprintf(txt.data(), PRINT_FORMAT(f, "%d"), _MAV_RETURN_int16_t(msg, f->wire_offset + idx * 2));
        break;
    case MAVLINK_TYPE_UINT32_T:
        std::sprintf(txt.data(), PRINT_FORMAT(f, "%lu"), (unsigned long)_MAV_RETURN_uint32_t(msg, f->wire_offset + idx * 4));
        break;
    case MAVLINK_TYPE_INT32_T:
        std::sprintf(txt.data(), PRINT_FORMAT(f, "%ld"), (long)_MAV_RETURN_int32_t(msg, f->wire_offset + idx * 4));
        break;
    case MAVLINK_TYPE_UINT64_T:
        std::sprintf(txt.data(), PRINT_FORMAT(f, "%llu"), (unsigned long long)_MAV_RETURN_uint64_t(msg, f->wire_offset + idx * 8));
        break;
    case MAVLINK_TYPE_INT64_T:
        std::sprintf(txt.data(), PRINT_FORMAT(f, "%lld"), (long long)_MAV_RETURN_int64_t(msg, f->wire_offset + idx * 8));
        break;
    case MAVLINK_TYPE_FLOAT:
        std::sprintf(txt.data(), PRINT_FORMAT(f, "%f"), (double)_MAV_RETURN_float(msg, f->wire_offset + idx * 4));
        break;
    case MAVLINK_TYPE_DOUBLE:
        std::sprintf(txt.data(), PRINT_FORMAT(f, "%f"), _MAV_RETURN_double(msg, f->wire_offset + idx * 8));
        break;
    }
    return txt.c_str();
}

bool mavlink_data_aggregator::update(const mavlink_message_t &message, qint64 arrivalMs)
{
    const auto *info = mavlink_get_message_info(&message);
    if (!info) return false;
    const QString name = QString::fromLatin1(info->name);

    {
        QMutexLocker lock(&mutex);
        if (message.msgid == MAVLINK_MSG_ID_DEBUG_FLOAT_ARRAY) {
            const auto id = mavlink_msg_debug_float_array_get_array_id(&message);
            debug_arrays[id].record(message, arrivalMs);
        }

        auto &stream = streams[name];
        const bool firstPacket = stream.timestamps.isEmpty();
        stream.record(message, arrivalMs);
        if (!firstPacket) return true;
        names.append(name);
    }
    // Only new rows need a notification. The UI reads subsequent samples on its timer.
    emit updated(sysid, compid, name);
    return true;
}

bool mavlink_data_aggregator::get_msg(const QString &name, mavlink_message_t &message,
                                     QVector<qint64> &timestamps) const
{
    QMutexLocker lock(&mutex);
    const auto it = streams.constFind(name);
    if (it == streams.cend()) return false;
    message = it->message;
    timestamps = it->timestamps;
    return true;
}

QStringList mavlink_data_aggregator::messageNames() const
{
    QMutexLocker lock(&mutex);
    return names;
}

DebugArraySnapshots mavlink_data_aggregator::get_debug_arrays() const
{
    QMutexLocker lock(&mutex);
    return debug_arrays;
}

DebugArraySnapshots mavlink_manager::get_debug_arrays(uint8_t sysid, mavlink_enums::mavlink_component_id compid)
{
    unsigned int i;
    if (!get_ind(i, sysid, compid)) return {};
    QMutexLocker lock(mutex);
    return msgs[i]->get_debug_arrays();
}

// Include the array ID in every plot key; names are display labels only.
static QString mavlinkPlotPrefix(const mavlink_message_t& msg)
{
    QString prefix = QString("mavlink/%1/%2/%3/").arg(msg.sysid).arg(msg.compid).arg(msg.msgid);
    if (msg.msgid == MAVLINK_MSG_ID_DEBUG_FLOAT_ARRAY)
        prefix += QString("array/%1/").arg(mavlink_msg_debug_float_array_get_array_id(&msg));
    return prefix;
}

static PlotSignalDef mavlinkPlotDefinition(const mavlink_message_t& msg, const QString& fieldPath)
{
    const auto* info = mavlink_get_message_info(&msg);
    QString name = info ? QString::fromLatin1(info->name) : QString::number(msg.msgid);
    if (msg.msgid == MAVLINK_MSG_ID_DEBUG_FLOAT_ARRAY) {
        mavlink_debug_float_array_t array{};
        mavlink_msg_debug_float_array_decode(&msg, &array);
        int length = 0;
        while (length < int(sizeof(array.name)) && array.name[length]) ++length;
        const QString arrayName = QString::fromLatin1(array.name, length);
        name += QString("[%1%2]").arg(array.array_id).arg(arrayName.isEmpty() ? QString() : ": " + arrayName);
    }
    return {mavlinkPlotPrefix(msg) + fieldPath,
            QString("MAVLink | %1/%2 %3.%4").arg(msg.sysid).arg(msg.compid).arg(name, fieldPath)};
}

mavlink_manager::mavlink_manager(QObject* parent)
    : QObject(parent)
{
    mutex = new QMutex;
    reports_ = new VehicleReportStore(this);
}

mavlink_manager::~mavlink_manager()
{
    delete reports_;
    qDeleteAll(msgs);
    delete mutex;
}

// Extract a numeric field value as double; return true if extracted
static bool mav_extract_numeric_field(const mavlink_message_t* msg, const mavlink_field_info_t* f, int idx, double& out)
{
    if (!msg || !f) return false;
    switch (f->type) {
    case MAVLINK_TYPE_UINT8_T:    out = static_cast<double>(_MAV_RETURN_uint8_t(const_cast<mavlink_message_t*>(msg), f->wire_offset + idx * 1)); return true;
    case MAVLINK_TYPE_INT8_T:     out = static_cast<double>(_MAV_RETURN_int8_t(const_cast<mavlink_message_t*>(msg), f->wire_offset + idx * 1)); return true;
    case MAVLINK_TYPE_UINT16_T:   out = static_cast<double>(_MAV_RETURN_uint16_t(const_cast<mavlink_message_t*>(msg), f->wire_offset + idx * 2)); return true;
    case MAVLINK_TYPE_INT16_T:    out = static_cast<double>(_MAV_RETURN_int16_t(const_cast<mavlink_message_t*>(msg), f->wire_offset + idx * 2)); return true;
    case MAVLINK_TYPE_UINT32_T:   out = static_cast<double>(_MAV_RETURN_uint32_t(const_cast<mavlink_message_t*>(msg), f->wire_offset + idx * 4)); return true;
    case MAVLINK_TYPE_INT32_T:    out = static_cast<double>(_MAV_RETURN_int32_t(const_cast<mavlink_message_t*>(msg), f->wire_offset + idx * 4)); return true;
    case MAVLINK_TYPE_UINT64_T:   out = static_cast<double>(_MAV_RETURN_uint64_t(const_cast<mavlink_message_t*>(msg), f->wire_offset + idx * 8)); return true;
    case MAVLINK_TYPE_INT64_T:    out = static_cast<double>(_MAV_RETURN_int64_t(const_cast<mavlink_message_t*>(msg), f->wire_offset + idx * 8)); return true;
    case MAVLINK_TYPE_FLOAT:      out = static_cast<double>(_MAV_RETURN_float(const_cast<mavlink_message_t*>(msg), f->wire_offset + idx * 4)); return true;
    case MAVLINK_TYPE_DOUBLE:     out = static_cast<double>(_MAV_RETURN_double(const_cast<mavlink_message_t*>(msg), f->wire_offset + idx * 8)); return true;
    default: return false;
    }
}

// Append samples for any currently tagged signals that match this message
static void appendTaggedSamplesFromMessage(const mavlink_message_t* msg, qint64 msg_time_ms)
{
    if (!msg) return;
    const mavlink_message_info_t* mi = mavlink_get_message_info(const_cast<mavlink_message_t*>(msg));
    if (!mi) return;

    const QString base = mavlinkPlotPrefix(*msg);

    const auto taggedIds = PlotSignalRegistry::instance().taggedIdsByPrefix(base);
    if (taggedIds.isEmpty()) return;

    for (const auto& id : taggedIds)
    {
        const QString fieldPath = id.mid(base.size()); // e.g., "x" or "x[2]"
        const auto definition = mavlinkPlotDefinition(*msg, fieldPath);
        PlotSignalRegistry::instance().updateLabel(id, definition.label);

        // Parse name and optional index
        QString fieldName = fieldPath;
        int idx = 0;
        bool hasIndex = false;
        int lb = fieldPath.indexOf('[');
        if (lb >= 0) {
            int rb = fieldPath.indexOf(']', lb + 1);
            if (rb > lb) {
                fieldName = fieldPath.left(lb);
                bool ok = false;
                idx = fieldPath.mid(lb + 1, rb - lb - 1).toInt(&ok);
                hasIndex = ok;
            }
        }

        // Locate field by name
        const mavlink_field_info_t* fMatch = nullptr;
        for (unsigned i = 0; i < mi->num_fields; ++i) {
            if (QString::fromLatin1(mi->fields[i].name) == fieldName) { fMatch = &mi->fields[i]; break; }
        }
        if (!fMatch) continue;

        // Validate index
        if (fMatch->array_length == 0) {
            if (hasIndex) continue; // scalar has no index
            idx = 0;
        } else {
            if (!hasIndex) continue; // arrays require index
            if (idx < 0 || idx >= fMatch->array_length) continue;
        }

        double value = 0.0;
        if (!mav_extract_numeric_field(msg, fMatch, idx, value)) continue;

        const qint64 t_ns = msg_time_ms * 1000000LL;
        PlotSignalRegistry::instance().appendSample(id, t_ns, value);
    }
}

void mavlink_manager::clear(void)
{
    reports_->clear();
    const auto oldSystems = get_sysids();
    mutex->lock();
    qDeleteAll(msgs);
    msgs.clear();
    source_endpoints_.clear();
    mutex->unlock();
    for (auto sysid : oldSystems) emit compid_list_changed(sysid, {});
    emit sysid_list_changed({});
    emit source_endpoints_changed();
}

bool mavlink_manager::update_from_source(quint64 source, mavlink_message_t message, qint64 timestamp)
{
    const int endpoint = (int(message.sysid) << 8) | message.compid;
    auto &order = source_endpoints_[source][endpoint];
    const bool added = !order;
    order = ++arrivalOrder_;
    const bool result = update(message, timestamp);
    if (added) emit source_endpoints_changed();
    emit source_message(source, message);
    return result;
}

// Control outputs need a complete route, including when only the port or
// system is configured. Build this snapshot on discovery or user edits only.
QList<source_selection::Target> mavlink_manager::sourceTargets()
{
    QMap<quint64, source_selection::Target> byArrival;
    for (auto link = source_endpoints_.cbegin(); link != source_endpoints_.cend(); ++link) {
        const auto port = emit connection_name(link.key());
        if (port.isEmpty()) continue;
        for (auto it = link->cbegin(); it != link->cend(); ++it) {
            const int system = it.key() >> 8;
            const int component = it.key() & 255;
            if (system && component)
                byArrival.insert(it.value(), {link.key(), system, component, port});
        }
    }
    auto targets = byArrival.values();
    std::reverse(targets.begin(), targets.end());
    return targets;
}

source_selection::Target mavlink_manager::latest_target(int system, int component)
{
    source_selection::Target result;
    quint64 latest = 0;
    for (auto link = source_endpoints_.cbegin(); link != source_endpoints_.cend(); ++link) {
        for (auto endpoint = link->cbegin(); endpoint != link->cend(); ++endpoint) {
            const int sys = endpoint.key() >> 8;
            const int comp = endpoint.key() & 255;
            if (!sys || (system && sys != system) || (component >= 0 && component != comp))
                continue;
            if (endpoint.value() > latest) {
                latest = endpoint.value();
                result = {link.key(), sys, comp, {}};
            }
        }
    }
    if (result.source) result.port = emit connection_name(result.source);
    return result;
}

bool mavlink_manager::source_has_endpoint(quint64 source, uint8_t system, mavlink_enums::mavlink_component_id component)
{
    return source_endpoints_.value(source).contains((int(system) << 8) | int(component));
}

void mavlink_manager::remove_source(quint64 source)
{
    const auto oldSystems = get_sysids();
    QMetaObject::invokeMethod(reports_->parameters(), &ParameterStore::disconnectPort, Qt::QueuedConnection, source);
    source_endpoints_.remove(source);
    QSet<int> remaining;
    for (const auto &endpoints : std::as_const(source_endpoints_))
        for (auto it = endpoints.cbegin(); it != endpoints.cend(); ++it)
            remaining.insert(it.key());
    mutex->lock();
    for (int i = msgs.size() - 1; i >= 0; --i) {
        const int key = (int(msgs[i]->sysid) << 8) | int(msgs[i]->compid);
        if (!remaining.contains(key)) delete msgs.takeAt(i);
    }
    mutex->unlock();
    for (auto sysid : oldSystems) emit compid_list_changed(sysid, get_compids(sysid));
    emit sysid_list_changed(get_sysids());
    emit source_endpoints_changed();
}

unsigned int mavlink_manager::get_n()
{
    mutex->lock();
    unsigned int out = msgs.count();
    mutex->unlock();
    return out;
}

bool mavlink_manager::is_new(mavlink_message_t* new_msg)
{
    unsigned int i;
    return is_new(new_msg, i);
}

bool mavlink_manager::is_new(mavlink_message_t* new_msg, unsigned int& i)
{
    return !get_ind(i, new_msg->sysid, mavlink_enums::mavlink_component_id(new_msg->compid));
}
bool mavlink_manager::get_ind(unsigned int& i, uint8_t sys_id_, mavlink_enums::mavlink_component_id mav_component_)
{
    mutex->lock();
    for(i = 0; i < msgs.count(); i++)
    {
        if (sys_id_ == msgs[i]->sysid && mav_component_ == msgs[i]->compid)
        {
            mutex->unlock();
            return true;
        }
    }
    mutex->unlock();
    return false;
}

QVector<QString> mavlink_manager::get_message_names(uint8_t sysid, mavlink_enums::mavlink_component_id compid)
{
    QVector<QString> result;
    for (auto *aggregator : msgs)
        if (aggregator->sysid == sysid && aggregator->compid == compid) result = aggregator->messageNames();
    return result;
}

QVector<uint8_t> mavlink_manager::get_sysids(void)
{
    QVector<uint8_t> sysid_list;
    foreach (mavlink_data_aggregator* msg_aggr, msgs)
    {
        bool is_old_ = false;
        foreach (uint8_t sysid, sysid_list)
        {
            if (sysid == msg_aggr->sysid)
            {
                is_old_ = true;
                break;
            }
        }
        if (!is_old_) sysid_list.push_back(msg_aggr->sysid);
    }
    return sysid_list;
}
QVector<mavlink_enums::mavlink_component_id> mavlink_manager::get_compids(uint8_t sysid)
{
    QVector<mavlink_enums::mavlink_component_id> compid_list;
    foreach (mavlink_data_aggregator* msg_aggr, msgs)
    {
        if (msg_aggr->sysid == sysid)
        {
            bool is_old_ = false;
            foreach (mavlink_enums::mavlink_component_id compid, compid_list)
            {
                if (compid == msg_aggr->compid)
                {
                    is_old_ = true;
                    break;
                }
            }
            if (!is_old_) compid_list.push_back(msg_aggr->compid);
        }
    }
    return compid_list;
}

bool mavlink_manager::update(mavlink_message_t &message, qint64 msg_time_stamp)
{
    unsigned int matching_entry;
    auto *msg_cast_ = &message;

    if (is_new(msg_cast_, matching_entry))
    {
        bool sysid_is_old = false, compid_is_old = false;
        if (msgs.count() > 0)
        {
            foreach (mavlink_data_aggregator* msg_aggr, msgs)
            {
                if (msg_aggr->sysid == msg_cast_->sysid)
                {
                    sysid_is_old = true;
                    if (msg_aggr->compid == msg_cast_->compid)
                    {
                        compid_is_old = true;
                        break;
                    }
                }
            }
        }

        mavlink_data_aggregator* new_msg_aggregator = new mavlink_data_aggregator(this, msg_cast_->sysid, mavlink_enums::mavlink_component_id(msg_cast_->compid));
        // Publish new rows after the aggregator has been added to msgs.
        connect(new_msg_aggregator, &mavlink_data_aggregator::updated, this, &mavlink_manager::relay_updated, Qt::QueuedConnection);

        if (new_msg_aggregator->update(*msg_cast_, msg_time_stamp))
        {
            // Append samples for any tagged fields from this message
            appendTaggedSamplesFromMessage(msg_cast_, msg_time_stamp);
            mutex->lock();
            msgs.push_back(new_msg_aggregator);            
            mutex->unlock();

            if (!sysid_is_old) emit sysid_list_changed(get_sysids());
            if (!compid_is_old) emit compid_list_changed(msg_cast_->sysid, get_compids(msg_cast_->sysid));


            return true;
        }
        else delete new_msg_aggregator;
    }
    else
    {
        const bool res = msgs[matching_entry]->update(*msg_cast_, msg_time_stamp);
        appendTaggedSamplesFromMessage(msg_cast_, msg_time_stamp);
        return res;
    }
    return false;
}
void mavlink_manager::relay_updated(uint8_t sysid_out, mavlink_enums::mavlink_component_id compid_out, QString msg_name)
{
    emit updated(sysid_out, compid_out, msg_name);
}

bool mavlink_manager::toggle_arm_state(QString port, uint8_t system, mavlink_enums::mavlink_component_id component, bool armed, bool force)
{
    return send_vehicle_command(port, system, component, MAV_CMD_COMPONENT_ARM_DISARM, armed ? 1.0f : 0.0f, force ? 21196.0f : 0.0f, 0);
}
bool mavlink_manager::send_mode_command(QString port, uint8_t system, mavlink_enums::mavlink_component_id component,
                                      uint16_t command, float p1, float p2, float p3)
{
    if (command != MAV_CMD_REQUEST_MESSAGE && command != MAV_CMD_DO_SET_MODE && command != MAV_CMD_DO_SET_STANDARD_MODE) return false;
    return send_vehicle_command(port,system,component,command,p1,p2,p3);
}
bool mavlink_manager::send_vehicle_command(QString port,uint8_t system,mavlink_enums::mavlink_component_id component,
    uint16_t command,float p1,float p2,float p3)
{
    if (!(emit target_available(port,system,component))) return false;
    if (command != MAV_CMD_REQUEST_MESSAGE) {
        mavlink_message_t message{}; QVector<qint64> timestamps;
        if (!get_msg(system,component,"HEARTBEAT",message,timestamps)) return false;
        mavlink_heartbeat_t heartbeat{};mavlink_msg_heartbeat_decode(&message,&heartbeat);
        if (heartbeat.autopilot == MAV_AUTOPILOT_INVALID || heartbeat.type == MAV_TYPE_GCS) return false;
    }
    kgroundcontrol_settings settings; emit get_kgroundcontrol_settings(&settings);
    mavlink_message_t message{};
    mavlink_msg_command_long_pack(settings.sysid,settings.compid,&message,system,static_cast<uint8_t>(component),command,0,p1,p2,p3,0,0,0,0);
    if ((emit write_message(port,&message)) <= 0) return false;
    if(command!=MAV_CMD_REQUEST_MESSAGE) reports_->noteCommand(emit connection_id(port),system,static_cast<uint8_t>(component),command,p1,p2,p3);
    return true;
}
bool mavlink_manager::get_msg(uint8_t sys_id_, mavlink_enums::mavlink_component_id mav_component_, const QString &msg_name, mavlink_message_t &msg_out, QVector<qint64> &timestamps_out)
{
    unsigned int i;
    if (get_ind(i, sys_id_, mav_component_))
    {
        mutex->lock();
        const bool found = msgs[i]->get_msg(msg_name, msg_out, timestamps_out);
        mutex->unlock();
        return found;
    }
    return false;
}

void mavlink_manager::update_kgroundcontrol_settings(kgroundcontrol_settings* kground_control_settings_in_)
{
    mutex->lock();
    kgroundcontrol_settings_ = *kground_control_settings_in_;
    reports_->configure(kgroundcontrol_settings_.vehicle_report_history_limit, kgroundcontrol_settings_.sysid,
                        kgroundcontrol_settings_.compid, kgroundcontrol_settings_.auto_fetch_parameters);
    mutex->unlock();
}




namespace {
// A stream keeps its rate filter across repaints. Only visible rows are painted.
class StreamItem final : public QListWidgetItem
{
public:
    StreamItem(uint8_t system, mavlink_enums::mavlink_component_id component, const QString &name)
        : QListWidgetItem(name), sysid(system), compid(component)
    {
        setToolTip(name);
        setData(Qt::UserRole, QStringLiteral("0.0 Hz"));
    }

    void updateRate(const QVector<qint64> &samples, qint64 now)
    {
        const double rate = receiveRate(samples, now);
        if (displayedHz_ == rate) return;
        displayedHz_ = rate;
        setData(Qt::UserRole, QString::number(rate, 'f', 1) + QStringLiteral(" Hz"));
    }

    const uint8_t sysid;
    const mavlink_enums::mavlink_component_id compid;
    mavlink_message_t message{};

private:
    double receiveRate(const QVector<qint64> &samples, qint64 nowMs);
    qint64 lastArrivalMs_ = -1;
    double filteredHz_ = 0;
    double displayedHz_ = 0;
    qint64 lastDisplayMs_ = -1;
    qint64 settleUntilMs_ = -1;
};

class StreamRow final : public QStyledItemDelegate
{
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &) const override
    {
        return {1, option.fontMetrics.height() + 22};
    }

    void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        const bool selected = option.state & QStyle::State_Selected;
        const bool hover = option.state & QStyle::State_MouseOver;
        const auto &palette = option.palette;
        const auto area = option.rect.adjusted(10, 0, -10, 0);
        const auto rate = index.data(Qt::UserRole).toString();
        const int width = area.width() - option.fontMetrics.horizontalAdvance(rate) - 12;
        painter->save();
        painter->fillRect(option.rect, selected ? palette.highlight() : hover ? palette.midlight() : palette.button());
        painter->setPen(palette.color(selected ? QPalette::HighlightedText : QPalette::ButtonText));
        painter->drawText(area, Qt::AlignVCenter | Qt::AlignLeft,
                          option.fontMetrics.elidedText(index.data().toString(), Qt::ElideRight, width));
        painter->drawText(area, Qt::AlignVCenter | Qt::AlignRight, rate);
        painter->restore();
    }
};

double StreamItem::receiveRate(const QVector<qint64>& samples, qint64 nowMs)
{
    const int end = samples.size() - 1;
    if (end > 0 && samples.last() != lastArrivalMs_) {
        const qint64 last = samples.last();
        // Use at least ten intervals for slow streams and up to the full
        // timestamp buffer for fast streams. Count intervals, not packets.
        auto rate = [&](int periods, qint64 windowMs) {
            int first = end - 1;
            while (first > 0 && (end - first < periods || last - samples[first] < windowMs))
                --first;
            const auto elapsed = last - samples[first];
            return elapsed > 0 ? 1000.0 * (end - first) / elapsed : 0.0;
        };
        const double average = rate(10, 1500);
        const double recent = rate(4, 300);
        // A sustained step should not have to wait for the longer window.
        const bool changed = std::abs(recent - average) > 0.30 * average;
        const double measured = changed ? recent : average;
        if (measured > 0) {
            const auto elapsed = last - lastArrivalMs_;
            const bool reset = lastArrivalMs_ < 0 || elapsed <= 0 || filteredHz_ == 0;
            // Keep the short time constant through the end of a rate transition.
            if (std::abs(measured - filteredHz_) > 0.25 * measured)
                settleUntilMs_ = last + 600;
            const double tau = last < settleUntilMs_ ? 120.0 : std::max(3000.0, 3000.0 / measured);
            const double weight = reset ? 1.0 : -std::expm1(-elapsed / tau);
            filteredHz_ += weight * (measured - filteredHz_);
            lastArrivalMs_ = last;
        }
    }
    if (filteredHz_ <= 0) return 0;
    const double overdue = nowMs - lastArrivalMs_ - std::max(800.0, 3000.0 / filteredHz_);
    const double estimate = overdue > 0 ? filteredHz_ * std::exp(-overdue / 180.0) : filteredHz_;
    const double delta = std::abs(estimate - displayedHz_);
    // Hold the last digit through small fluctuations. Large changes and
    // stopped streams bypass the half-second refresh limit.
    if (overdue <= 0 && displayedHz_ > 0 && delta < displayedHz_ * 0.15 &&
        (delta < std::max(0.07, displayedHz_ * 0.01) || nowMs - lastDisplayMs_ < 500))
        return displayedHz_;
    lastDisplayMs_ = nowMs;
    return std::round(estimate * 10.0) / 10.0;
}

} // namespace

// Build a stable path for a tree item based on its ancestry
static QString itemPath(QTreeWidgetItem* item)
{
    QStringList parts;
    for (QTreeWidgetItem* it = item; it; it = it->parent()) {
        parts.prepend(it->data(0, Qt::UserRole).isValid() ? it->data(0, Qt::UserRole).toString() : it->text(0));
    }
    return parts.join("/");
}

// New messages open immediately. Remember explicit collapses as well as
// expanded arrays when the selection changes.
static QHash<QString, bool> expansionState(QTreeWidget *tree)
{
    QHash<QString, bool> state;
    for (QTreeWidgetItemIterator it(tree); *it; ++it)
        if ((*it)->childCount()) state.insert(itemPath(*it), (*it)->isExpanded());
    return state;
}

// Helper to check numeric types (excluding char)
static inline bool isNumericMavType(uint8_t t)
{
    switch (t) {
    case MAVLINK_TYPE_UINT8_T:
    case MAVLINK_TYPE_INT8_T:
    case MAVLINK_TYPE_UINT16_T:
    case MAVLINK_TYPE_INT16_T:
    case MAVLINK_TYPE_UINT32_T:
    case MAVLINK_TYPE_INT32_T:
    case MAVLINK_TYPE_UINT64_T:
    case MAVLINK_TYPE_INT64_T:
    case MAVLINK_TYPE_FLOAT:
    case MAVLINK_TYPE_DOUBLE:
        return true;
    default:
        return false;
    }
}

static QList<QTreeWidgetItem*> detailMessageRoots(QTreeWidget* tree)
{
    QList<QTreeWidgetItem*> roots;
    for (int i = 0; i < tree->topLevelItemCount(); ++i) {
        auto* root = tree->topLevelItem(i);
        if (root->text(0) == "DEBUG_FLOAT_ARRAY") {
            for (int j = 0; j < root->childCount(); ++j) roots.append(root->child(j));
        } else roots.append(root);
    }
    return roots;
}

// Fast path: update only Value cells, keep Plot checkbox widgets intact
static void updateDetailTreeValues(QTreeWidget* tree, const QVector<QPair<QString, mavlink_message_t>>& entries)
{
    if (!tree) return;
    const auto roots = detailMessageRoots(tree);
    if (roots.size() != entries.size()) return;
    for (int mIdx = 0; mIdx < entries.size(); ++mIdx) {
        QTreeWidgetItem* root = roots[mIdx];
        if (!root) continue;
        const mavlink_message_t& m = entries[mIdx].second;
        const mavlink_message_info_t* mi = mavlink_get_message_info(const_cast<mavlink_message_t*>(&m));
        if (!mi) continue;
        for (unsigned i = 0; i < mi->num_fields; ++i) {
            const mavlink_field_info_t* f = &mi->fields[i];
            QTreeWidgetItem* item = root->child(static_cast<int>(i));
            if (!item) continue;
            if (f->array_length == 0) {
                const QString v = mavlink_data_aggregator::print_one_field(const_cast<mavlink_message_t*>(&m), f, 0);
                if (item->text(1) != v) item->setText(1, v);
            } else {
                for (int idx = 0; idx < f->array_length; ++idx) {
                    QTreeWidgetItem* child = item->child(idx);
                    if (!child) continue;
                    const QString v = mavlink_data_aggregator::print_one_field(const_cast<mavlink_message_t*>(&m), f, idx);
                    if (child->text(1) != v) child->setText(1, v);
                }
            }
        }
    }
}

// Populate a QTreeWidget with hierarchical fields for one or more MAVLink messages, with a Plot checkbox column
static void fillDetailTree(QTreeWidget* tree, const QVector<QPair<QString, mavlink_message_t>>& entries)
{
    if (!tree) return;
    // If titles match, only update Value cells and return (preserve checkboxes & scroll)
    QStringList oldTitles; for (auto* root : detailMessageRoots(tree)) oldTitles << root->text(0);
    QStringList newTitles; for (const auto& p : entries) newTitles << p.first;
    if (!oldTitles.isEmpty() && oldTitles == newTitles) { updateDetailTreeValues(tree, entries); return; }

    // Save expanded state and scroll position
    const auto expanded = expansionState(tree);
    const int vScroll = tree->verticalScrollBar()->value();
    tree->setUpdatesEnabled(false);
    const QSignalBlocker blocker(tree);
    tree->clear();

    auto header = [tree, &expanded](QTreeWidgetItem *root) {
        root->setFirstColumnSpanned(true);
        root->setBackground(0, tree->palette().button());
        root->setForeground(0, tree->palette().buttonText());
        auto font = tree->font();
        font.setBold(true);
        root->setFont(0, font);
        root->setExpanded(expanded.value(itemPath(root), true));
    };
    QTreeWidgetItem* debugRoot = nullptr;
    auto addMessage = [&](const QString& title, const mavlink_message_t& m) {
        const mavlink_message_info_t* mi = mavlink_get_message_info(const_cast<mavlink_message_t*>(&m));
        if (!mi) return;
        QTreeWidgetItem* root = nullptr;
        // Always create a header item for consistency (even single message)
        if (m.msgid == MAVLINK_MSG_ID_DEBUG_FLOAT_ARRAY) {
            if (!debugRoot) {
                debugRoot = new QTreeWidgetItem(tree);
                debugRoot->setText(0, "DEBUG_FLOAT_ARRAY");
                header(debugRoot);
            }
            root = new QTreeWidgetItem(debugRoot);
        } else root = new QTreeWidgetItem(tree);
        root->setText(0, title);
        root->setData(0, Qt::UserRole, mavlinkPlotPrefix(m));
        header(root);

        for (unsigned i = 0; i < mi->num_fields; ++i)
        {
            const mavlink_field_info_t* f = &mi->fields[i];
            auto *item = new QTreeWidgetItem(root);
            item->setText(0, QString::fromLatin1(f->name));

            if (f->array_length == 0)
            {
                QString v = mavlink_data_aggregator::print_one_field(const_cast<mavlink_message_t*>(&m), f, 0);
                item->setText(1, v);
                // Add checkbox for numeric scalars via widget for reliable interaction
                if (isNumericMavType(f->type)) {
                    const QString fieldPath = QString::fromLatin1(f->name);
                    const auto definition = mavlinkPlotDefinition(m, fieldPath);
                    QCheckBox* cb = plot_signal_ui_helpers::createPlotCheckBox(tree, definition.id, definition.label);
                    tree->setItemWidget(item, 2, cb);
                }
            }
            else
            {
                item->setExpanded(expanded.value(itemPath(item), false));
                // For arrays: no checkbox on the group, but add on each numeric element
                for (int idx = 0; idx < f->array_length; ++idx)
                {
                    QTreeWidgetItem* child = new QTreeWidgetItem(item);
                    child->setText(0, QString("[%1]").arg(idx));
                    QString v = mavlink_data_aggregator::print_one_field(const_cast<mavlink_message_t*>(&m), f, idx);
                    child->setText(1, v);
                    if (isNumericMavType(f->type)) {
                        const QString fieldPath = QString::fromLatin1(f->name) + QString("[%1]").arg(idx);
                        const auto definition = mavlinkPlotDefinition(m, fieldPath);
                        QCheckBox* cb = plot_signal_ui_helpers::createPlotCheckBox(tree, definition.id, definition.label);
                        tree->setItemWidget(child, 2, cb);
                    }
                }
            }
        }

    };
    for (const auto &entry : entries)
        addMessage(entry.first, entry.second);
    tree->setUpdatesEnabled(true);
    if (tree->verticalScrollBar()) tree->verticalScrollBar()->setValue(vScroll);
}


MavlinkInspector::MavlinkInspector(QWidget *parent)
    : QWidget(parent)
    , ui(new Ui::MavlinkInspector)
{
    ui->setupUi(this);
    setWindowFlags(Qt::Window);
    setWindowIcon(QIcon(":/resources/Images/Logo/KGC_Logo.png"));
    flight_modes_ = new FlightModeControls(ui->vehicle_commands_content);
    widget_helpers::setCommandButtonActive(ui->btn_arm, false);
    widget_helpers::setCommandButtonActive(ui->btn_disarm, false);
    auto *modeScroll = new QScrollArea(ui->vehicle_commands_content);
    modeScroll->setObjectName("flightModesScroll");
    modeScroll->setWidgetResizable(true);
    modeScroll->setFrameShape(QFrame::NoFrame);
    modeScroll->setMinimumHeight(90);
    modeScroll->setWidget(flight_modes_);
    ui->verticalLayout_5->addWidget(modeScroll, 1);
    auto *commandReports = ui->commandReportsSplitter;
    vehicle_reports_ = new VehicleReportsView(commandReports);
    commandReports->addWidget(vehicle_reports_);
    commandReports->setStretchFactor(0, 1); commandReports->setStretchFactor(1, 2);
    commandReports->setSizes({260, 420});
    connect(vehicle_reports_->findChild<CollapsibleGroup *>("vehicleReportsGroup"), &CollapsibleGroup::collapsedChanged, commandReports, [commandReports](bool collapsed) {
        if (!collapsed) commandReports->setSizes({260, 420});
    });
    vehicle_reports_->setLinkNameResolver([this](quint64 id) { return emit connection_name(id); });
    connect(flight_modes_, &FlightModeControls::sendCommand, this,
            [this](QString port, uint8_t system, uint8_t component, uint16_t command, float p1, float p2, float p3) {
        return emit send_mode_command(port, system, static_cast<mavlink_enums::mavlink_component_id>(component), command, p1, p2, p3);
    });
    connect(flight_modes_, &FlightModeControls::bindingAssigned, this, [this](const ButtonInput &input) {
        if (arm_input_.valid() && arm_input_ == input) bind_input(true, false);
        if (disarm_input_.valid() && disarm_input_ == input) bind_input(false, false);
    });
    auto *inputs = ButtonInputs::instance();
    connect(inputs, &ButtonInputs::pressed, this, [this, inputs](const ButtonInput &input) {
        if (!isVisible() || !ui->groupBox_vehicle_commands->isEnabled() || inputs->capturing()) return;
        if (arm_input_.valid() && input == arm_input_) on_btn_arm_clicked();
        else if (disarm_input_.valid() && input == disarm_input_) on_btn_disarm_clicked();
    });
    connect(inputs, &ButtonInputs::deviceRemoved, this, [this](int id) {
        if ((arm_input_.kind == ButtonInput::Joystick || arm_input_.kind == ButtonInput::Hat) && arm_input_.device == id)
            bind_input(true, false);
        if ((disarm_input_.kind == ButtonInput::Joystick || disarm_input_.kind == ButtonInput::Hat) && disarm_input_.device == id)
            bind_input(false, false);
    });
    ui->streams->setItemDelegate(new StreamRow(ui->streams));
    ui->streams->setMouseTracking(true);
    // Keep controls stationary when the details pane opens and closes.
    ui->splitter_main->setStretchFactor(0, 0);
    ui->splitter_main->setStretchFactor(1, 1);
    ui->splitter_main->setStretchFactor(2, 1);
    ui->splitter_main->setSizes({390, 360, 430});
    auto *fields = ui->tree_msg_browser;
    fields->hide();
    fields->setIndentation(16);
    fields->setStyleSheet("QTreeWidget::item { padding: 9px 4px; border-bottom: 1px solid palette(mid); }");
    fields->header()->setStretchLastSection(false);
    fields->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    fields->header()->setSectionResizeMode(1, QHeaderView::Stretch);
    fields->header()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    connect(ui->streams, &QListWidget::itemSelectionChanged, this, &MavlinkInspector::updateStreams);
    connect(fields, &QTreeWidget::itemClicked, this, [](QTreeWidgetItem *item, int) {
        if (item->childCount()) item->setExpanded(!item->isExpanded());
    });
    mutex = new QMutex;


    // Refresh only the view. A GUI timer coalesces missed frames instead of
    // queuing work while the window is busy. Selection changes refresh immediately.
    auto *refresh = new QTimer(this);
    connect(refresh, &QTimer::timeout, this, &MavlinkInspector::updateStreams);
    refresh->start(33);

    refresh_connection_target();
    connect(ui->cmbx_port_name, &QComboBox::currentTextChanged, this, &MavlinkInspector::refresh_connection_target);
    // Sync Plot checkboxes with Plotting Manager actions (e.g., when a tag is removed there)
    connect(&PlotSignalRegistry::instance(), &PlotSignalRegistry::signalsChanged, this, [this]{
        if (!ui->tree_msg_browser) return;
        plot_signal_ui_helpers::syncPlotCheckBoxes(ui->tree_msg_browser);
    });

}

MavlinkInspector::~MavlinkInspector()
{
    delete mutex;
    delete ui;
}

void MavlinkInspector::closeEvent(QCloseEvent *event)
{
    for (auto *dialog : findChildren<KeyBindDialog *>()) dialog->reject();
    bind_input(true, false);
    bind_input(false, false);
    flight_modes_->clearBindings();
    QWidget::closeEvent(event);
}

void MavlinkInspector::refresh_sources()
{
    const QString oldSystem = ui->cmbx_sysid->currentText();
    const QString oldComponent = ui->cmbx_compid->currentText();
    QStringList systems;
    for (auto id : emit get_sysids()) systems.append(QString::number(id));
    const auto recent = emit preferred_target(0, -1);
    source_selection::sync_target(ui->cmbx_sysid, systems, QString::number(recent.system));
    QStringList components;
    if (ui->cmbx_sysid->currentIndex() >= 0)
        for (auto id : emit get_compids(ui->cmbx_sysid->currentText().toUInt()))
            components.append(mavlink_enums::component_label(id));
    const int systemId = ui->cmbx_sysid->currentText().toInt();
    const auto match = systemId == recent.system ? recent : emit preferred_target(systemId, -1);
    source_selection::sync_target(ui->cmbx_compid, components,
        mavlink_enums::component_label(static_cast<mavlink_enums::mavlink_component_id>(match.component)));
    if (oldSystem != ui->cmbx_sysid->currentText() || oldComponent != ui->cmbx_compid->currentText()
        || systems.isEmpty() || components.isEmpty()) {
        clear_msg_list_container();
        old_heartbeat = {};
        have_heartbeat_ = false;
        heartbeat_target_.clear();
    }
    mavlink_enums::mavlink_component_id component{};
    if (ui->cmbx_sysid->currentIndex() >= 0 &&
        mavlink_enums::get_compid(component, ui->cmbx_compid->currentText())) {
        const auto system = static_cast<uint8_t>(ui->cmbx_sysid->currentText().toUInt());
        for (const auto &name : emit get_message_names(system, component))
            if (!names.contains(name)) addStream(system, component, name);
    }
    refresh_connection_target();
}

void MavlinkInspector::observe_source_message(quint64 source, const mavlink_message_t &message)
{
    mavlink_enums::mavlink_component_id component{};
    if (message.msgid == MAVLINK_MSG_ID_HEARTBEAT && source == (emit connection_id(ui->cmbx_port_name->currentText())) &&
        message.sysid == ui->cmbx_sysid->currentText().toUInt() &&
        mavlink_enums::get_compid(component, ui->cmbx_compid->currentText()) && message.compid == static_cast<uint8_t>(component)) {
        mavlink_msg_heartbeat_decode(&message, &old_heartbeat);
        heartbeat_target_ = QString::number(source) + "/" + QString::number(message.sysid) + "/" + QString::number(message.compid);
        have_heartbeat_ = true;
        refresh_connection_target();
        update_arm_state();
    }
    flight_modes_->observe(source, message);
}

bool MavlinkInspector::process_new_msg(uint8_t sysid_, mavlink_enums::mavlink_component_id compid_, QString msg_name)
{
    // Availability comes from the manager snapshot, not delayed message notifications.
    if (!(emit get_sysids()).contains(sysid_) || !(emit get_compids(sysid_)).contains(compid_)) return false;
    if (ui->cmbx_sysid->currentText().toUInt() != sysid_ ||
        ui->cmbx_compid->currentText() != mavlink_enums::component_label(compid_) || msg_name.isEmpty()) return false;
    if (!names.contains(msg_name)) addStream(sysid_, compid_, msg_name);
    return true;
}

void MavlinkInspector::addStream(uint8_t sysid_, mavlink_enums::mavlink_component_id compid_, QString msg_name)
{
    names.insert(msg_name);
    ui->streams->addItem(new StreamItem(sysid_, compid_, msg_name));
}

void MavlinkInspector::updateStreams()
{
    if (!isVisible()) return;
    QVector<QPair<QString, mavlink_message_t>> detail_entries;
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    for (int row = 0; row < ui->streams->count(); ++row) {
        auto *item = static_cast<StreamItem *>(ui->streams->item(row));
        QVector<qint64> samples;
        emit request_get_msg(item->sysid, item->compid, item->text(), item->message, samples);
        item->updateRate(samples, now);
        if (item->isSelected() && item->message.sysid) {
            const auto &mcache = item->message;
            if (mcache.msgid == MAVLINK_MSG_ID_DEBUG_FLOAT_ARRAY) {
                const auto arrays = emit request_debug_arrays(item->sysid, item->compid);
                for (auto it = arrays.cbegin(); it != arrays.cend(); ++it) {
                    char name[10]{};
                    mavlink_msg_debug_float_array_get_name(&it->message, name);
                    int length = 0;
                    while (length < 10 && name[length] != '\0') ++length;
                    const QString label = QString::fromLatin1(name, length);
                    const QString title = QString::number(it.key()) + (label.isEmpty() ? QString() : ": " + label);
                    detail_entries.append(qMakePair(title, it->message));
                }
            } else {
                detail_entries.append(qMakePair(item->text(), mcache));
            }
        }
    }

    auto *tree = ui->tree_msg_browser;
    if (detail_entries.isEmpty()) {
        if (!tree->isHidden()) {
            tree->hide();
            tree->clear();
        }
    } else {
        fillDetailTree(tree, detail_entries);
        if (tree->isHidden()) tree->show();
    }
}

void MavlinkInspector::update_arm_state(void)
{
    const bool armed = old_heartbeat.base_mode & MAV_MODE_FLAG_SAFETY_ARMED;
    widget_helpers::setCommandButtonActive(ui->btn_arm, have_heartbeat_ && armed);
    widget_helpers::setCommandButtonActive(ui->btn_disarm, have_heartbeat_ && !armed);
}

void MavlinkInspector::on_btn_clear_clicked()
{
    clear_sysid_list();
    clear_compid_list();
    clear_msg_list_container();

    emit clear_mav_manager();
}

void MavlinkInspector::on_cmbx_sysid_currentTextChanged(const QString &)
{
    clear_compid_list();
    ui->cmbx_compid->setProperty("selectedSource", QVariant());
    clear_msg_list_container();
    refresh_sources();
}

void MavlinkInspector::on_cmbx_compid_currentTextChanged(const QString &)
{
    clear_msg_list_container();
    refresh_sources();
}

void MavlinkInspector::clear_sysid_list(void)
{
    const QSignalBlocker blocker(ui->cmbx_sysid);
    ui->cmbx_sysid->clear();
}
void MavlinkInspector::clear_compid_list(void)
{
    const QSignalBlocker blocker(ui->cmbx_compid);
    ui->cmbx_compid->clear();
}
void MavlinkInspector::clear_msg_list_container(void)
{
    const QSignalBlocker blocker(ui->streams);
    ui->streams->clear();
    names.clear();
    ui->tree_msg_browser->clear();
    ui->tree_msg_browser->hide();
}

void MavlinkInspector::on_btn_arm_clicked()
{
    mutex->lock();
    mavlink_enums::mavlink_component_id comp_id;
    if (ui->cmbx_port_name->currentIndex() >= 0 && ui->cmbx_sysid->currentIndex() >= 0 &&
        mavlink_enums::get_compid(comp_id, ui->cmbx_compid->currentText()))
    {
        emit toggle_arm_state(\
            ui->cmbx_port_name->currentText(),\
            ui->cmbx_sysid->currentText().toUInt(),\
            comp_id,\
            true,\
            ui->checkBox_arm_force->isChecked());
    }
    mutex->unlock();
}


void MavlinkInspector::on_btn_disarm_clicked()
{
    mutex->lock();
    mavlink_enums::mavlink_component_id comp_id;
    if (ui->cmbx_port_name->currentIndex() >= 0 && ui->cmbx_sysid->currentIndex() >= 0 &&
        mavlink_enums::get_compid(comp_id, ui->cmbx_compid->currentText()))
    {
        emit toggle_arm_state(\
            ui->cmbx_port_name->currentText(),\
            ui->cmbx_sysid->currentText().toUInt(),\
            comp_id,\
            false,\
            ui->checkBox_disarm_force->isChecked());
    }
    mutex->unlock();
}




void MavlinkInspector::refresh_connection_target()
{
    const auto ports = emit get_port_names();
    mavlink_enums::mavlink_component_id component{};
    const bool componentSelected = ui->cmbx_compid->currentIndex() >= 0 &&
        mavlink_enums::get_compid(component, ui->cmbx_compid->currentText());
    const int system = ui->cmbx_sysid->currentText().toInt();
    QString preferred;
    if (system && componentSelected && ui->cmbx_port_name->currentIndex() < 0)
        preferred = (emit preferred_target(system, int(component))).port;
    source_selection::sync_target(ui->cmbx_port_name, ports, preferred, system && componentSelected);
    const bool reachable = ui->cmbx_port_name->currentIndex() >= 0 &&
        ui->cmbx_sysid->currentIndex() >= 0 && componentSelected &&
        (emit target_available(ui->cmbx_port_name->currentText(), ui->cmbx_sysid->currentText().toUInt(), component));
    vehicle_reports_->setTarget(ui->cmbx_sysid->currentIndex() >= 0 ? ui->cmbx_sysid->currentText().toInt() : -1,
        componentSelected ? static_cast<int>(component) : -1);
    const quint64 connection = emit connection_id(ui->cmbx_port_name->currentText());
    const QString target = QString::number(connection) + "/" + ui->cmbx_sysid->currentText() + "/" + QString::number(static_cast<uint8_t>(component));
    if (reachable) {
        mavlink_message_t heartbeat{};
        QVector<qint64> timestamps;
        if (emit request_get_msg(ui->cmbx_sysid->currentText().toUInt(), component, "HEARTBEAT", heartbeat, timestamps)) {
            mavlink_msg_heartbeat_decode(&heartbeat, &old_heartbeat);
            have_heartbeat_ = true;
            heartbeat_target_ = target;
        }
    }
    const bool available = reachable && have_heartbeat_ && heartbeat_target_ == target &&
        old_heartbeat.autopilot != MAV_AUTOPILOT_INVALID && old_heartbeat.type != MAV_TYPE_GCS;
    ui->groupBox_vehicle_commands->setVisible(true);
    ui->groupBox_vehicle_commands->setTitle(available ? "Vehicle Commands" : "Vehicle Commands: UNAVAILABLE");
    ui->vehicle_commands_content->setVisible(available);
    ui->groupBox_vehicle_commands->setMaximumHeight(available ? QWIDGETSIZE_MAX : ui->groupBox_vehicle_commands->sizeHint().height());
    ui->groupBox_vehicle_commands->setEnabled(available);
    ui->btn_arm->setEnabled(available);
    ui->btn_disarm->setEnabled(available);
    const QString unavailable = available ? QString() : QStringLiteral("Select an enabled port that has received telemetry from this vehicle/component.");
    ui->btn_arm->setToolTip(unavailable);
    ui->btn_disarm->setToolTip(unavailable);
    flight_modes_->setTarget(ui->cmbx_port_name->currentText(), connection,
        ui->cmbx_sysid->currentText().toUInt(), ui->cmbx_compid->currentIndex() >= 0 ? static_cast<uint8_t>(component) : 0, available);
    update_arm_state();
}

void MavlinkInspector::on_checkBox_arm_bind_clicked(bool checked)
{
    bind_input(true, checked);
}


void MavlinkInspector::on_checkBox_disarm_bind_clicked(bool checked)
{
    bind_input(false, checked);
}

void MavlinkInspector::bind_input(bool arm, bool checked)
{
    auto *box = arm ? ui->checkBox_arm_bind : ui->checkBox_disarm_bind;
    auto &binding = arm ? arm_input_ : disarm_input_;
    binding = {};
    box->setChecked(false);
    box->setToolTip("Bind a keyboard, mouse, joystick or controller button for this window only.");
    if (!checked) return;
    auto *dialog = new KeyBindDialog(this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    connect(dialog, &KeyBindDialog::inputSelected, this, [this, arm, box](const ButtonInput &input) {
        // One input cannot arm and disarm the same window simultaneously.
        if (input == (arm ? disarm_input_ : arm_input_)) bind_input(!arm, false);
        flight_modes_->clearBindingFor(input);
        (arm ? arm_input_ : disarm_input_) = input;
        box->setToolTip(input.label);
        box->setChecked(true);
    });
    dialog->show();
}

