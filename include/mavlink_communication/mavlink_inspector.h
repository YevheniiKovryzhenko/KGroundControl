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

#ifndef MAVLINK_INSPECTOR_H
#define MAVLINK_INSPECTOR_H
#include "mavlink_communication/source_selection.h"
#include <QHash>
#include <QSet>
#include <QWidget>
#include <QVBoxLayout>
#include <QMutex>
#include <QListWidget>
#include <QVector>
#include <QMap>

#include "hardware_io/button_input.h"
#include "mavlink_communication/flight_mode_controls.h"
#include "mavlink_communication/vehicle_reports.h"
#include "mavlink_communication/vehicle_reports_view.h"
#define MAVLINK_USE_MESSAGE_INFO
#include "all/mavlink.h"
#include "mavlink_communication/mavlink_enum_types.h"
#include "general/settings.h"


// Keep the latest packet and its rate history together for a consistent UI snapshot.
struct MessageSnapshot
{
    mavlink_message_t message{};
    QVector<qint64> timestamps;

    void record(const mavlink_message_t &packet, qint64 arrivalMs);
};
using DebugArraySnapshots = QMap<uint16_t, MessageSnapshot>;

class mavlink_data_aggregator : public QObject
{
    Q_OBJECT

public:
    mavlink_data_aggregator(QObject *parent, uint8_t system, mavlink_enums::mavlink_component_id component);

    const uint8_t sysid;
    const mavlink_enums::mavlink_component_id compid;

    static QString print_one_field(mavlink_message_t* msg, const mavlink_field_info_t* f, int idx);
    bool update(const mavlink_message_t &message, qint64 arrivalMs);
    bool get_msg(const QString &name, mavlink_message_t &message, QVector<qint64> &timestamps) const;
    QStringList messageNames() const;
    DebugArraySnapshots get_debug_arrays() const;

signals:
    void updated(uint8_t sysid_out, mavlink_enums::mavlink_component_id compid_out, QString msg_name);

private:
    mutable QMutex mutex;
    QHash<QString, MessageSnapshot> streams;
    QStringList names; // Preserve first arrival order in the browser.
    DebugArraySnapshots debug_arrays;
};

class mavlink_manager : public QObject
{
    Q_OBJECT

public:
    mavlink_manager(QObject* parent = nullptr);
    ~mavlink_manager();
    source_selection::Target latest_target(int system = 0, int component = -1);
    QList<source_selection::Target> sourceTargets();
    VehicleReportStore *report_store() const { return reports_; }



public slots:
    unsigned int get_n(void);
    bool update(mavlink_message_t &message, qint64 msg_time_stamp);
    bool update_from_source(quint64 source, mavlink_message_t message, qint64 timestamp);
    void remove_source(quint64 source);
    bool source_has_endpoint(quint64 source, uint8_t system, mavlink_enums::mavlink_component_id component);
    bool toggle_arm_state(QString port_name, uint8_t sys_id_, mavlink_enums::mavlink_component_id mav_component_, bool flag, bool force);
    bool send_vehicle_command(QString port, uint8_t system, mavlink_enums::mavlink_component_id component,
        uint16_t command, float p1, float p2, float p3);
    bool send_mode_command(QString port, uint8_t system, mavlink_enums::mavlink_component_id component,
                           uint16_t command, float p1, float p2, float p3);

    bool get_msg(uint8_t sys_id_, mavlink_enums::mavlink_component_id mav_component_, const QString &msg_name, mavlink_message_t &msg_out, QVector<qint64> &timestamps_out);
    DebugArraySnapshots get_debug_arrays(uint8_t sysid, mavlink_enums::mavlink_component_id compid);

    void update_kgroundcontrol_settings(kgroundcontrol_settings* kground_control_settings_in_);
    void clear(void);

    QVector<QString> get_message_names(uint8_t sysid, mavlink_enums::mavlink_component_id compid);
    QVector<uint8_t> get_sysids(void);
    QVector<mavlink_enums::mavlink_component_id> get_compids(uint8_t sysid);

signals:
    QString connection_name(quint64 id);
    quint64 connection_id(const QString &port);
    int write_message(QString port_name, void* message);
    bool target_available(QString port, uint8_t system, mavlink_enums::mavlink_component_id component);
    void source_endpoints_changed();
    void source_message(quint64 source, const mavlink_message_t &message);
    bool updated(uint8_t sysid_out, mavlink_enums::mavlink_component_id compid_out, QString msg_name);
    void sysid_list_changed(QVector<uint8_t> sysid_list_new);
    void compid_list_changed(uint8_t sysid, QVector<mavlink_enums::mavlink_component_id> compid_list_new);

