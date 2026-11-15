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

#include "source_selection.h"
#include "active_command_button.h"
#include "mavlink_communication/mavlink_inspector.h"
#include "hardware_io/joystick_manager.h"
#include "ui_mavlink_inspector.h"
#include "ui_mavlink_inspector_msg.h"
#include "mavlink_communication/keybinddialog.h"
#include "default_ui_config.h"
// Plotting registry for globally tagged signals
#include "plot/plot_signal_registry.h"
#include "plot/plot_signal_ui_helpers.h"

#include <QPushButton>
#include <QDebug>
#include <QDateTime>
#include <QErrorMessage>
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

template <typename mav_type_in>
mavlink_processor<mav_type_in>::mavlink_processor()
{

}

template <typename mav_type_in>
mavlink_processor<mav_type_in>::~mavlink_processor()
{
    if (msg != NULL) delete msg;
    if (mutex != NULL) delete mutex;
}

template <typename mav_type_in>
bool mavlink_processor<mav_type_in>::exists(void)
{
    return msg != NULL;
}

template <typename mav_type_in>
void mavlink_processor<mav_type_in>::update_msg(mav_type_in& new_msg, qint64 new_msg_timestamp)
{
    if (mutex == NULL) mutex = new QMutex;
    mutex->lock();
    if (msg == NULL)
    {
        msg = new mav_type_in;
    }

    std::memcpy(msg, &new_msg, sizeof(new_msg));
    timestamp_ms = new_msg_timestamp;
    // timestamps.enqueue(timestamp);
    mutex->unlock();
}
template <typename mav_type_in>
bool mavlink_processor<mav_type_in>::get_msg(mav_type_in& msg_out, qint64 &msg_timestamp_out)
{
    if (msg == NULL || mutex == NULL) return false;
    mutex->lock();
    std::memcpy(&msg_out, msg, sizeof(*msg));
    msg_timestamp_out = timestamp_ms;
    mutex->unlock();
    return true;
}
template <typename mav_type_in>
bool mavlink_processor<mav_type_in>::get_msg(mav_type_in& msg_out)
{
    if (msg == NULL || mutex == NULL) return false;
    mutex->lock();
    std::memcpy(&msg_out, msg, sizeof(*msg));
    mutex->unlock();
    return true;
}




