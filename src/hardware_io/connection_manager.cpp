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

#include <QPointer>
#include <QDateTime>
#include <QErrorMessage>
#include <QObject>

#include "hardware_io/connection_manager.h"
#include "hardware_io/serial_port.h"
#include "hardware_io/udp_port.h"
#include "logging/log_manager.h"
#include <utility>

port_read_thread::port_read_thread(QObject* parent, generic_thread_settings *new_settings, Generic_Port *port,
                                   VehicleReportStore::Input reports)
    : generic_thread(parent, new_settings), port_(port), reports_(std::move(reports))
{
}

void port_read_thread::receive(const QByteArray &bytes)
{
    if (bytes.isEmpty()) return;
    QMutexLocker lock(mutex);
    // Forwarding has already completed. Bound parser backlog independently.
    constexpr qsizetype limit = 1024 * 1024;
    if (pending_.size() + bytes.size() > limit) {
        pending_.clear();
        reset_parser_ = true;
    }
    pending_.append(bytes.right(limit));
    available_.wakeOne();
}

void port_read_thread::stop()
{
    requestInterruption();
    {
        QMutexLocker lock(mutex);
        available_.wakeOne();
    }
    wait();
    pending_.clear();
    samples_.clear();
    skipped_ = 0;
    reset_parser_ = false;
}

void port_read_thread::run()
{
    const quint64 generation = property("generation").toULongLong();
    mavlink_message_t frame{}, message{};
    mavlink_status_t parser{}, status{};
    QByteArray bytes;
    for (;;) {
        {
            QMutexLocker lock(mutex);
            while (pending_.isEmpty() && !isInterruptionRequested())
                available_.wait(mutex);
            if (isInterruptionRequested()) return;
            if (reset_parser_) {
                parser = {};
                frame = {};
                reset_parser_ = false;
                qWarning() << "MAVLink parser backlog exceeded 1 MiB";
            }
            bytes.clear();
            bytes.swap(pending_);
        }
        for (const auto byte : std::as_const(bytes)) {
            if (mavlink_frame_char_buffer(&frame, &parser, uint8_t(byte), &message, &status)
                    != MAVLINK_FRAMING_OK) continue;
            const auto timestamp = QDateTime::currentMSecsSinceEpoch();
            reports_(generation, message, timestamp);
            log_manager::instance().log_incoming_message(port_->logical_name(), message);
            QMutexLocker lock(mutex);
            if (samples_.size() >= 4096) {
                samples_.pop_front();
                ++skipped_;
            }
            samples_.push_back({message, timestamp, generation});
            if (!delivery_pending_) {
                delivery_pending_ = true;
                QMetaObject::invokeMethod(this, &port_read_thread::deliver, Qt::QueuedConnection);
            }
        }
    }
}

// The QThread object itself belongs to the manager thread. Post at most one
// notification per port and let other UI events run between bounded batches.
void port_read_thread::deliver()
{
    for (int i = 0; i < 128; ++i) {
        QMutexLocker lock(mutex);
        if (samples_.empty()) {
            delivery_pending_ = false;
            return;
        }
        const auto skipped = std::exchange(skipped_, 0);
        const auto sample = samples_.front();
        samples_.pop_front();
        lock.unlock();
        if (skipped) qWarning() << "MAVLink display backlog, skipped samples:" << skipped;
        emit message_received(sample.message, sample.timestamp, sample.generation);
    }
    QMetaObject::invokeMethod(this, &port_read_thread::deliver, Qt::QueuedConnection);
}

system_status_thread::system_status_thread(QObject* parent, generic_thread_settings* settings_in_, kgroundcontrol_settings* kground_control_settings_in_)
    : generic_thread(parent, settings_in_)
{
    update_kgroundcontrol_settings(kground_control_settings_in_);
    start(generic_thread_settings_.priority);
}
system_status_thread::~system_status_thread()
{

}