    void get_kgroundcontrol_settings(kgroundcontrol_settings* kground_control_settings_in_);

private slots:
    void relay_updated(uint8_t sysid_out, mavlink_enums::mavlink_component_id compid_out, QString msg_name);


private:
    bool is_new(mavlink_message_t* new_msg);
    bool is_new(mavlink_message_t* new_msg, unsigned int& i);
    bool get_ind(unsigned int& i, uint8_t sys_id_, mavlink_enums::mavlink_component_id mav_component_);

    QMutex* mutex = nullptr;
    QVector<mavlink_data_aggregator*> msgs;
    // Per-port endpoint -> arrival order. Only selector changes need a lookup.
    QHash<quint64, QHash<int, quint64>> source_endpoints_;
    quint64 arrivalOrder_ = 0;

    kgroundcontrol_settings kgroundcontrol_settings_;
    VehicleReportStore *reports_ = nullptr;
};




namespace Ui {
class MavlinkInspector;
}

class MavlinkInspector : public QWidget
{
    Q_OBJECT

public:
    explicit MavlinkInspector(QWidget *parent = nullptr);
    ~MavlinkInspector();
    void set_report_store(VehicleReportStore *store) { vehicle_reports_->setStore(store); }

protected:
    void closeEvent(QCloseEvent *event) override;

public slots:
    //void create_new_slot_btn_display(void* msg_in, qint64 msg_time_stamp);
    bool process_new_msg(uint8_t sysid_, mavlink_enums::mavlink_component_id compid_, QString msg_name);
    void refresh_connection_target();
    void refresh_sources();
    void observe_source_message(quint64 source, const mavlink_message_t &message);

private slots:

    void on_btn_clear_clicked();

    void on_cmbx_sysid_currentTextChanged(const QString &arg1);
    void on_cmbx_compid_currentTextChanged(const QString &arg1);

    void clear_msg_list_container(void);
    void clear_sysid_list(void);
    void clear_compid_list(void);

    void on_btn_arm_clicked();
    void on_btn_disarm_clicked();

    void update_arm_state(void);

    void addStream(uint8_t sysid_, mavlink_enums::mavlink_component_id compid_, QString msg_name);

    void on_checkBox_arm_bind_clicked(bool checked);
    void on_checkBox_disarm_bind_clicked(bool checked);

signals:
    void clear_mav_manager();

    QString connection_name(quint64 id);
    QVector<QString> get_port_names(void);
    bool target_available(QString port, uint8_t system, mavlink_enums::mavlink_component_id component);
    quint64 connection_id(const QString &port);
    bool send_mode_command(QString port, uint8_t system, mavlink_enums::mavlink_component_id component,
                           uint16_t command, float p1, float p2, float p3);
    source_selection::Target preferred_target(int system, int component);
    QVector<uint8_t> get_sysids();
    QVector<mavlink_enums::mavlink_component_id> get_compids(uint8_t sysid);
    QVector<QString> get_message_names(uint8_t sysid, mavlink_enums::mavlink_component_id compid);
    bool toggle_arm_state(QString port_name, uint8_t sys_id_, mavlink_enums::mavlink_component_id mav_component_, bool flag, bool force);

    bool request_get_msg(uint8_t sys_id_, mavlink_enums::mavlink_component_id mav_component_, const QString &msg_name, mavlink_message_t &msg_out, QVector<qint64> &timestamps_out);

    DebugArraySnapshots request_debug_arrays(uint8_t sysid, mavlink_enums::mavlink_component_id compid);


private:
    void updateStreams();
    mavlink_heartbeat_t old_heartbeat{};
    QString heartbeat_target_;
    bool have_heartbeat_ = false;


    Ui::MavlinkInspector *ui;
    QSet<QString> names;

    QMutex* mutex = nullptr;

    ButtonInput arm_input_, disarm_input_;
    FlightModeControls *flight_modes_ = nullptr;
    VehicleReportsView *vehicle_reports_ = nullptr;
    void bind_input(bool arm, bool checked);

};

#endif // MAVLINK_INSPECTOR_H