mavlink_data_aggregator::mavlink_data_aggregator(QObject* parent, uint8_t sysid_in, mavlink_enums::mavlink_component_id compid_in)
    : QObject(parent), sysid(sysid_in), compid(compid_in)
{
    mutex = new QMutex;
}
mavlink_data_aggregator::~mavlink_data_aggregator()
{
    while (msgs.count()) delete msgs.takeLast();
    while (timestamps.count()) delete timestamps.takeLast();
    delete mutex;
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

QString mavlink_data_aggregator::print_field(mavlink_message_t* msg, const mavlink_field_info_t* f)
{
    QString txt;
    txt += QString(f->name) + ": ";
    if (f->array_length == 0) {
        txt += print_one_field(msg, f, 0) + " ";
    }
    else {
        unsigned i;
        /* print an array */
        if (f->type == MAVLINK_TYPE_CHAR) {
            std::string txt_(300, '\0');
            std::sprintf(txt_.data(), "'%.*s'", f->array_length,
                         f->wire_offset + (const char*)_MAV_PAYLOAD(msg));
            txt += std::string(txt_.c_str());

        }
        else {
            txt += "[ ";
            for (i = 0; i < f->array_length; i++) {
                txt += print_one_field(msg, f, i);
                if (i < f->array_length - 1) {
                    txt += ", ";
                }
            }
            txt += "]";
        }
    }
    txt += " ";
    return txt;
}
bool mavlink_data_aggregator::print_name(QString &txt, mavlink_message_t* msg)
{
    std::string txt_;
    bool res = print_name(txt_, msg);
    if (!res) return false;
    txt = QString(txt_.c_str());
    return true;
}
bool mavlink_data_aggregator::print_name(std::string &txt, mavlink_message_t* msg)
{
    const mavlink_message_info_t* msgInfo = mavlink_get_message_info(msg);
    if (!msgInfo) return false;
    txt = std::string(msgInfo->name);
    return true;
}

bool mavlink_data_aggregator::print_message(QString &txt, mavlink_message_t* msg)
{
    const mavlink_message_info_t* m = mavlink_get_message_info(msg);
    if (m == NULL) return false;

    const mavlink_field_info_t* f = m->fields;
    unsigned i;
    txt += QString(m->name) + " :\n";
    for (i = 0; i < m->num_fields; i++) {
        txt += "\t" + print_field(msg, &f[i]) + "\n";
    }
    txt += "\n";
    return true;
}

bool mavlink_data_aggregator::is_stored(QString msg_name, unsigned &i)
{
    mutex->lock();
    if (!msgs.isEmpty())
    {
        for (i = 0; i < names.count(); i++)
        {
            //QString tmp = QString();
            if (names[i] == msg_name)
            {
                mutex->unlock();
                return true;
            }
        }
    }
    mutex->unlock();
    return false;
}
bool mavlink_data_aggregator::is_stored(uint8_t msg_id, unsigned &i)
{
    mutex->lock();
    if (!msgs.isEmpty())
    {
        for (i = 0; i < msgs.count(); i++)
        {
            if (msgs[i]->msgid == msg_id)
            {
                mutex->unlock();
                return true;
            }
        }
    }
    mutex->unlock();
    return false;
}
bool mavlink_data_aggregator::is_stored(QString msg_name)
{
    unsigned i;
    return is_stored(msg_name, i);
}
bool mavlink_data_aggregator::is_stored(uint8_t msg_id)
{
    unsigned i;
    return is_stored(msg_id, i);
}

void mavlink_data_aggregator::clear(void)
{
    mutex->lock();
    while (msgs.count()) delete msgs.takeLast();
    while (timestamps.count()) delete timestamps.takeLast();
    names.clear();
    debug_arrays.clear();
    mutex->unlock();
}

bool mavlink_data_aggregator::update(void *new_msg_in, qint64 msg_time_stamp)
{
    if (new_msg_in == NULL) return false; //empty pointer
    QString name;
    mavlink_message_t* msg_cast_ = static_cast<mavlink_message_t*>(new_msg_in);

    if (!print_name(name, msg_cast_)) return false; //invaid message

    if (msg_cast_->msgid == MAVLINK_MSG_ID_DEBUG_FLOAT_ARRAY) {
        QMutexLocker lock(mutex);
        auto& instance = debug_arrays[mavlink_msg_debug_float_array_get_array_id(msg_cast_)];
        instance.message = *msg_cast_;
        instance.timestamps.append(msg_time_stamp);
        if (instance.timestamps.size() > static_cast<int>(time_buffer_size)) instance.timestamps.removeFirst();
    }



    if (msgs.count() < 1)
    {
        mavlink_message_t* new_msg = new mavlink_message_t;
        memcpy(new_msg, msg_cast_, sizeof(*msg_cast_));
        CQueue<qint64>* new_cque = new CQueue<qint64>(time_buffer_size);
        new_cque->enqueue(msg_time_stamp);        

        mutex->lock();
        msgs.push_back(new_msg);
        timestamps.push_back(new_cque);
        names.push_back(name);
        mutex->unlock();

        emit updated(sysid, compid, name);
        return true;
    }
    else
    {
        unsigned int matching_entry;
        if (is_stored(name, matching_entry))
        {
            mutex->lock();
            memcpy(msgs[matching_entry], msg_cast_, sizeof(*msg_cast_));
            timestamps[matching_entry]->enqueue(msg_time_stamp);
            mutex->unlock();
            emit updated(sysid, compid, name);
            return true;
        }
        else
        {
            mavlink_message_t* new_msg = new mavlink_message_t;
            memcpy(new_msg, msg_cast_, sizeof(*msg_cast_));
            CQueue<qint64>* new_cque = new CQueue<qint64>(time_buffer_size);
            new_cque->enqueue(msg_time_stamp);

            mutex->lock();
            msgs.push_back(new_msg);
            timestamps.push_back(new_cque);
            names.push_back(name);
            mutex->unlock();
            emit updated(sysid, compid, name);
            return true;
        }
    }
    return false;
}

DebugArraySnapshots mavlink_data_aggregator::get_debug_arrays()
{
    QMutexLocker lock(mutex);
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

bool mavlink_data_aggregator::get_msg(QString msg_name, void *msg_out, CQueue<qint64> &timestamps_out)
{
    unsigned int matching_entry;
    if (is_stored(msg_name, matching_entry))
    {
        mutex->lock();

        memcpy(static_cast<mavlink_message_t*>(msg_out), msgs[matching_entry], sizeof(*msgs[matching_entry]));
        timestamps_out.clear();
        for (int i = 0; i < timestamps[matching_entry]->count(); i++) timestamps_out.enqueue(timestamps[matching_entry]->data()[i]);

        mutex->unlock();
        return true;
    }
    return false;
}
bool mavlink_data_aggregator::get_msg(QString msg_name, void *msg_out)
{
    unsigned int matching_entry;
    if (is_stored(msg_name, matching_entry))
    {
        mutex->lock();
        memcpy(static_cast<mavlink_message_t*>(msg_out), msgs[matching_entry], sizeof(*msgs[matching_entry]));
        mutex->unlock();
        return true;
    }
    return false;
}

bool mavlink_data_aggregator::get_all(QVector<mavlink_message_t*> &msgs_out)
{
    if (msgs.empty()) return false;
    mutex->lock();
    msgs_out = QVector<mavlink_message_t*>(msgs);
    msgs_out.detach();
    mutex->unlock();
    return true;
}
bool mavlink_data_aggregator::get_all(QVector<CQueue<qint64>*> &timestamps_out)
{
    if (timestamps.empty()) return false;
    mutex->lock();
    timestamps_out = QVector<CQueue<qint64>*>(timestamps);
    timestamps_out.detach();
    mutex->unlock();
    return true;
}
bool mavlink_data_aggregator::get_all(QVector<QString> &names_out)
{
    if (names.empty()) return false;
    mutex->lock();
    names_out = QVector<QString>(names);
    names_out.detach();
    mutex->unlock();
    return true;
}

bool mavlink_data_aggregator::get_all(QVector<mavlink_message_t*> &msgs_out, QVector<CQueue<qint64>*> &timestamps_out)
{
    if (msgs.empty()) return false;
    mutex->lock();
    msgs_out = QVector<mavlink_message_t*>(msgs);
    msgs_out.detach();
    timestamps_out = QVector<CQueue<qint64>*>(timestamps);
    timestamps_out.detach();
    mutex->unlock();
    return true;
}
bool get_all(QVector<mavlink_message_t*> *msgs_out);






mavlink_manager::mavlink_manager(QObject* parent)
    : QObject(parent)
{
    mutex = new QMutex;
    reports_ = new VehicleReportStore(this);
    connect(reports_, &VehicleReportStore::outbound, this, &mavlink_manager::report_request);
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
}

bool mavlink_manager::update_from_source(quint64 source, void *message, qint64 timestamp, quint64 session)
{
    if (!message) return false;
    const auto *msg = static_cast<mavlink_message_t *>(message);
    const int endpoint = (int(msg->sysid) << 8) | msg->compid;
    const bool added = !source_endpoints_[source].contains(endpoint);
    source_endpoints_[source].insert(endpoint);
    const mavlink_message_t snapshot = *msg;
    reports_->ingest(source, session, snapshot, timestamp);
    const bool result = update(message, timestamp);
    if (added) emit source_endpoints_changed();
    emit source_message(source, snapshot);
    return result;
}

bool mavlink_manager::source_has_endpoint(quint64 source, uint8_t system, mavlink_enums::mavlink_component_id component)
{
    return source_endpoints_.value(source).contains((int(system) << 8) | int(component));
}

void mavlink_manager::remove_source(quint64 source)
{
    const auto oldSystems = get_sysids();
    source_endpoints_.remove(source);
    QSet<int> remaining;
    for (const auto &endpoints : source_endpoints_) remaining.unite(endpoints);
    mutex->lock();
    for (int i = msgs.size() - 1; i >= 0; --i) {
        const int key = (int(msgs[i]->sysid) << 8) | int(msgs[i]->compid);
        if (!remaining.contains(key)) delete msgs.takeAt(i);
    }
    mutex->unlock();
    for (auto sysid : oldSystems) emit compid_list_changed(sysid, get_compids(sysid));
    emit sysid_list_changed(get_sysids());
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
        if (aggregator->sysid == sysid && aggregator->compid == compid) aggregator->get_all(result);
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

bool mavlink_manager::update(void* message, qint64 msg_time_stamp)
{
    if (message == NULL) return false;
    unsigned int matching_entry;
    mavlink_message_t* msg_cast_ = static_cast<mavlink_message_t*>(message); //incomming message was dynamically allocated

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
    // Aggregator may live in different thread; relay via queued connection
    connect(new_msg_aggregator, &mavlink_data_aggregator::updated, this, &mavlink_manager::relay_updated, Qt::QueuedConnection);

        if (new_msg_aggregator->update(message, msg_time_stamp))
        {
            // Append samples for any tagged fields from this message
            appendTaggedSamplesFromMessage(msg_cast_, msg_time_stamp);
            mutex->lock();
            msgs.push_back(new_msg_aggregator);            
            mutex->unlock();

            if (!sysid_is_old) emit sysid_list_changed(get_sysids());
            if (!compid_is_old) emit compid_list_changed(msg_cast_->sysid, get_compids(msg_cast_->sysid));
            delete msg_cast_;


            return true;
        }
        else delete new_msg_aggregator;
    }
    else
    {
    // Existing aggregator updated; also append any tagged samples
    bool res = msgs[matching_entry]->update(msg_cast_, msg_time_stamp);
    appendTaggedSamplesFromMessage(msg_cast_, msg_time_stamp);
        delete msg_cast_;
        return res;
    }
    delete msg_cast_;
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
bool mavlink_manager::terminate_flight(QString port,uint8_t system,mavlink_enums::mavlink_component_id component)
{
    return send_vehicle_command(port,system,component,MAV_CMD_DO_FLIGHTTERMINATION,1,0,0);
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
        mavlink_message_t message{}; CQueue<qint64> timestamps(1);
        if (!get_msg(system,component,"HEARTBEAT",&message,timestamps)) return false;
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
bool mavlink_manager::get_msg(uint8_t sys_id_, mavlink_enums::mavlink_component_id mav_component_, QString msg_name, void *msg_out, CQueue<qint64> &timestamps_out)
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
    reports_->configure(kgroundcontrol_settings_.vehicle_report_history_limit, kgroundcontrol_settings_.sysid, kgroundcontrol_settings_.compid);
    mutex->unlock();
}




mavlink_inspector_thread::mavlink_inspector_thread(QObject* parent, generic_thread_settings* new_settings)
    : generic_thread(parent, new_settings)
{
    start(generic_thread_settings_.priority);
}

mavlink_inspector_thread::~mavlink_inspector_thread()
{
}

void mavlink_inspector_thread::run()
{
    while (!(QThread::currentThread()->isInterruptionRequested()))// && mav_inspector->isVisible())
    {
        emit update_all_visuals();
        sleep(std::chrono::nanoseconds{static_cast<uint64_t>(1.0E9/static_cast<double>(generic_thread_settings_.update_rate_hz))});
    }
}



MavlinkInspectorMSG::MavlinkInspectorMSG(QWidget *parent, uint8_t sysid_in, mavlink_enums::mavlink_component_id compid_in, QString name_in)
    : QWidget(parent), sysid(sysid_in), compid(compid_in), name(name_in)
    , ui(new Ui::MavlinkInspectorMSG)    
{
    ui->setupUi(this);
    mutex = new QMutex;
    ui->pushButton->setStyleSheet("text-align:left;");
    QString tmp_name = QString("%1").arg(QString("%1Hz %2").arg(0.0,-6, 'f', 1, ' ').arg(name, 30, ' '), 30 + 3 + 5, ' ');
    ui->pushButton->setText(tmp_name);

    // No inline tree under each message anymore; toggling just marks selection
    connect(ui->pushButton, &QPushButton::toggled, this, [this](bool){ emit updated(); });
}

MavlinkInspectorMSG::~MavlinkInspectorMSG()
{
    delete ui;
    delete mutex;
}

bool MavlinkInspectorMSG::update(void* mavlink_msg_in, double update_rate_hz)
{
    if (mavlink_msg_in == NULL) return false;
    mutex->lock();
    mavlink_message_t tmp_msg;
    memcpy(&tmp_msg, static_cast<mavlink_message_t*>(mavlink_msg_in), sizeof(*(static_cast<mavlink_message_t*>(mavlink_msg_in))));
    QString msg_name;
    if (mavlink_data_aggregator::print_name(msg_name, &tmp_msg) && tmp_msg.sysid == sysid && tmp_msg.compid == compid && msg_name == name)
    {        
        memcpy(&msg, &tmp_msg, sizeof(tmp_msg));
        update_rate_hz_last = update_rate_hz;
    QString tmp_name = QString("%1").arg(QString("%1Hz %2").arg(update_rate_hz,-6, 'f', 1, ' ').arg(name, 30, ' '), 30 + 3 + 5, ' ');
        ui->pushButton->setText(tmp_name);
        update_scheduled = false;
    // Row-only update; detailed view is rendered in the bottom panel
        mutex->unlock();
        emit updated();
        return true;
    }
    mutex->unlock();
    return false;
}

void MavlinkInspectorMSG::get_msg(void* mavlink_msg_out)
{
    mutex->lock();
    memcpy(static_cast<mavlink_message_t*>(mavlink_msg_out), &msg, sizeof(msg));
    mutex->unlock();
}

double MavlinkInspectorMSG::get_last_hz(void)
{
    return update_rate_hz_last;
}

bool MavlinkInspectorMSG::is_button_checked(void)
{
    return ui->pushButton->isChecked();
}
bool MavlinkInspectorMSG::is_update_scheduled(void)
{
    bool out;
    mutex->lock();
    out = update_scheduled;
    mutex->unlock();
    return out;
}
bool MavlinkInspectorMSG::schedule_update(uint8_t sysid_, mavlink_enums::mavlink_component_id compid_, QString msg_name)
{
    if (sysid == sysid_ && compid == compid_ && name == msg_name)
    {
        mutex->lock();
        update_scheduled = true;
        mutex->unlock();
        return true;
    }

    return false;
}
QString MavlinkInspectorMSG::get_QString(void)
{
    QString txt;
    mutex->lock();
    mavlink_data_aggregator::print_message(txt, &msg);
    mutex->unlock();
    return txt;
}

// Build a stable path for a tree item based on its ancestry
static QString itemPath(QTreeWidgetItem* item)
{
    QStringList parts;
    for (QTreeWidgetItem* it = item; it; it = it->parent()) {
        parts.prepend(it->data(0, Qt::UserRole).isValid() ? it->data(0, Qt::UserRole).toString() : it->text(0));
    }
    return parts.join("/");
}

// Snapshot expanded state
static void collectExpanded(QTreeWidget* tree, QSet<QString>& out)
{
    out.clear();
    const int top = tree->topLevelItemCount();
    QList<QTreeWidgetItem*> stack;
    for (int i = 0; i < top; ++i) stack.push_back(tree->topLevelItem(i));
    while (!stack.isEmpty()) {
        QTreeWidgetItem* it = stack.takeLast();
        if (!it) continue;
        if (it->isExpanded()) out.insert(itemPath(it));
        for (int i = 0; i < it->childCount(); ++i) stack.push_back(it->child(i));
    }
}

// Restore expanded state
static void restoreExpanded(QTreeWidget* tree, const QSet<QString>& in)
{
    const int top = tree->topLevelItemCount();
    QList<QTreeWidgetItem*> stack;
    for (int i = 0; i < top; ++i) stack.push_back(tree->topLevelItem(i));
    while (!stack.isEmpty()) {
        QTreeWidgetItem* it = stack.takeLast();
        if (!it) continue;
        if (in.contains(itemPath(it))) it->setExpanded(true);
        for (int i = 0; i < it->childCount(); ++i) stack.push_back(it->child(i));
    }
}

// Populate a QTreeWidget with hierarchical fields for one or more MAVLink messages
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
    QSet<QString> expanded;
    collectExpanded(tree, expanded);
    int vScroll = tree->verticalScrollBar() ? tree->verticalScrollBar()->value() : 0;
    tree->setUpdatesEnabled(false);
    tree->blockSignals(true);
    tree->clear();
    QStringList headers; headers << "Field" << "Value" << "Plot";
    tree->setHeaderLabels(headers);
    tree->setSelectionMode(QAbstractItemView::NoSelection);
    tree->setFocusPolicy(Qt::NoFocus);

    // Brush for message header rows only (top-level group items) — use theme's default alternate gray
    const QPalette pal = tree->palette();
    const QBrush headerBrush = pal.alternateBase();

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
            }
            root = new QTreeWidgetItem(debugRoot);
        } else root = new QTreeWidgetItem(tree);
        root->setText(0, title);
        root->setData(0, Qt::UserRole, mavlinkPlotPrefix(m));
        QTreeWidget* parentTree = tree;
        QTreeWidgetItem* parentItem = root;

        for (unsigned i = 0; i < mi->num_fields; ++i)
        {
            const mavlink_field_info_t* f = &mi->fields[i];
            QTreeWidgetItem* item = parentItem ? new QTreeWidgetItem(parentItem)
                                               : new QTreeWidgetItem(parentTree);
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

    // Coloring is handled after building each group
    };

    // Build messages; color only the header rows (no alternating scheme)
    for (const auto& p : entries) {
        // Build subtree
        addMessage(p.first, p.second);
        // Color header row gray (always present now)
        QTreeWidgetItem* root = detailMessageRoots(tree).last();
        if (root) {
            const int cols = tree->columnCount();
            for (int c = 0; c < cols; ++c) root->setBackground(c, headerBrush);
        }
    }

    // Start collapsed by default; if user had expansions, restore them
    if (!expanded.isEmpty()) {
        restoreExpanded(tree, expanded);
    }
    tree->resizeColumnToContents(0);
    if (tree->header()) {
        tree->header()->setStretchLastSection(true);
        tree->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
        tree->header()->setSectionResizeMode(1, QHeaderView::Stretch);
        tree->header()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    }
    tree->blockSignals(false);
    tree->setUpdatesEnabled(true);
    if (tree->verticalScrollBar()) tree->verticalScrollBar()->setValue(vScroll);
}