void system_status_thread::run()
{
    while (!(QThread::currentThread()->isInterruptionRequested()))
    {
        mavlink_message_t message;
        QMutexLocker lock(mutex);
        mavlink_msg_heartbeat_pack(kgroundcontrol_settings_.sysid, kgroundcontrol_settings_.compid, &message, MAV_TYPE_GCS, MAV_AUTOPILOT_INVALID, MAV_MODE_GUIDED_ARMED, 0, MAV_STATE_ACTIVE);
        lock.unlock();
        // Serialise to bytes here (background thread) so the QueuedConnection
        // carries a deep-copied QByteArray instead of a raw stack pointer.
        uint8_t buf[MAVLINK_MAX_PACKET_LEN];
        uint16_t len = mavlink_msg_to_send_buffer(buf, &message);
        emit send_heartbeat_bytes(QByteArray(reinterpret_cast<const char*>(buf), len));
        sleep(std::chrono::nanoseconds{static_cast<uint64_t>(1.0E9/static_cast<double>(generic_thread_settings_.update_rate_hz))});
    }
}

void system_status_thread::update_kgroundcontrol_settings(kgroundcontrol_settings* kground_control_settings_in_)
{
    mutex->lock();
    kgroundcontrol_settings_ = *kground_control_settings_in_;
    mutex->unlock();
}





connection_manager::connection_manager(QObject* parent)
    : QObject(parent)
{
    mutex = new QMutex;
    io_thread_.setObjectName("Port I/O");
    io_thread_.start(QThread::HighPriority);
    QSettings identities;
    quint64 nextId = identities.value("connection_identity/next_id", 1).toULongLong();
    identities.beginGroup("connection_manager");
    for (const QString &name : identities.childGroups())
        nextId = qMax(nextId, identities.value(name + "/connection_id").toULongLong() + 1);
    identities.endGroup();
    identities.setValue("connection_identity/next_id", nextId);

    // Start of System Thread Configuration //
    generic_thread_settings systhread_settings_;
    systhread_settings_.priority = QThread::Priority::TimeCriticalPriority;
    systhread_settings_.update_rate_hz = 1;
    kgroundcontrol_settings settings__;
    systhread_ = new system_status_thread(this, &systhread_settings_, &settings__);
    // systhread_ is parented to this (connection_manager) — no setParent() needed.
    // Calling setParent(systhread_) would create a circular parent chain and prevent
    // both objects from ever being deleted by Qt's parent-child mechanism.
    connect(this, &connection_manager::kgroundcontrol_settings_updated, systhread_, &system_status_thread::update_kgroundcontrol_settings, Qt::DirectConnection);
}

connection_manager::~connection_manager()
{
    remove_all(false);
    io_thread_.quit();
    io_thread_.wait();
    delete mutex;
}

bool connection_manager::load_saved_connections(QSettings &qsettings, mavlink_manager* mavlink_manager_, QStringList &loaded_port_names)
{
    bool anything_loaded = false;
    //autostart previously opened ports:
    QStringList groups = qsettings.childGroups();
    if (!groups.isEmpty() && groups.contains("connection_manager"))
    {
        qsettings.beginGroup("connection_manager");
        groups.clear();
        groups = qsettings.childGroups();
        foreach (QString port_name_, groups)
        {
            qsettings.beginGroup(port_name_);

            bool sucessfully_opened_port = false;
            generic_thread_settings thread_settings_;
            generic_port_settings gen_port_settings_;

            if (thread_settings_.load(qsettings) && gen_port_settings_.load(qsettings))
            {
                switch (gen_port_settings_.type) {
                case Serial:
                {
                    serial_settings serial_settings_;
                    if (serial_settings_.load(qsettings))
                    {
                        sucessfully_opened_port = add(qsettings.value("display_name", port_name_).toString(), Serial, static_cast<void*>(&serial_settings_), sizeof(serial_settings_), &thread_settings_, mavlink_manager_);
                    }
                    break;
                }
                case UDP:
                {
                    udp_settings udp_settings_;
                    if (udp_settings_.load(qsettings))
                    {
                        sucessfully_opened_port = add(qsettings.value("display_name", port_name_).toString(), UDP, static_cast<void*>(&udp_settings_), sizeof(udp_settings_), &thread_settings_, mavlink_manager_);
                    }
                    break;
                }
                }

                qsettings.endGroup();
                if (sucessfully_opened_port) {
                    loaded_port_names.push_back(qsettings.value(port_name_ + "/display_name", port_name_).toString());
                    anything_loaded = true;
                }
            } else {
                qsettings.endGroup();
            }

        }
        qsettings.endGroup();
    }

    return anything_loaded;
}

