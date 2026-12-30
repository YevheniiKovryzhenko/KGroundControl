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


#ifndef CONNECTION_MANAGER_H
#define CONNECTION_MANAGER_H

#include <QListWidget>
#include <QWaitCondition>
#include <deque>
#include <QPointer>

#include "hardware_io/generic_port.h"
#include "mavlink_communication/mavlink_inspector.h"
#include "general/threads.h"

/*
 * Port Read Thread Class
 *
 * This object defines generic
 * functionality for any port
 * irrespective of the type.
 */
class port_read_thread : public generic_thread
{
    Q_OBJECT

public:
    explicit port_read_thread(QObject* parent, generic_thread_settings *new_settings, Generic_Port *port,
                              VehicleReportStore::Input reports);
    void receive(const QByteArray &bytes);
    void stop();
    void run() override;

signals:
    void message_received(const mavlink_message_t &message, qint64 timestamp, quint64 generation);

private:
    struct Sample {
        mavlink_message_t message;
        qint64 timestamp;
        quint64 generation;
    };
    void deliver();
    Generic_Port *const port_;
    const VehicleReportStore::Input reports_;
    QWaitCondition available_;
    QByteArray pending_;
    bool reset_parser_ = false;
    std::deque<Sample> samples_;
    bool delivery_pending_ = false;
    quint64 skipped_ = 0;
};


/*
 * System Status Thread Class
 *
 * This object defines system status thread,
 * which runs at 1 Hz and serves as an internal
 * clock / syncronization counter. We need this
 * if we want to sent heartbeat MAVLINK message
 * though any of the ports.
 */
class system_status_thread  : public generic_thread
{
    Q_OBJECT
public:
    explicit system_status_thread(QObject* parent, generic_thread_settings* settings_in_, kgroundcontrol_settings* kground_control_settings_in_);
    ~system_status_thread();

    void run();

public slots:
    void update_kgroundcontrol_settings(kgroundcontrol_settings* kground_control_settings_in_);

signals:
    // Heartbeat as a pre-serialised byte array — safe to pass over QueuedConnection
    // (deep-copied by Qt's event system so the background thread can reuse its stack).
    void send_heartbeat_bytes(QByteArray);

private:
    kgroundcontrol_settings kgroundcontrol_settings_;
};


/*
 * Connection Mannager Class
 *
 * This object defines the core functionality
 * related to Port communication and data forwarding.
 * Internally stores all open ports, forwarding
 * tables and settings. Provides an interface for
 * configuring new connections / links.
 */
class connection_manager : public QObject
{
    Q_OBJECT

public:
    connection_manager(QObject* parent = nullptr);
    ~connection_manager();

signals:
    bool heartbeat_swiched(bool val);
    void kgroundcontrol_settings_updated(kgroundcontrol_settings* kground_control_settings_in_);
    void port_settings_request(void* settings_);
    connection_type port_type_request(void);
    QString port_settings_QString_request(void);
    QString port_read_thread_settings_QString_request(void);

    void port_names_updated(QVector<QString> current_port_names);
    void port_renamed(quint64 id, QString oldName, QString newName);
    void connection_info_updated(quint64 id);

    int write_message(void* message);

    // void port_added(QString port_name);

public slots:
    bool is_unique(QString &in);

    QVector<QString> get_names(void);    
    // void add(QListWidget* widget_, QString &new_port_name, Generic_Port* new_port, port_read_thread* new_port_thread);
    bool add(QString new_port_name, \
             connection_type port_type, void* port_settings_, size_t settings_size,\
             generic_thread_settings* thread_settings_,\
             mavlink_manager* mavlink_manager_);
    bool remove_clear_settings(QString port_name_);
    bool remove(QString port_name_, bool remove_settings);


    unsigned int get_n(void);

    bool switch_emit_heartbeat(QString port_name_, bool on_off_val);
    bool is_heartbeat_emited(QString port_name_);
    int write_mavlink_msg_2port(QString port_name_, void* msg_);
    bool can_command(QString port, uint8_t system, mavlink_enums::mavlink_component_id component);


    QString get_port_settings_QString(QString port_name_);
    bool get_port_settings(QString port_name_, void* settings_);
    bool get_port_type(QString port_name_, connection_type &type);


    void remove_all(bool remove_settings = true);
    // void relay_parsed_hearbeat(void* parsed_heartbeat_msg_);

    bool update_routing(QString src_port_name_, QVector<QString> &routing_port_names);    
    bool get_routing(QString src_port_name_, QVector<QString> &routing_port_names);
    // bool relay_msg(QString src_port_name_, mavlink_message_t &msg);

    void update_kgroundcontrol_settings(kgroundcontrol_settings* kground_control_settings_in_);
    bool load_saved_connections(QSettings &qsettings, mavlink_manager* mavlink_manager_, QStringList &loaded_port_names);
    bool load_routing(QSettings &qsettings);

    bool get_port(QString port_name, Generic_Port** port);
    bool set_enabled(const QString &name, bool enabled);
    bool is_enabled(const QString &name) const;
    quint64 port_id(const QString &name) const;
    QString port_name(quint64 id) const;
    bool rename(quint64 id, const QString &name);
    bool get_port_by_id(quint64 id, Generic_Port **port);
    bool edit(const QString &name, connection_type type, void *settings,
              generic_thread_settings *threadSettings);
private:

    bool add_routing(QString src_port_name_, QString target_port_name);
    bool remove_routing(QString src_port_name_, QString target_port_name, bool clear_settings);
    void remove_routing(QString target_port_name, bool clear_settings);

    QPointer<mavlink_manager> mavlink_manager_;
    QMutex* mutex;
    unsigned int n_connections = 0;

    // Every socket and serial device shares this event loop. Direct routes
    // therefore always execute on the destination device's owning thread.
    QThread io_thread_;
    QVector<Generic_Port*> Ports;
    QVector<QString> port_names;
    QVector<port_read_thread*> PortThreads;
    QVector<bool> heartbeat_emited;

    QVector<QVector<quint64>> routing_table;
    QHash<QString, quint64> name_ids_;
    static QString name_key(const QString &name) {
#ifdef Q_OS_WIN
        return name.toCaseFolded();
#else
        return name;
#endif
    }
    QHash<quint64, Generic_Port *> id_ports_;
    void save_routing(int index);

    system_status_thread* systhread_ = nullptr;
};



#endif // CONNECTION_MANAGER_H