MavlinkInspector::MavlinkInspector(QWidget *parent)
    : QWidget(parent)
    , ui(new Ui::MavlinkInspector)
{
    ui->setupUi(this);
    ui->textBrowser_5->hide();
    ui->verticalLayout_4->removeWidget(ui->cmbx_port_name);
    ui->horizontalLayout_8->insertWidget(0, ui->cmbx_port_name, 1);
    setWindowFlags(Qt::Window);
    setWindowIcon(QIcon(":/resources/Images/Logo/KGC_Logo.png"));
    setWindowTitle("Mavlink Inspector");
    flight_modes_ = new FlightModeControls(ui->vehicle_commands_content);
    set_command_button_active(ui->btn_arm, false);
    set_command_button_active(ui->btn_disarm, false);
    auto *modeScroll = new QScrollArea(ui->vehicle_commands_content);
    modeScroll->setObjectName("flightModesScroll");
    modeScroll->setWidgetResizable(true);
    modeScroll->setFrameShape(QFrame::NoFrame);
    modeScroll->setMinimumHeight(90);
    modeScroll->setWidget(flight_modes_);
    ui->verticalLayout_5->addWidget(modeScroll, 1);
    vehicle_reports_ = new VehicleReportsView(ui->scrollAreaWidgetContents_2);
    auto *commandReports = new QSplitter(Qt::Vertical, ui->scrollAreaWidgetContents_2);
    commandReports->setObjectName("commandReportsSplitter");
    commandReports->setChildrenCollapsible(false);
    ui->verticalLayout_6->removeWidget(ui->groupBox_vehicle_commands);
    delete ui->verticalLayout_6->takeAt(ui->verticalLayout_6->count() - 1);
    commandReports->addWidget(ui->groupBox_vehicle_commands);
    commandReports->addWidget(vehicle_reports_);
    commandReports->setStretchFactor(0, 1); commandReports->setStretchFactor(1, 2);
    commandReports->setSizes({260, 420});
    connect(vehicle_reports_->findChild<CollapsibleGroup *>("vehicleReportsGroup"), &CollapsibleGroup::collapsedChanged, commandReports, [commandReports](bool collapsed) {
        if (!collapsed) commandReports->setSizes({260, 420});
    });
    ui->verticalLayout_6->addWidget(commandReports, 1);
    ui->verticalLayout_6->addStretch(0);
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
    main_container = new QWidget();
    ui->scrollArea->setWidget(main_container);
    main_layout = new QVBoxLayout(main_container);
    mutex = new QMutex;


    generic_thread_settings mavlink_inspector_settings_;
    mavlink_inspector_settings_.update_rate_hz = static_cast<unsigned int>(sample_rate_hz);
    mavlink_inspector_settings_.priority = QThread::NormalPriority;
    mavlink_inspector_thread_ = new mavlink_inspector_thread(this, &mavlink_inspector_settings_);

    // Ensure UI updates happen on the GUI thread
    connect(mavlink_inspector_thread_, &mavlink_inspector_thread::update_all_visuals,
            this, &MavlinkInspector::update_all_visuals,
            Qt::QueuedConnection);

    on_btn_refresh_port_names_clicked();
    connect(ui->cmbx_port_name, &QComboBox::currentTextChanged, this, &MavlinkInspector::on_btn_refresh_port_names_clicked);
    // Self-signal -> self-slot that touch UI must also be queued because signals may be emitted from worker thread
    connect(this, &MavlinkInspector::heartbeat_updated,
        this, &MavlinkInspector::update_arm_state,
        Qt::QueuedConnection);
    connect(this, &MavlinkInspector::request_update_msg_browser,
        this, &MavlinkInspector::update_msg_browser,
        Qt::QueuedConnection);

    // Configure the bottom detail tree behavior
    if (ui->tree_msg_browser) {
        ui->tree_msg_browser->setUniformRowHeights(true);
        ui->tree_msg_browser->setAlternatingRowColors(false); // we color by group ourselves
        ui->tree_msg_browser->setSelectionMode(QAbstractItemView::NoSelection); // disable row selection/highlight
        ui->tree_msg_browser->setFocusPolicy(Qt::NoFocus); // don't draw focus rectangle
        if (ui->tree_msg_browser->header()) {
            ui->tree_msg_browser->header()->setStretchLastSection(true);
            ui->tree_msg_browser->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
            ui->tree_msg_browser->header()->setSectionResizeMode(1, QHeaderView::Stretch);
        }
        // Clicking group rows toggles expand/collapse for easier interaction
        connect(ui->tree_msg_browser, &QTreeWidget::itemClicked, this, [this](QTreeWidgetItem* it, int){
            if (!it) return;
            if (it->childCount() > 0 && it->parent() == nullptr) it->setExpanded(!it->isExpanded());
        });
        // Pause refresh while user interacts with checkboxes to avoid flicker/swallow
        connect(ui->tree_msg_browser, &QTreeWidget::itemPressed, this, [this](QTreeWidgetItem*, int){ suspendDetailRefresh_ = true; });
        connect(ui->tree_msg_browser, &QTreeWidget::itemClicked, this, [this](QTreeWidgetItem*, int){ suspendDetailRefresh_ = false; });
        connect(ui->tree_msg_browser, &QTreeWidget::itemChanged, this, [this](QTreeWidgetItem*, int){ suspendDetailRefresh_ = false; });
    }

    // Sync Plot checkboxes with Plotting Manager actions (e.g., when a tag is removed there)
    connect(&PlotSignalRegistry::instance(), &PlotSignalRegistry::signalsChanged, this, [this]{
        if (!ui->tree_msg_browser) return;
        plot_signal_ui_helpers::syncPlotCheckBoxes(ui->tree_msg_browser);
    });

    // Reserve more space for commands and reports by default.
    if (ui->splitter_mid) {
        ui->splitter_mid->setChildrenCollapsible(false);
        ui->splitter_mid->setStretchFactor(0, 1);
        ui->splitter_mid->setStretchFactor(1, 2);
        if (ui->scrollArea_cmds) ui->scrollArea_cmds->setMinimumWidth(240);
        // Provide an initial size ratio (will adapt with stretch factors on resize)
        QList<int> sizes; sizes << 260 << 520;
        ui->splitter_mid->setSizes(sizes);
    }
}