bool connection_manager::load_routing(QSettings &settings)
{
    bool loaded = false;
    settings.beginGroup("connection_manager");
    for (const QString &source : port_names) {
        settings.beginGroup(source);
        QVector<QString> targets;
        if (settings.contains("routing_ids")) {
            for (const QString &id : settings.value("routing_ids").toStringList()) {
                const QString name = port_name(id.toULongLong());
                if (!name.isEmpty()) targets.append(name);
            }
        } else {
            settings.beginGroup("routing_targets");
            targets = settings.childKeys().toVector();
            settings.endGroup();
        }
        settings.endGroup();
        if (!targets.isEmpty()) loaded = update_routing(source, targets) || loaded;
    }
    settings.endGroup();
    return loaded;
}

unsigned int connection_manager::get_n()
{
    mutex->lock();
    unsigned int out = n_connections;
    mutex->unlock();
    return out;
}


bool connection_manager::is_unique(QString &in)
{
    mutex->lock();
    for(unsigned int i = 0; i < n_connections; i++)
    {
        if (in.compare(port_names[i]) == 0)
        {
            in += " " + (QDateTime::currentDateTime().toString());
            mutex->unlock();
            return false;
        }
    }
    mutex->unlock();
    return true;
}

QVector<QString> connection_manager::get_names(void)
{
    mutex->lock();
    QVector<QString> out(port_names);
    mutex->unlock();
    return out;
}

bool connection_manager::add(QString new_port_name, \
                             connection_type port_type, void* port_settings_, size_t settings_size,\
                             generic_thread_settings* thread_settings_,\
                             mavlink_manager* mavlink_manager_)
{    
    if (new_port_name.trimmed().isEmpty() || new_port_name.contains('/') ||
        new_port_name.contains('\\') || port_id(new_port_name) != 0) return false;
    if (!mavlink_manager_) return false;
    this->mavlink_manager_ = mavlink_manager_;
    Generic_Port* port_ = nullptr;
    port_read_thread* new_port_thread;
    bool emit_heartbeat_ = false;
    switch (port_type) {
    case Serial:
    {
        serial_settings* settings_ = static_cast<serial_settings*>(port_settings_);
        port_ = new Serial_Port(this, settings_, settings_size);
        emit_heartbeat_ = settings_->emit_heartbeat;
        break;
    }

    case UDP:
    {
        udp_settings* settings_ = static_cast<udp_settings*>(port_settings_);
        port_ = new UDP_Port(this, settings_, settings_size);
        emit_heartbeat_ = settings_->emit_heartbeat;
        break;
    }
    }

    if (!port_) return false;
    QSettings identitySettings;
    quint64 id = identitySettings.value("connection_manager/" + new_port_name + "/connection_id").toULongLong();
    if (!id || id_ports_.contains(id)) {
        id = identitySettings.value("connection_identity/next_id", 1).toULongLong();
        while (!id || id_ports_.contains(id)) ++id;
        identitySettings.setValue("connection_identity/next_id", id + 1);
    }
    port_->setProperty("connectionId", id);
    port_->set_logical_name(new_port_name);
    port_->setProperty("active", false);
    connect(port_, &Generic_Port::connection_failed, this, [this, id, port = QPointer<Generic_Port>(port_)](const QString &error, quint64 generation) {
        if (!port || !port->property("active").toBool() || port->property("generation").toULongLong() != generation) return;
        QMetaObject::invokeMethod(port, [port, error] { port->setProperty("lastError", error); }, Qt::QueuedConnection);
        set_enabled(port_name(id), false);
    }, Qt::QueuedConnection);


    auto *reports = mavlink_manager_->report_store();
    connect(port_, &Generic_Port::commandSent, reports, &VehicleReportStore::noteCommand, Qt::QueuedConnection);
    new_port_thread = new port_read_thread(this, thread_settings_, port_, reports->input(id));
    port_->setParent(nullptr);
    port_->moveToThread(&io_thread_);
    connect(reports, &VehicleReportStore::outbound, port_,
            [port = port_, id](quint64 connection, quint64 session, const QByteArray &bytes) {
        if (connection == id && port->property("generation").toULongLong() == session)
            port->write_to_port(bytes);
    }, Qt::QueuedConnection);
    connect(port_, &Generic_Port::bytes_received, new_port_thread, &port_read_thread::receive, Qt::DirectConnection);
    connect(new_port_thread, &port_read_thread::message_received, mavlink_manager_,
            [manager = mavlink_manager_, port = port_, id](const mavlink_message_t &message, qint64 timestamp, quint64 generation) {
        if (port->property("active").toBool() && port->property("generation").toULongLong() == generation)
            manager->update_from_source(id, message, timestamp);
    });

    mutex->lock();
    name_ids_.insert(name_key(new_port_name), id);
    id_ports_.insert(id, port_);
    port_names.append(new_port_name);
    Ports.append(port_);
    PortThreads.append(new_port_thread);
    routing_table.append(QVector<quint64>());
    heartbeat_emited.append(emit_heartbeat_);
    n_connections++;
    mutex->unlock();



    QSettings qsettings;
    qsettings.beginGroup("connection_manager");
    qsettings.beginGroup(new_port_name);
    const bool enabled = qsettings.value("enabled", true).toBool();
    qsettings.setValue("connection_id", id);
    qsettings.setValue("display_name", new_port_name);
    port_->save_settings(qsettings);
    new_port_thread->save_settings(qsettings);
    qsettings.endGroup();
    qsettings.endGroup();
    set_enabled(new_port_name, enabled);
    if (emit_heartbeat_) emit heartbeat_swiched(true);
    return true;
}