MavlinkInspector::~MavlinkInspector()
{
    if (mavlink_inspector_thread_ != NULL)
    {
        mavlink_inspector_thread_->requestInterruption();
        disconnect(mavlink_inspector_thread_, &mavlink_inspector_thread::update_all_visuals, this, &MavlinkInspector::update_all_visuals);
        for (int ii = 0; ii < 300; ii++)
        {
            if (!mavlink_inspector_thread_->isRunning() && mavlink_inspector_thread_->isFinished())
            {
                break;
            }
            else if (ii == 299)
            {
                (new QErrorMessage)->showMessage("Error: failed to gracefully stop the mavlink inspector thread, manually terminating...\n");
                mavlink_inspector_thread_->terminate();
            }

            QThread::sleep(std::chrono::nanoseconds{static_cast<uint64_t>(1.0E9/static_cast<double>(100))});
        }

        delete mavlink_inspector_thread_;
        mavlink_inspector_thread_ = nullptr;
    }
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
    source_selection::sync_target(ui->cmbx_sysid, systems);
    QStringList components;
    if (ui->cmbx_sysid->currentIndex() >= 0)
        for (auto id : emit get_compids(ui->cmbx_sysid->currentText().toUInt()))
            components.append(mavlink_enums::component_label(id));
    source_selection::sync_target(ui->cmbx_compid, components);
    if (oldSystem != ui->cmbx_sysid->currentText() || oldComponent != ui->cmbx_compid->currentText()
        || systems.isEmpty() || components.isEmpty()) {
        clear_msg_list_container();
        if (ui->tree_msg_browser) ui->tree_msg_browser->clear();
        old_heartbeat = {};
        have_heartbeat_ = false;
        heartbeat_target_.clear();
    }
    mavlink_enums::mavlink_component_id component{};
    if (ui->cmbx_sysid->currentIndex() >= 0 &&
        mavlink_enums::get_compid(component, ui->cmbx_compid->currentText())) {
        const auto system = static_cast<uint8_t>(ui->cmbx_sysid->currentText().toUInt());
        for (const auto &name : emit get_message_names(system, component))
            if (!names.contains(name)) addbutton(system, component, name);
    }
    on_btn_refresh_port_names_clicked();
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
        on_btn_refresh_port_names_clicked();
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
    if (!names.contains(msg_name)) addbutton(sysid_, compid_, msg_name);
    else emit seen_msg_processed(sysid_, compid_, msg_name);
    return true;
}