bool connection_manager::remove_clear_settings(QString port_name_)
{
    return remove(port_name_, true);
}

bool connection_manager::remove(QString port_name_, bool remove_settings)
{
    mutex->lock();
    for(unsigned int i = 0; i < n_connections; i++)
    {
        if (port_name_.compare(port_names[i]) == 0)
        {
            auto *port = Ports[i];
            disconnect(systhread_, &system_status_thread::send_heartbeat_bytes, port, &Generic_Port::write_to_port);
            //update routing table:
            remove_routing(port_name_, remove_settings);
            routing_table.remove(i); //remove current column

            if (remove_settings)
            {
                // clear settings:
                QSettings qsettings;
                qsettings.beginGroup("connection_manager");
                qsettings.beginGroup(port_name_);
                qsettings.remove("");
                qsettings.endGroup();
                qsettings.remove(port_name_);
                qsettings.endGroup();
            }


            QMetaObject::invokeMethod(port, [port, owner = thread()] {
                port->setProperty("active", false);
                port->stop();
                port->moveToThread(owner);
            }, Qt::BlockingQueuedConnection);
            PortThreads[i]->stop();
            delete PortThreads[i];
            delete port;

            const quint64 removedId = port_id(port_name_);
            name_ids_.remove(name_key(port_name_));
            id_ports_.remove(removedId);
            port_names.remove(i);
            Ports.remove(i);
            heartbeat_emited.remove(i);
            PortThreads.remove(i);

            n_connections--;

            mutex->unlock();
            if (mavlink_manager_) mavlink_manager_->remove_source(removedId);
            emit port_names_updated(port_names);
            return true;
        }
    }    
    mutex->unlock();
    return false;
}

bool connection_manager::switch_emit_heartbeat(QString port_name_, bool on_off_val)
{
    mutex->lock();
    for (int i = 0; i < n_connections; i++)
    {
        if (port_names[i] == port_name_)
        {
            if (heartbeat_emited[i] != on_off_val)
            {
                QSettings qsettings;
                qsettings.beginGroup("connection_manager");
                qsettings.beginGroup(port_name_);
                Ports[i]->load_settings(qsettings);


                if (on_off_val && Ports[i]->property("active").toBool()) connect(systhread_, &system_status_thread::send_heartbeat_bytes, Ports[i], &Generic_Port::write_to_port);
                else disconnect(systhread_, &system_status_thread::send_heartbeat_bytes, Ports[i], &Generic_Port::write_to_port);
                heartbeat_emited[i] = on_off_val;

                connect(this, &connection_manager::heartbeat_swiched, Ports[i], &Generic_Port::toggle_heartbeat_emited, static_cast<Qt::ConnectionType>(Qt::DirectConnection | Qt::SingleShotConnection));
                emit heartbeat_swiched(on_off_val);
                mutex->unlock();

                Ports[i]->save_settings(qsettings);
                qsettings.endGroup();
                qsettings.endGroup();
                return true;
            }
            else
            {
                mutex->unlock();
                return false;
            }
        }
    }
    mutex->unlock();
    return false;
}