void MavlinkInspector::addbutton(uint8_t sysid_, mavlink_enums::mavlink_component_id compid_, QString msg_name)
{
    names.push_back(msg_name);

    mavlink_message_t msg_;
    CQueue<qint64> timestamps_(mavlink_data_aggregator::time_buffer_size);
    emit request_get_msg(sysid_, compid_, msg_name, static_cast<void*>(&msg_), timestamps_);
    MavlinkInspectorMSG* button = new MavlinkInspectorMSG(main_container, sysid_, compid_, msg_name);
    button->update(static_cast<void*>(&msg_), 0.0);
    connect(this, &MavlinkInspector::seen_msg_processed, button, &MavlinkInspectorMSG::schedule_update, Qt::QueuedConnection);
    main_layout->addWidget(button);
}


bool MavlinkInspector::update_msg_list_visuals(void)
{
    bool res = false, detailed_data_printed = false;
    QVector<QPair<QString, mavlink_message_t>> detail_entries;
    mutex->lock();

    // Sliding-window estimator + adaptive smoothing and decay
    const double window_min_s = 0.5;   // small for responsiveness at high rates
    const double window_max_s = 30.0;  // large enough to cover < 1 Hz
    const int min_intervals = 5;       // aim to average across at least 5 intervals
    const double dt_update_s = 1.0 / sample_rate_hz; // UI/update tick period

    const qint64 now_ms = QDateTime::currentMSecsSinceEpoch();

    // Update all existing message widgets every tick
    for (int i__ = 0; i__ < main_layout->count(); i__++)
    {
        QLayoutItem* layout_item = main_layout->itemAt(i__);
        if (!layout_item || layout_item->isEmpty()) continue;

        MavlinkInspectorMSG* item = qobject_cast<MavlinkInspectorMSG*>(layout_item->widget());
        if (!item)
        {
            qDebug() << "MavlinkInspectorMSG is NULL, resetting...";
            on_btn_clear_clicked();
            mutex->unlock();
            return false;
        }

        // Pull latest timestamps (and current stored message). If unavailable, fall back to
        // the cached message in the widget so we can still decay the displayed rate.
        mavlink_message_t msg_;
        CQueue<qint64> timestamps_(mavlink_data_aggregator::time_buffer_size);
        const bool got_fresh = emit request_get_msg(item->sysid, item->compid, item->name, static_cast<void*>(&msg_), timestamps_);
        if (!got_fresh)
        {
            // No fresh message/timestamps from aggregator; use the item's last cached message
            item->get_msg(static_cast<void*>(&msg_));
            timestamps_.clear();
        }

        // Build a stable key per message to track last-seen time
        const QString key = QString::number(item->sysid) + "|" + QString::number(static_cast<int>(item->compid)) + "|" + item->name;
        if (!last_seen_ms_by_key.contains(key))
        {
            last_seen_ms_by_key.insert(key, now_ms); // initialize to now so first frame doesn't instantly decay
        }
        // If we have at least one timestamp, update last seen to the last message time
        if (timestamps_.count() >= 1)
        {
            const qint64 t_last = timestamps_.data()[timestamps_.count() - 1];
            last_seen_ms_by_key[key] = t_last;
        }

        // Compute base rate over an adaptive time window ending at 'now'
        double base_rate_hz = 0.0;
        bool have_intervals = false;
        qint64 t_last_ms = 0;
        const int n = timestamps_.count();
        if (n >= 1) t_last_ms = timestamps_.data()[n - 1];
        if (n >= 2)
        {
            // Grow window until we have at least 'min_intervals' intervals or hit window_max_s
            double W_s = window_min_s;
            int i0 = n - 1; // start index (will move earlier)
            auto ts = timestamps_.data();
            while (W_s <= window_max_s)
            {
                const qint64 window_start_ms = now_ms - static_cast<qint64>(W_s * 1000.0);
                // move i0 back to include timestamps within [window_start_ms, now]
                while (i0 > 0 && ts[i0] >= window_start_ms) { --i0; }
                // after loop, i0 points to the last element BEFORE the window (or 0)
                int first_in_window = i0;
                if (ts[first_in_window] < window_start_ms)
                {
                    // advance to first index inside window
                    while (first_in_window < n && ts[first_in_window] < window_start_ms) { ++first_in_window; }
                }

                const int last_in_window = n - 1;
                const int samples_in_window = (first_in_window <= last_in_window) ? (last_in_window - first_in_window + 1) : 0;
                const int intervals_in_window = (samples_in_window > 0) ? (samples_in_window - 1) : 0;

                if (intervals_in_window >= min_intervals || W_s >= window_max_s)
                {
                    if (intervals_in_window >= 1)
                    {
                        const double span_s = static_cast<double>(ts[last_in_window] - ts[first_in_window]) * 1.0e-3;
                        if (span_s > 0.0)
                        {
                            base_rate_hz = static_cast<double>(intervals_in_window) / span_s;
                            have_intervals = true;
                        }
                    }
                    break; // window adequate (or maxed), compute with what we have
                }

                // not enough intervals yet, expand window (exponentially for efficiency)
                W_s = qMin(window_max_s, W_s * 2.0);
                i0 = n - 1; // reset search origin for widened window
            }
        }

        // Adaptive smoothing and graceful staleness decay
        const double prev_rate = item->get_last_hz();

        // Adaptive smoothing time constant: smoother for high rates, more responsive for low rates
        auto adapt_tau = [](double rate_hz) -> double {
            const double tau_low = 0.15;  // s, at ~1 Hz
            const double tau_high = 0.8;  // s, at >= 50 Hz
            if (rate_hz <= 1.0) return tau_low;
            if (rate_hz >= 50.0) return tau_high;
            const double t = (rate_hz - 1.0) / (50.0 - 1.0);
            return tau_low + t * (tau_high - tau_low);
        };

        // Preserve live smoothing; apply proportional decay only after a stale timeout.
        const qint64 last_seen_ms = last_seen_ms_by_key.value(key, now_ms);
        const qint64 stale_ms = now_ms - last_seen_ms;
        // Keep the proven 2.5s tolerance for transport batching. Slow streams get
        // three expected periods, using the last observed cadence rather than
        // the decaying display value (which would keep extending the timeout).
        if (have_intervals && t_last_ms != last_rate_timestamp_by_key.value(key, -1)) {
            last_rate_timestamp_by_key[key] = t_last_ms;
            last_measured_rate_by_key[key] = base_rate_hz;
        }
        const double measured_rate = last_measured_rate_by_key.value(key, 0.0);
        const double timeout_ms = measured_rate > 0.0
            ? std::max(2500.0, 3000.0 / measured_rate) : 2500.0;

        double new_rate = prev_rate;
        if (stale_ms > timeout_ms)
        {
            // Proportional decay clears high and low rates in comparable time.
            // Preserve the existing live estimator; only change stopped-stream behavior.
            new_rate = prev_rate * std::exp(-dt_update_s / 0.25);
        }
        else if (have_intervals)
        {
            // Fresh data available — apply adaptive EMA smoothing
            const double tau = adapt_tau(base_rate_hz);
            const double alpha = dt_update_s / (tau + dt_update_s);
            new_rate = alpha * base_rate_hz + (1.0 - alpha) * prev_rate;
        }
        else
        {
            // Before timeout and without new intervals — hold the current display steady
            new_rate = prev_rate;
        }

        // Cleanly clamp tiny values to zero
        if (new_rate < 0.05) new_rate = 0.0;

        // Update the item UI every tick
        item->update(static_cast<void*>(&msg_), new_rate);
        res = true;

        // Heartbeat / ACK handling
        switch (msg_.msgid)
        {
        case MAVLINK_MSG_ID_HEARTBEAT:
            if (ui->scrollArea_cmds->isVisible())
            {
                mavlink_heartbeat_t heartbeat;
                mavlink_msg_heartbeat_decode(&msg_, &heartbeat);
                old_heartbeat = heartbeat;
                emit heartbeat_updated();
            }
            break;
        case MAVLINK_MSG_ID_COMMAND_ACK:
        {
            mavlink_command_ack_t ack;
            mavlink_msg_command_ack_decode(&msg_, &ack);
            switch (ack.command)
            {
            case MAV_CMD::MAV_CMD_COMPONENT_ARM_DISARM:
                break;
            }
            break;
        }
        default:
            break;
        }

        // Detailed view selection aggregation
        if (item->is_button_checked())
        {
            detailed_data_printed = true;
            mavlink_message_t mcache; item->get_msg(&mcache);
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
                detail_entries.append(qMakePair(item->name, mcache));
            }
        }
    }
    mutex->unlock();

    if (detailed_data_printed)
    {
        ui->groupBox_msg_browser->setVisible(true);
        // Populate the bottom detail tree with the selected message(s) unless user is interacting
        if (!suspendDetailRefresh_) {
            fillDetailTree(ui->tree_msg_browser, detail_entries);
        }
    }
    else
    {
        ui->groupBox_msg_browser->setVisible(false);
        if (ui->tree_msg_browser) ui->tree_msg_browser->clear();
    }

    return res;
}