bool connection_manager::is_heartbeat_emited(QString port_name_)
{
    mutex->lock();
    int index = port_names.indexOf(port_name_);
    if (index > -1)
    {
        bool out = heartbeat_emited[index];
        mutex->unlock();
        return out;
    }
    mutex->unlock();
    return false;
}

int connection_manager::write_mavlink_msg_2port(QString port_name_, void* msg_)
{
    QMutexLocker locker(mutex);
    auto *port = id_ports_.value(port_id(port_name_));
    if (!msg_ || !port || !port->property("active").toBool()) return -1;
    int written = -1;
    QMetaObject::invokeMethod(port, [&] { written = port->write_message(msg_); },
                              Qt::BlockingQueuedConnection);
    return written;
}

bool connection_manager::can_command(QString port, uint8_t system, mavlink_enums::mavlink_component_id component)
{
    return is_enabled(port) && mavlink_manager_ && mavlink_manager_->source_has_endpoint(port_id(port), system, component);
}

void connection_manager::remove_all(bool remove_settings)
{
    //stop system thread if running:
    if (systhread_ != NULL) systhread_->requestInterruption();

    //meanwhile terminate everything else:
    while (port_names.size() > 0)
    {
        remove(port_names[0], remove_settings);
    }

    if (systhread_) systhread_->wait();
}

bool connection_manager::get_port_settings(QString port_name_, void* settings_)
{
    mutex->lock();
    for (int i = 0; i < n_connections; i++)
    {
        if (port_names[i] == port_name_)
        {
            connect(this, &connection_manager::port_settings_request, Ports[i], &Generic_Port::get_settings, static_cast<Qt::ConnectionType>(Qt::DirectConnection | Qt::SingleShotConnection));
            emit port_settings_request(settings_);
            // Ports[i]->get_settings(settings_);
            mutex->unlock();
            return true;
        }
    }
    mutex->unlock();
    return false;
}

bool connection_manager::get_port_type(QString port_name_, connection_type &type)
{
    mutex->lock();
    for (int i = 0; i < n_connections; i++)
    {
        if (port_names[i] == port_name_)
        {
            connect(this, &connection_manager::port_type_request, Ports[i], &Generic_Port::get_type, static_cast<Qt::ConnectionType>(Qt::DirectConnection | Qt::SingleShotConnection));
            type = emit port_type_request();
            // type = Ports[i]->get_type();
            mutex->unlock();
            return true;
        }
    }
    mutex->unlock();
    return false;
}

QString connection_manager::get_port_settings_QString(QString port_name_)
{
    QString out = "N/A";
    mutex->lock();
    int index = port_names.indexOf(port_name_);
    if (index > -1)
    {
        connect(this, &connection_manager::port_settings_QString_request, Ports[index], &Generic_Port::get_settings_QString, static_cast<Qt::ConnectionType>(Qt::DirectConnection | Qt::SingleShotConnection));
        connect(this, &connection_manager::port_read_thread_settings_QString_request, PortThreads[index], &port_read_thread::get_settings_QString, static_cast<Qt::ConnectionType>(Qt::DirectConnection | Qt::SingleShotConnection));
        out = "Port Settings:\n";
        out += emit port_settings_QString_request();

        out += "\nThread Settings:\n";
        out += "Processing on arrival\n" + (emit port_read_thread_settings_QString_request());

        out += "\nRelay Targets:";
        if (routing_table[index].size() > 0)
        {
            foreach(quint64 target, routing_table[index])
            {
                out += " " + port_name(target);
            }
        }
        else out += " NONE";
        out += "\n";
        mutex->unlock();
        return out;
    }
    mutex->unlock();
    return out;
}

void connection_manager::save_routing(int index)
{
    QStringList targets;
    for (quint64 id : routing_table[index]) targets.append(QString::number(id));
    QSettings settings;
    settings.setValue("connection_manager/" + port_names[index] + "/routing_ids", targets);
    settings.remove("connection_manager/" + port_names[index] + "/routing_targets");
}

bool connection_manager::get_routing(QString name, QVector<QString> &targets)
{
    QMutexLocker locker(mutex);
    targets.clear();
    const int index = port_names.indexOf(name);
    if (index < 0) return false;
    for (quint64 id : routing_table[index]) {
        const QString target = port_name(id);
        if (!target.isEmpty()) targets.append(target);
    }
    return true;
}

bool connection_manager::add_routing(QString source, QString target)
{
    const int index = port_names.indexOf(source);
    Generic_Port *destination = id_ports_.value(port_id(target));
    if (index < 0 || !destination || port_id(source) == port_id(target)) return false;
    const quint64 id = port_id(target);
    if (!routing_table[index].contains(id)) {
        connect(Ports[index], &Generic_Port::ready_to_forward_new_data,
                destination, &Generic_Port::write_to_port,
                static_cast<Qt::ConnectionType>(Qt::DirectConnection | Qt::UniqueConnection));
        routing_table[index].append(id);
    }
    return true;
}

bool connection_manager::remove_routing(QString source, QString target, bool clearSettings)
{
    const int index = port_names.indexOf(source);
    Generic_Port *destination = id_ports_.value(port_id(target));
    if (index < 0 || !destination) return false;
    disconnect(Ports[index], &Generic_Port::ready_to_forward_new_data, destination, &Generic_Port::write_to_port);
    routing_table[index].removeAll(port_id(target));
    if (clearSettings) save_routing(index);
    return true;
}

void connection_manager::remove_routing(QString target, bool clearSettings)
{
    for (int index = 0; index < port_names.size(); ++index) {
        if (port_names[index] == target) {
            const auto targets = routing_table[index];
            for (quint64 id : targets) remove_routing(target, port_name(id), clearSettings);
        } else remove_routing(port_names[index], target, clearSettings);
    }
}

bool connection_manager::update_routing(QString source, QVector<QString> &targets)
{
    const quint64 id = port_id(source);
    {
        QMutexLocker locker(mutex);
        const int index = port_names.indexOf(source);
        if (index < 0) return false;
        const auto previous = routing_table[index];
        for (quint64 target : previous)
            if (!targets.contains(port_name(target))) remove_routing(source, port_name(target), false);
        for (const QString &target : targets) add_routing(source, target);
        save_routing(index);
    }
    emit connection_info_updated(id);
    return true;
}

void connection_manager::update_kgroundcontrol_settings(kgroundcontrol_settings* kground_control_settings_in_)
{
    emit kgroundcontrol_settings_updated(kground_control_settings_in_);
}

bool connection_manager::get_port(QString name, Generic_Port **port)
{
    if (!port) return false;
    QMutexLocker locker(mutex);
    *port = id_ports_.value(name_ids_.value(name_key(name)), nullptr);
    return *port != nullptr;
}

bool connection_manager::get_port_by_id(quint64 id, Generic_Port **port)
{
    if (!port) return false;
    QMutexLocker locker(mutex);
    *port = id_ports_.value(id, nullptr);
    return *port != nullptr;
}

quint64 connection_manager::port_id(const QString &name) const
{
    return name_ids_.value(name_key(name), 0);
}

QString connection_manager::port_name(quint64 id) const
{
    const auto *port = id_ports_.value(id, nullptr);
    return port ? port->logical_name() : QString();
}