void MavlinkInspector::update_arm_state(void)
{
    const bool armed = old_heartbeat.base_mode & MAV_MODE_FLAG_SAFETY_ARMED;
    set_command_button_active(ui->btn_arm, have_heartbeat_ && armed);
    set_command_button_active(ui->btn_disarm, have_heartbeat_ && !armed);
}

void MavlinkInspector::update_msg_browser(QString)
{
    // No-op: detailed tree is updated directly in update_msg_list_visuals
}

void MavlinkInspector::update_all_visuals(void)
{
    // This slot is invoked via QueuedConnection from the worker thread; ensure we are on GUI thread
    if (QThread::currentThread() != this->thread()) {
        QMetaObject::invokeMethod(this, [this]{ update_msg_list_visuals(); }, Qt::QueuedConnection);
        return;
    }
    update_msg_list_visuals();
}


void MavlinkInspector::on_btn_clear_clicked()
{
    clear_sysid_list();
    clear_compid_list();
    clear_msg_list_container();
    ui->scrollArea_cmds->setVisible(true);

    emit clear_mav_manager();
}

void MavlinkInspector::on_cmbx_sysid_currentTextChanged(const QString &)
{
    clear_compid_list();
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
    //mutex->lock();
    const QSignalBlocker blocker(ui->cmbx_sysid);
    ui->cmbx_sysid->clear();
    //mutex->unlock();
}
void MavlinkInspector::clear_compid_list(void)
{
    //mutex->lock();
    const QSignalBlocker blocker(ui->cmbx_compid);
    ui->cmbx_compid->clear();
    //mutex->unlock();
}
void MavlinkInspector::clear_msg_list_container(void)
{
    if (main_container != NULL)
    {
        delete main_container; //clear everything
        main_container = nullptr;
    }
    names.clear();
    last_seen_ms_by_key.clear();
    last_rate_timestamp_by_key.clear();
    last_measured_rate_by_key.clear();

    //start fresh:    
    main_container = new QWidget();
    ui->scrollArea->setWidget(main_container);
    main_layout = new QVBoxLayout(main_container);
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




void MavlinkInspector::on_btn_refresh_port_names_clicked()
{
    const auto ports = emit get_port_names();
    source_selection::sync_target(ui->cmbx_port_name, QStringList(ports.begin(), ports.end()));
    mavlink_enums::mavlink_component_id component{};
    const bool componentSelected = ui->cmbx_compid->currentIndex() >= 0 &&
        mavlink_enums::get_compid(component, ui->cmbx_compid->currentText());
    const bool reachable = ui->cmbx_port_name->currentIndex() >= 0 &&
        ui->cmbx_sysid->currentIndex() >= 0 && componentSelected &&
        (emit target_available(ui->cmbx_port_name->currentText(), ui->cmbx_sysid->currentText().toUInt(), component));
    vehicle_reports_->setTarget(ui->cmbx_sysid->currentIndex() >= 0 ? ui->cmbx_sysid->currentText().toInt() : -1,
        componentSelected ? static_cast<int>(component) : -1);
    const quint64 connection = emit connection_id(ui->cmbx_port_name->currentText());
    const QString target = QString::number(connection) + "/" + ui->cmbx_sysid->currentText() + "/" + QString::number(static_cast<uint8_t>(component));
    if (reachable) {
        mavlink_message_t heartbeat{};
        CQueue<qint64> timestamps(1);
        if (emit request_get_msg(ui->cmbx_sysid->currentText().toUInt(), component, "HEARTBEAT", &heartbeat, timestamps)) {
            mavlink_msg_heartbeat_decode(&heartbeat, &old_heartbeat);
            have_heartbeat_ = true;
            heartbeat_target_ = target;
        }
    }
    const bool available = reachable && have_heartbeat_ && heartbeat_target_ == target &&
        old_heartbeat.autopilot != MAV_AUTOPILOT_INVALID && old_heartbeat.type != MAV_TYPE_GCS;
    ui->scrollArea_cmds->setVisible(true);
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