bool connection_manager::rename(quint64 id, const QString &requestedName)
{
    const QString name = requestedName.trimmed();
    const QString oldName = port_name(id);
    if (oldName.isEmpty() || name.isEmpty() || name.contains('/') || name.contains('\\') ||
        (port_id(name) && port_id(name) != id)) return false;
    if (name == oldName) return true;

    QSettings settings;
    QVariantMap values;
    settings.beginGroup("connection_manager/" + oldName);
    for (const QString &key : settings.allKeys()) values.insert(key, settings.value(key));
    settings.endGroup();
    settings.beginGroup("connection_manager/" + name);
    for (auto it = values.cbegin(); it != values.cend(); ++it) settings.setValue(it.key(), it.value());
    settings.setValue("display_name", name);
    settings.endGroup();
    settings.sync();
    if (settings.status() != QSettings::NoError) return false;
#ifdef Q_OS_WIN
    if (oldName.compare(name, Qt::CaseInsensitive) != 0)
#endif
        settings.remove("connection_manager/" + oldName);

    // Migrate existing named selections while numeric routing and source identities remain stable.
    for (const QString &key : settings.allKeys()) {
        if (key.endsWith("/Port_Name") && settings.value(key).toString() == oldName)
            settings.setValue(key, name);
    }
    QMutexLocker locker(mutex);
    const int index = port_names.indexOf(oldName);
    port_names[index] = name;
    name_ids_.remove(name_key(oldName));
    name_ids_.insert(name_key(name), id);
    id_ports_[id]->set_logical_name(name);
    for (int i = 0; i < port_names.size(); ++i) save_routing(i);
    locker.unlock();
    emit port_renamed(id, oldName, name);
    emit port_names_updated(port_names);
    emit connection_info_updated(id);
    return true;
}

bool connection_manager::is_enabled(const QString &name) const
{
    const int index = port_names.indexOf(name);
    return index >= 0 && Ports[index]->property("active").toBool();
}

bool connection_manager::set_enabled(const QString &name, bool enabled)
{
    const int index = port_names.indexOf(name);
    if (index < 0) return false;
    auto *port = Ports[index];
    auto *thread = PortThreads[index];
    const quint64 generation = port->property("generation").toULongLong() + 1;
    disconnect(systhread_, &system_status_thread::send_heartbeat_bytes, port, &Generic_Port::write_to_port);
    QMetaObject::invokeMethod(port, [port, generation] {
        port->setProperty("active", false);
        port->setProperty("generation", generation);
        port->stop();
    }, Qt::BlockingQueuedConnection);
    thread->stop();
    if (mavlink_manager_) mavlink_manager_->remove_source(port_id(name));
    if (enabled) {
        QMetaObject::invokeMethod(port, [&] {
            port->setProperty("lastError", QString());
            enabled = port->start() == 0;
            port->setProperty("active", enabled);
            if (!enabled) port->stop();
        }, Qt::BlockingQueuedConnection);
        if (enabled) {
            QSettings saved;
            saved.beginGroup("connection_manager");
            saved.beginGroup(name);
            generic_thread_settings threadSettings;
            threadSettings.load(saved);
            thread->setProperty("generation", generation);
            thread->start(threadSettings.priority);
            if (heartbeat_emited[index])
                connect(systhread_, &system_status_thread::send_heartbeat_bytes, port, &Generic_Port::write_to_port);
        }
    }
    QSettings settings;
    settings.setValue("connection_manager/" + name + "/enabled", enabled);
    emit port_names_updated(port_names);
    return enabled;
}

bool connection_manager::edit(const QString &name, connection_type type, void *settings,
                              generic_thread_settings *threadSettings)
{
    const int index = port_names.indexOf(name);
    if (index < 0 || Ports[index]->get_type() != type) return false;
    const QString requested = type == Serial
        ? static_cast<serial_settings *>(settings)->get_QString()
        : static_cast<udp_settings *>(settings)->get_QString();
    if (requested == Ports[index]->get_settings_QString() &&
        threadSettings->get_QString() == PortThreads[index]->get_settings_QString()) return true;
    const bool enabled = is_enabled(name);
    set_enabled(name, false);
    QSettings saved;
    saved.beginGroup("connection_manager");
    saved.beginGroup(name);
    if (type == Serial) static_cast<serial_settings *>(settings)->save(saved);
    else static_cast<udp_settings *>(settings)->save(saved);
    threadSettings->save(saved);
    Ports[index]->load_settings(saved);
    QMetaObject::invokeMethod(Ports[index], [port = Ports[index]] { port->setProperty("lastError", QString()); }, Qt::BlockingQueuedConnection);
    PortThreads[index]->update_settings(threadSettings);
    heartbeat_emited[index] = Ports[index]->is_heartbeat_emited();
    saved.endGroup();
    saved.endGroup();
    set_enabled(name, enabled);
    return true;
}
