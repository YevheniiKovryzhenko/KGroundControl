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

#include <QSemaphore>
#include <QTimer>

#include "mavlink_communication/remote_control_manager.h"
#include "hardware_io/joystick.h"
#include "hardware_io/connection_manager.h"
#include "hardware_io/generic_port.h"
#include "plot/plot_signal_registry.h"
#include <QSettings>
#include <QDebug>
#include <QDateTime>
#include <QSet>
#include <QUuid>
#include <cmath>
#include <algorithm>

void JoystickCommandSettings::ArmDisarmParams::save(QSettings &s) const {
    s.beginGroup("arm_disarm");
    s.setValue("forceArm", forceArm);
    s.setValue("forceDisarm", forceDisarm);
    s.endGroup();
}

void JoystickCommandSettings::ArmDisarmParams::load(QSettings &s) {
    s.beginGroup("arm_disarm");
    forceArm = s.value("forceArm", false).toBool();
    forceDisarm = s.value("forceDisarm", false).toBool();
    s.endGroup();
}

void JoystickCommandSettings::SetModeParams::save(QSettings &s) const {
    s.beginGroup("set_mode");
    s.remove("");
    for (auto it = modeKeys.cbegin(); it != modeKeys.cend(); ++it) s.setValue(QString::number(it.key()), it.value());
    s.endGroup();
}

void JoystickCommandSettings::SetModeParams::load(QSettings &s) {
    modeKeys.clear(); s.beginGroup("set_mode");
    for (const auto &key : s.childKeys()) { bool ok = false; const int role = key.toInt(&ok); if (ok) modeKeys[role] = s.value(key).toString(); }
    s.endGroup();
}

void JoystickCommandSettings::save(QSettings &s) const {
    s.setValue("name", name);
    s.setValue("enabled", enabled);
    s.setValue("uid", uid);
    s.setValue("Port_Name", Port_Name);
    s.setValue("sysid", sysid);
    s.setValue("compid", static_cast<int>(compid));
    armDisarm.save(s);
    setMode.save(s);
}

void JoystickCommandSettings::load(QSettings &s) {
    name = s.value("name", "Commands").toString();
    enabled = s.value("enabled", true).toBool();
    uid = s.value("uid").toString();
    Port_Name = s.value("Port_Name").toString();
    sysid = s.value("sysid", 0).toUInt();
    compid = static_cast<mavlink_enums::mavlink_component_id>(s.value("compid", 0).toInt());
    armDisarm.load(s);
    setMode.load(s);
}

// JoystickRelayThread implementation and sharedRoleValues
namespace remote_control {

    QVector<QString> relayFieldNames(const JoystickRelaySettings& settings)
    {
        QVector<QString> fields;
        switch (settings.msg_option) {
        case JoystickRelaySettings::mavlink_manual_control:
            fields = {"x", "y", "z", "r"};
            for (int b = 1; b <= 16; ++b) fields.append(QString("button%1").arg(b));
            if (settings.enable_extensions) {
                for (int b = 1; b <= 16; ++b) fields.append(QString("button2_%1").arg(b));
                fields << "s" << "t" << "aux1" << "aux2" << "aux3" << "aux4" << "aux5" << "aux6";
            }
            break;
        case JoystickRelaySettings::mavlink_rc_channels:
        case JoystickRelaySettings::mavlink_rc_channels_overwrite:
            for (int ch = 1; ch <= 18; ++ch) fields.append(QString("chan%1").arg(ch));
            break;
        }
        return fields;
    }

    QString relayPlotSignalId(const JoystickRelaySettings& settings, const QString& fieldName)
    {
        if (settings.uid.isEmpty() || fieldName.isEmpty()) return QString();
        return QString("remote_control/%1/%2").arg(settings.uid, fieldName);
    }

    QString relayPlotSignalLabel(const QString& relayName, const QString& fieldName)
    {
        return QString("Remote Control | %1.%2").arg(relayName, fieldName);
    }

    static QSet<QString> relayPlotSignalIds(const JoystickRelaySettings& settings)
    {
        QSet<QString> out;
        const auto fields = relayFieldNames(settings);
        out.reserve(fields.size());
        for (const auto& field : fields) {
            const QString id = relayPlotSignalId(settings, field);
            if (!id.isEmpty()) out.insert(id);
        }
        return out;
    }

    static void untagRelayPlotSignals(const JoystickRelaySettings& settings)
    {
        const auto ids = relayPlotSignalIds(settings);
        for (const auto& id : ids) {
            PlotSignalRegistry::instance().untagSignal(id);
        }
    }

    JoystickRelayThread::JoystickRelayThread(QObject* parent,
                                            generic_thread_settings* thread_settings,
                                            const JoystickRelaySettings& relay_settings,
                                            kgroundcontrol_settings* kgroundcontrol_settings_in,
                                            const QVector<int>& field_roles)
        : generic_thread(parent, thread_settings),
        relaySettings(relay_settings),
        fieldRoles(field_roles)
    {
        stopRequested = false;

        update_kgroundcontrol_settings(kgroundcontrol_settings_in);
    }

    JoystickRelayThread::~JoystickRelayThread() {
        requestStop();
    }

    void JoystickRelayThread::requestStop() {
        QMutexLocker locker(mutex);
        stopRequested = true;
    }

    void JoystickRelayThread::updateSettings(const JoystickRelaySettings& relay_settings, const QVector<int>& field_roles) {
        QMutexLocker locker(mutex);
        relaySettings = relay_settings;
        fieldRoles = field_roles;
    }

    QString JoystickRelayThread::portName() const {
        QMutexLocker locker(mutex);
        return relaySettings.Port_Name;
    }

    JoystickRelaySettings JoystickRelayThread::currentSettings() {
        QMutexLocker locker(mutex);
        return relaySettings;
    }

    void JoystickRelayThread::updateEnabledState(bool enabled, bool autoDisabled) {
        QMutexLocker locker(mutex);
        relaySettings.enabled = enabled;
        relaySettings.auto_disabled = autoDisabled;
    }

    void JoystickRelayThread::update_kgroundcontrol_settings(kgroundcontrol_settings* kground_control_settings_in_) {
        if (!kground_control_settings_in_) return;
        QMutexLocker locker(mutex);
        kgroundcontrol_settings_ = *kground_control_settings_in_;
    }

    // ---------------------------------------------------------------------------
    // Pack the current role values into a MAVLink message and return the raw bytes.
    void JoystickRelayThread::updateFieldValues(const QVector<QString> &values) {
        QMutexLocker locker(mutex);fieldValues=values;
    }

    // Role assignments and constant values follow relayFieldNames() order.
    QByteArray encodeJoystickControls(const JoystickRelaySettings& s,
                                        const QVector<int>& fieldRoles,
                                        kgroundcontrol_settings kgc_settings, const QVector<QString> &values)
    {
        thread_local mavlink_status_t txStatus{};
        const auto roles = sharedRoleValues().getAllValues();
        for (int role : fieldRoles) {
            if (role <= 0) continue;
            const auto it = roles.constFind(role);
            if (it == roles.cend() || !std::isfinite(it.value())) return {};
        }
        // Returns the current role output for field fi, or 0.0 if unassigned.
        auto getVal = [&](int fi) -> qreal {
            if (fi < 0) return 0.0;
            int role = fieldRoles.value(fi, 0);
            if (role <= 0) { bool ok=false;const double value=values.value(fi).toDouble(&ok);return ok && std::isfinite(value) ? value : 0.0; }
            return roles.value(role);
        };
        // True when field fi has a role assigned.
        auto hasRole = [&](int fi) -> bool {
            if(fi < 0)return false;
            if(fi < fieldRoles.size() && fieldRoles[fi]>0)return true;
            bool ok=false;const double value=values.value(fi).toDouble(&ok);return ok && std::isfinite(value);
        };
        // For RC channel messages: UINT16_MAX means unassigned ("not available" / "ignore").
        auto getChan = [&](int fi) -> uint16_t {
            if (!hasRole(fi)) return UINT16_MAX;
            return static_cast<uint16_t>(std::clamp(getVal(fi), 0.0, 65535.0));
        };

        mavlink_message_t msg{};

        switch (s.msg_option) {

        case JoystickRelaySettings::mavlink_manual_control: {
            // Base fields:
            //   0-3  : x, y, z, r  (int16_t axes)
            //   4-19 : button bits 0-15  packed into uint16_t 'buttons'
            // Extension fields (when s.enable_extensions):
            //   20-35: button2 bits 0-15 packed into uint16_t 'buttons2'
            //   36   : s  (pitch-only axis)
            //   37   : t  (roll-only axis)
            //   38-43: aux1..aux6
            // MANUAL_CONTROL uses normalized inputs, including constant fields.
            auto manualAxis = [&](int field) -> int16_t {
                const double value = getVal(field);
                return static_cast<int16_t>(std::round(std::clamp(value, field == 2 ? 0.0 : -1.0, 1.0) * 1000));
            };
            const int16_t x = hasRole(0) ? manualAxis(0) : INT16_MAX;
            const int16_t y = hasRole(1) ? manualAxis(1) : INT16_MAX;
            const int16_t z = hasRole(2) ? manualAxis(2) : INT16_MAX;
            const int16_t r = hasRole(3) ? manualAxis(3) : INT16_MAX;
            uint16_t buttons = 0;
            for (int b = 0; b < 16; ++b)
                if (getVal(4 + b) > 0.5) buttons |= static_cast<uint16_t>(1u << b);
            uint16_t buttons2 = 0;
            uint8_t  ext = 0;
            int16_t  sv = 0, tv = 0;
            int16_t  aux[6] = {};
            if (s.enable_extensions) {
                for (int b = 0; b < 16; ++b)
                    if (getVal(20 + b) > 0.5) buttons2 |= static_cast<uint16_t>(1u << b);
                sv = manualAxis(36);
                tv = manualAxis(37);
                if (hasRole(36)) ext |= static_cast<uint8_t>(1u << 0); // s valid
                if (hasRole(37)) ext |= static_cast<uint8_t>(1u << 1); // t valid
                for (int a = 0; a < 6; ++a) {
                    aux[a] = manualAxis(38 + a);
                    if (hasRole(38 + a)) ext |= static_cast<uint8_t>(1u << (2 + a));
                }
            }
            mavlink_msg_manual_control_pack_status(
                kgc_settings.sysid, kgc_settings.compid, &txStatus, &msg,
                s.sysid,
                x, y, z, r,
                buttons, buttons2,
                ext,
                sv, tv,
                aux[0], aux[1], aux[2], aux[3], aux[4], aux[5]);
            break;
        }

        case JoystickRelaySettings::mavlink_rc_channels: {
            // All 18 channels; unassigned channels get UINT16_MAX ("not available").
            mavlink_rc_channels_t rc{};
            rc.time_boot_ms = 0;
            rc.chan1_raw  = getChan(0);
            rc.chan2_raw  = getChan(1);
            rc.chan3_raw  = getChan(2);
            rc.chan4_raw  = getChan(3);
            rc.chan5_raw  = getChan(4);
            rc.chan6_raw  = getChan(5);
            rc.chan7_raw  = getChan(6);
            rc.chan8_raw  = getChan(7);
            rc.chan9_raw  = getChan(8);
            rc.chan10_raw = getChan(9);
            rc.chan11_raw = getChan(10);
            rc.chan12_raw = getChan(11);
            rc.chan13_raw = getChan(12);
            rc.chan14_raw = getChan(13);
            rc.chan15_raw = getChan(14);
            rc.chan16_raw = getChan(15);
            rc.chan17_raw = getChan(16);
            rc.chan18_raw = getChan(17);
            // chancount: highest assigned channel index + 1 (0 if none assigned)
            uint8_t chancount = 0;
            for (int ch = 17; ch >= 0; --ch)
                if (hasRole(ch)) { chancount = static_cast<uint8_t>(ch + 1); break; }
            rc.chancount = chancount;
            rc.rssi = UINT8_MAX;
            mavlink_msg_rc_channels_encode_status(
                kgc_settings.sysid, kgc_settings.compid, &txStatus, &msg, &rc);
            break;
        }

        case JoystickRelaySettings::mavlink_rc_channels_overwrite: {
            mavlink_rc_channels_override_t ov{};
            ov.target_system    = s.sysid;
            ov.target_component = static_cast<uint8_t>(s.compid);
            ov.chan1_raw  = getChan(0);
            ov.chan2_raw  = getChan(1);
            ov.chan3_raw  = getChan(2);
            ov.chan4_raw  = getChan(3);
            ov.chan5_raw  = getChan(4);
            ov.chan6_raw  = getChan(5);
            ov.chan7_raw  = getChan(6);
            ov.chan8_raw  = getChan(7);
            ov.chan9_raw  = getChan(8);
            ov.chan10_raw = getChan(9);
            ov.chan11_raw = getChan(10);
            ov.chan12_raw = getChan(11);
            ov.chan13_raw = getChan(12);
            ov.chan14_raw = getChan(13);
            ov.chan15_raw = getChan(14);
            ov.chan16_raw = getChan(15);
            ov.chan17_raw = getChan(16);
            ov.chan18_raw = getChan(17);
            mavlink_msg_rc_channels_override_encode_status(
                kgc_settings.sysid, kgc_settings.compid, &txStatus, &msg, &ov);
            break;
        }
        }

        uint8_t buf[MAVLINK_MAX_PACKET_LEN]{};
        unsigned len = mavlink_msg_to_send_buffer(buf, &msg);
        return QByteArray(reinterpret_cast<const char*>(buf), static_cast<int>(len));
    }

    void JoystickRelayThread::run() {
        StreamClock cadence;
        while (true) {
            QMutexLocker lk(mutex);
            if (stopRequested) break;
            const int hz = relaySettings.update_rate_hz > 0 ? relaySettings.update_rate_hz : 40;
            if (relaySettings.enabled) {
                // Pack and send MAVLink bytes to the configured port.
                const auto settingsCopy = relaySettings;
                const auto rolesCopy = fieldRoles;
                const auto valuesCopy = fieldValues;
                const auto kgc_settings_copy = kgroundcontrol_settings_;
                lk.unlock();
                if (!settingsCopy.Port_Name.isEmpty()) {
                    QByteArray packed = encodeJoystickControls(settingsCopy, rolesCopy, kgc_settings_copy, valuesCopy);
                    if (!packed.isEmpty())
                        emit write_to_port(packed);
                }

                // Publish tagged relay field samples for plotting independent of UI lifetime.
                const QString base = QString("remote_control/%1/").arg(settingsCopy.uid);
                const auto taggedIds = PlotSignalRegistry::instance().taggedIdsByPrefix(base);
                if (!taggedIds.isEmpty()) {
                    const auto fields = relayFieldNames(settingsCopy);
                    const qint64 t_ns = QDateTime::currentDateTimeUtc().toMSecsSinceEpoch() * 1000000LL;
                    for (int fi = 0; fi < fields.size(); ++fi) {
                        const QString id = relayPlotSignalId(settingsCopy, fields[fi]);
                        if (id.isEmpty() || !taggedIds.contains(id)) continue;

                        double value = 0.0;
                        if (fi >= 0 && fi < rolesCopy.size()) {
                            const int role = rolesCopy[fi];
                            if (role > 0) value = sharedRoleValues().getValue(role);
                            else value = valuesCopy.value(fi).toDouble();
                        }
                        PlotSignalRegistry::instance().appendSample(id, t_ns, value);
                    }
                }
            } else {
                lk.unlock();
            }
            cadence.wait(std::clamp(hz, 1, 1000));
        }
    }

    // Global accessor for shared role values (singleton)
    SharedRoleValues& sharedRoleValues() {
        static SharedRoleValues instance;
        return instance;
    }

    // Global storage for raw unassigned joystick values (see header comment)
    void SharedRawValues::setAxisValue(int joystick, int axis, qreal value) {
        QMutexLocker locker(&mutex);
        axisMap[{joystick, axis}] = value;
    }

    qreal SharedRawValues::getAxisValue(int joystick, int axis) {
        QMutexLocker locker(&mutex);
        return axisMap.value({joystick, axis}, 0.0);
    }

    void SharedRawValues::setPovValue(int joystick, int pov, qreal value) {
        QMutexLocker locker(&mutex);
        povMap[{joystick, pov}] = value;
    }

    qreal SharedRawValues::getPovValue(int joystick, int pov) {
        QMutexLocker locker(&mutex);
        return povMap.value({joystick, pov}, 0.0);
    }

    SharedRawValues& sharedRawValues() {
        static SharedRawValues instance;
        return instance;
    }

    // ---------------------------------------------------------------------------
    // manager private helpers: role broadcast

    void manager::emitRoleAssignmentsChanged()
    {
        QList<int> assigned;
        for (auto *m : m_axisManagers)
            if (m && m->role() > 0) assigned.append(m->role());
        for (auto *m : m_buttonManagers)
            if (m && m->role() > 0) assigned.append(m->role());
        for (auto *m : m_povManagers)
            if (m && m->role() > 0) assigned.append(m->role());
        emit roleAssignmentsChanged(assigned);
    }

    void manager::subscribeAxisManager(channel::axis::joystick::manager *m)
    {
        if (!m) return;
        // forward assigned values to the global broadcast signal (direct connection for
        // low latency; the slot itself is thread-safe – it only emits a signal)
        connect(m, &channel::axis::joystick::manager::assigned_value_updated,
                this, [this](int role, qreal val){ 
                    emit roleValueUpdated(role, val); 
                },
                Qt::DirectConnection);
        // whenever a role is set or unset, update the role assignment list
        connect(m, &channel::axis::joystick::manager::role_updated,
                this, [this](int){ emitRoleAssignmentsChanged(); },
                Qt::DirectConnection);
    }

    void manager::subscribeButtonManager(channel::button::joystick::manager *m)
    {
        if (!m) return;
        connect(m, &channel::button::joystick::manager::assigned_value_updated,
                this, [this](int role, qreal val){ 
                    emit roleValueUpdated(role, val); 
                },
                Qt::DirectConnection);
        connect(m, &channel::button::joystick::manager::role_updated,
                this, [this](int){ emitRoleAssignmentsChanged(); },
                Qt::DirectConnection);
    }

    void manager::subscribePovManager(channel::pov::joystick::manager *m)
    {
        if (!m) return;
        connect(m, &channel::pov::joystick::manager::assigned_value_updated,
                this, [this](int role, qreal val){ 
                    emit roleValueUpdated(role, val); 
                },
                Qt::DirectConnection);
        connect(m, &channel::pov::joystick::manager::role_updated,
                this, [this](int){ emitRoleAssignmentsChanged(); },
                Qt::DirectConnection);
    }

    int manager::relayCount() const {
        return m_relayThreads.size();
    }

    JoystickRelayThread* manager::relayThread(int idx) const {
        if (idx < 0 || idx >= m_relayThreads.size()) return nullptr;
        return m_relayThreads.at(idx);
    }

    // ---------------------------------------------------------------------------
    // Connection management — all methods called from the main thread.

    void manager::setConnectionManager(connection_manager *cm, mavlink_manager *mavlink)
    {
        m_connectionManager = cm;
        m_mavlink = mavlink;
        connect(cm, &connection_manager::port_names_updated, this, &manager::refreshTargets);
        connect(mavlink, &mavlink_manager::source_endpoints_changed, this, &manager::refreshTargets);
        refreshTargets();
        connect(cm, &connection_manager::port_renamed, this,
                [this](quint64, const QString &oldName, const QString &newName) { renamePort(oldName, newName); });
    }

    // checkRelayConnectable: port in avail list AND sysid seen AND compid observed.
    bool manager::checkRelayConnectable(int idx)
    {
        if (idx < 0 || idx >= m_relayThreads.size()) return false;
        auto *th = m_relayThreads.at(idx);
        if (!th) return false;
        JoystickRelaySettings s = th->currentSettings();
        return m_connectionManager && m_connectionManager->can_command(s.Port_Name, s.sysid, s.compid);
    }

    // rewireRelayPort: disconnect from old port, connect to current port if available.
    void manager::rewireRelayPort(int idx)
    {
        if (!m_connectionManager) return;
        if (idx < 0 || idx >= m_relayThreads.size()) return;
        while (m_relayCurWiredPort.size() <= idx) m_relayCurWiredPort.append(QString());

        auto *th = m_relayThreads.at(idx);
        if (!th) return;

        QString desired = th->portName();

        // Disconnect from previously wired port if different
        if (!m_relayCurWiredPort[idx].isEmpty() && m_relayCurWiredPort[idx] != desired) {
            Generic_Port *oldPort = nullptr;
            if (m_connectionManager->get_port(m_relayCurWiredPort[idx], &oldPort) && oldPort)
                disconnect(th, &JoystickRelayThread::write_to_port,
                        oldPort, &Generic_Port::write_to_port);
            m_relayCurWiredPort[idx].clear();
        }

        if (desired.isEmpty() || !m_connectionManager->is_enabled(desired)) return;
        if (m_relayCurWiredPort[idx] == desired) return; // already wired

        Generic_Port *newPort = nullptr;
        if (m_connectionManager->get_port(desired, &newPort) && newPort) {
            connect(th, &JoystickRelayThread::write_to_port,
                    newPort, &Generic_Port::write_to_port,
                    Qt::QueuedConnection);
            m_relayCurWiredPort[idx] = desired;
        }
    }

    // applyConnectability: evaluate whether relay should run; update thread and wire.
    void manager::applyConnectability(int idx)
    {
        if (idx < 0 || idx >= m_relayThreads.size()) return;
        while (m_relayCurWiredPort.size() <= idx) m_relayCurWiredPort.append(QString());

        auto *th = m_relayThreads[idx];
        if (!th) return;

        JoystickRelaySettings s = th->currentSettings();
        // userWants: true if user intentionally enabled, or was auto-disabled (still intends it on)
        bool userWants   = s.enabled || s.auto_disabled;
        bool connectable = checkRelayConnectable(idx);
        bool shouldRun   = userWants && connectable;
        // isRunning: true when thread is effectively running (enabled and NOT auto-disabled)
        bool isRunning   = s.enabled && !s.auto_disabled;

        if (shouldRun != isRunning) {
            if (shouldRun) {
                th->updateEnabledState(true, false);
                if (idx < m_relaySettings.size()) {
                    m_relaySettings[idx].enabled = true;
                    m_relaySettings[idx].auto_disabled = false;
                }
                rewireRelayPort(idx);
            } else {
                // preserve user intent via auto_disabled if they wanted it on
                th->updateEnabledState(false, userWants);
                if (idx < m_relaySettings.size()) {
                    m_relaySettings[idx].enabled = false;
                    m_relaySettings[idx].auto_disabled = userWants;
                }
                // disconnect stale wiring
                if (!m_relayCurWiredPort[idx].isEmpty()) {
                    Generic_Port *p = nullptr;
                    if (m_connectionManager &&
                        m_connectionManager->get_port(m_relayCurWiredPort[idx], &p) && p)
                        disconnect(th, &JoystickRelayThread::write_to_port,
                                p, &Generic_Port::write_to_port);
                    m_relayCurWiredPort[idx].clear();
                }
            }
        } else if (isRunning) {
            // Still running — ensure port is wired (e.g. after port name change)
            rewireRelayPort(idx);
        }
        // Always notify UI so the enable checkbox enabled-state tracks connectable
        // even when the run state hasn't changed (e.g. relay not yet enabled by the
        // user but port/sysid/compid just became available for the first time).
        emit relayStateChanged(idx, connectable, userWants);
    }

    void manager::renamePort(const QString &oldName, const QString &newName)
    {
        for (QString &name : m_relayCurWiredPort) if (name == oldName) name = newName;
        for (int index = 0; index < m_relaySettings.size(); ++index) {
            if (m_relaySettings[index].Port_Name != oldName) continue;
            auto settings = m_relaySettings[index];
            settings.Port_Name = newName;
            updateRelaySettings(index, settings);
        }
        for (int index = 0; index < m_commandSettings.size(); ++index) {
            if (m_commandSettings[index].Port_Name != oldName) continue;
            auto settings = m_commandSettings[index];
            settings.Port_Name = newName;
            updateCommandSettings(index, settings);
        }
        saveRelays();
        saveCommands();
    }

    QStringList manager::portNames() const
    {
        return m_connectionManager ? m_connectionManager->get_names() : QStringList{};
    }

    QList<source_selection::Target> manager::availableTargets() const
    {
        return m_mavlink ? m_mavlink->sourceTargets() : QList<source_selection::Target>{};
    }

    // Complete only missing fields of a disabled output. A partial configuration
    // must match one observed route, never a mixture of different vehicles.
    static bool completeTarget(auto &settings, const QList<source_selection::Target> &targets)
    {
        if (settings.enabled || (settings.sysid && settings.compid != mavlink_enums::ALL &&
                                 !settings.Port_Name.isEmpty())) return false;
        for (const auto &target : targets) {
            if (settings.sysid && settings.sysid != target.system) continue;
            if (settings.compid != mavlink_enums::ALL && settings.compid != target.component) continue;
            if (!settings.Port_Name.isEmpty() && settings.Port_Name != target.port) continue;
            settings.sysid = target.system;
            settings.compid = static_cast<mavlink_enums::mavlink_component_id>(target.component);
            settings.Port_Name = target.port;
            return true;
        }
        return false;
    }

    void manager::refreshTargets()
    {
        const auto targets = availableTargets();
        bool changed = false;
        for (int i = 0; i < relayCount(); ++i) {
            auto settings = relaySettings(i);
            if (!settings.auto_disabled && completeTarget(settings, targets)) {
                updateRelaySettings(i, settings);
                changed = true;
            } else {
                applyConnectability(i);
            }
        }
        if (changed) saveRelays();
        for (int i = 0; i < commandCount(); ++i) {
            auto settings = commandSettings(i);
            if (completeTarget(settings, targets)) updateCommandSettings(i, settings);
            else applyCommandConnectability(i);
        }
        emit targetsChanged();
    }

    void manager::setRelayUserEnabled(int idx, bool enabled)
    {
        if (idx < 0 || idx >= m_relayThreads.size()) return;
        auto *th = m_relayThreads[idx];
        if (!th) return;
        // User explicitly set intent — clear auto_disabled
        th->updateEnabledState(enabled, false);
        if (idx < m_relaySettings.size()) {
            m_relaySettings[idx].enabled = enabled;
            m_relaySettings[idx].auto_disabled = false;
        }
        applyConnectability(idx);
    }

    bool manager::isRelayConnectable(int idx)
    {
        return checkRelayConnectable(idx);
    }

    QString manager::relayName(int idx) const
    {
        if (idx < 0 || idx >= m_relayNames.size())
            return QString("Relay %1").arg(idx + 1);
        return m_relayNames.at(idx);
    }

    JoystickRelaySettings manager::relaySettings(int idx) const
    {
        if (idx < 0 || idx >= m_relaySettings.size()) return JoystickRelaySettings{};
        return m_relaySettings.at(idx);
    }

    QVector<int> manager::relayFieldRoles(int idx) const
    {
        if (idx < 0 || idx >= m_relayFieldRoles.size()) return {};
        return m_relayFieldRoles.at(idx);
    }

    QVector<QString> manager::relayFieldValues(int idx) const
    {
        if (idx < 0 || idx >= m_relayFieldValues.size()) return {};
        return m_relayFieldValues.at(idx);
    }

    void manager::setRelayName(int idx, const QString& name)
    {
        if (idx < 0 || idx >= m_relayNames.size()) return;
        m_relayNames[idx] = name;
        emit relaySettingsChanged(idx);
    }

    void manager::updateRelaySettings(int idx, const JoystickRelaySettings& s)
    {
        if (idx < 0 || idx >= m_relaySettings.size()) return;
        const JoystickRelaySettings prev = m_relaySettings.value(idx);
        JoystickRelaySettings next = s;
        if (!next.auto_disabled && (!next.sysid || next.compid == mavlink_enums::ALL || next.Port_Name.isEmpty()))
            completeTarget(next, availableTargets());
        if (next.uid.isEmpty()) next.uid = prev.uid;
        if (next.uid.isEmpty()) next.uid = QUuid::createUuid().toString(QUuid::WithoutBraces);

        // If relay schema changed, remove no-longer-valid plot topics for this relay.
        const auto prevIds = relayPlotSignalIds(prev);
        const auto nextIds = relayPlotSignalIds(next);
        for (const auto& id : prevIds) {
            if (!nextIds.contains(id)) {
                PlotSignalRegistry::instance().untagSignal(id);
            }
        }

        m_relaySettings[idx] = next;
        if (idx < m_relayThreads.size() && m_relayThreads[idx])
            m_relayThreads[idx]->updateSettings(next, m_relayFieldRoles.value(idx));
        applyConnectability(idx);
        emit relaySettingsChanged(idx);
    }

    void manager::updateRelayFieldRoles(int idx, const QVector<int>& roles)
    {
        if (idx < 0 || idx >= m_relayFieldRoles.size()) return;
        m_relayFieldRoles[idx] = roles;
        if (idx < m_relayThreads.size() && m_relayThreads[idx])
            m_relayThreads[idx]->updateSettings(m_relaySettings.value(idx), roles);
        emit relaySettingsChanged(idx);
    }

    void manager::updateRelayFieldValues(int idx, const QVector<QString>& vals)
    {
        if (idx < 0 || idx >= m_relayFieldValues.size()) return;
        m_relayFieldValues[idx] = vals;
        if(idx<m_relayThreads.size() && m_relayThreads[idx])m_relayThreads[idx]->updateFieldValues(vals);
        saveRelays();
        emit relaySettingsChanged(idx);
    }

    void manager::addRelay(const QString& name,
                                        const JoystickRelaySettings& s,
                                        const QVector<int>& roles,
                                        const QVector<QString>& vals)
    {
        JoystickRelaySettings settings = s;
        if (!settings.auto_disabled) completeTarget(settings, availableTargets());
        if (settings.uid.isEmpty()) settings.uid = QUuid::createUuid().toString(QUuid::WithoutBraces);

        generic_thread_settings ts;
        ts.priority = static_cast<QThread::Priority>(settings.priority);
        mutex->lock();
        kgroundcontrol_settings kgs_settings_copy = kgroundcontrol_settings_;
        mutex->unlock();
        auto *th = new JoystickRelayThread(nullptr, &ts, settings, &kgs_settings_copy, roles);
        connect(this, &manager::kgroundcontrol_settings_updated, th, &JoystickRelayThread::update_kgroundcontrol_settings, Qt::DirectConnection);
        th->updateFieldValues(vals);
        th->start();

        m_relayThreads.append(th);
        m_relaySettings.append(settings);
        m_relayFieldRoles.append(roles);
        m_relayNames.append(name);
        m_relayFieldValues.append(vals);
        while (m_relayCurWiredPort.size() < m_relayThreads.size())
            m_relayCurWiredPort.append(QString());

        int newIdx = m_relayThreads.size() - 1;
        applyConnectability(newIdx);
        saveRelays();
        emit relayCountChanged();
    }

    void manager::removeRelay(int idx)
    {
        if (idx < 0 || idx >= m_relayThreads.size()) return;

        const JoystickRelaySettings removedSettings = m_relaySettings.value(idx);
        untagRelayPlotSignals(removedSettings);

        auto *th = m_relayThreads[idx];
        if (th) {
            // Disconnect from wired port before stopping
            if (idx < m_relayCurWiredPort.size() && !m_relayCurWiredPort[idx].isEmpty()) {
                Generic_Port *p = nullptr;
                if (m_connectionManager &&
                    m_connectionManager->get_port(m_relayCurWiredPort[idx], &p) && p)
                    disconnect(th, &JoystickRelayThread::write_to_port,
                            p, &Generic_Port::write_to_port);
            }
            th->requestStop();
            th->wait();
            delete th;
        }

        m_relayThreads.removeAt(idx);
        m_relaySettings.removeAt(idx);
        m_relayFieldRoles.removeAt(idx);
        if (idx < m_relayNames.size())       m_relayNames.removeAt(idx);
        if (idx < m_relayFieldValues.size()) m_relayFieldValues.removeAt(idx);
        if (idx < m_relayCurWiredPort.size()) m_relayCurWiredPort.removeAt(idx);

        saveRelays();
        emit relayCountChanged();
    }

    void manager::saveRelays()
    {
        QSettings s;
        s.beginGroup("joystick_manager");
        s.setValue("relay/count", m_relaySettings.size());

        // Resolve the meta enum for conversion
        QMetaEnum metaEnum = QMetaEnum::fromType<channel::enums::role>();

        for (int i = 0; i < m_relaySettings.size(); ++i) {
            s.beginGroup(QString("relay/%1").arg(i));
            const JoystickRelaySettings &rs = m_relaySettings[i];
            s.setValue("name", m_relayNames.value(i, QString("Relay %1").arg(i + 1)));
            s.setValue("uid", rs.uid);
            s.setValue("Port_Name", rs.Port_Name);
            s.setValue("msg_option", static_cast<int>(rs.msg_option));
            s.setValue("sysid", rs.sysid);
            s.setValue("compid", static_cast<int>(rs.compid));
            s.setValue("update_rate_hz", static_cast<int>(rs.update_rate_hz));
            s.setValue("priority", static_cast<int>(rs.priority));
            s.setValue("enabled", rs.enabled);
            s.setValue("auto_disabled", rs.auto_disabled);
            s.setValue("enable_extensions", rs.enable_extensions);

            const QVector<int> &roles = m_relayFieldRoles.value(i);
            s.beginWriteArray("field_roles");
            for (int j = 0; j < roles.size(); ++j) {
                s.setArrayIndex(j);
                
                // Fallback to "UNUSED" if the integer isn't valid in the meta enum
                const char* key = metaEnum.valueToKey(roles[j]);
                QString roleStr = key ? QString::fromUtf8(key) : QStringLiteral("UNUSED");
                
                s.setValue("role", roleStr); 
            }
            s.endArray();

            const QVector<QString> &fvals = m_relayFieldValues.value(i);
            s.beginWriteArray("field_values");
            for (int j = 0; j < fvals.size(); ++j) {
                s.setArrayIndex(j);
                s.setValue("value", fvals[j]);
            }
            s.endArray();

            s.endGroup();
        }
        s.endGroup();
    }

    void manager::loadRelays()
    {
        // Load relay entries from settings and spawn JoystickRelayThread instances
        QSettings s;
        s.beginGroup("joystick_manager");
        int count = s.value("relay/count", 0).toInt();

        // Resolve the meta enum for inverse lookup
        QMetaEnum metaEnum = QMetaEnum::fromType<channel::enums::role>();

        for (int i = 0; i < count; ++i) {
            s.beginGroup(QString("relay/%1").arg(i));
            JoystickRelaySettings settings;
            settings.uid = s.value("uid", QString()).toString();
            if (settings.uid.isEmpty()) {
                s.endGroup();
                continue;
            }
            settings.Port_Name = s.value("Port_Name", QString()).toString();
            settings.msg_option = static_cast<JoystickRelaySettings::msg_opt>(s.value("msg_option", 0).toInt());
            settings.sysid = s.value("sysid", 0).toUInt();
            settings.compid = static_cast<mavlink_enums::mavlink_component_id>(s.value("compid", 0).toInt());
            settings.update_rate_hz = s.value("update_rate_hz", 40).toUInt();
            settings.priority = s.value("priority", 0).toInt();
            settings.enabled = s.value("enabled", false).toBool();
            settings.auto_disabled = s.value("auto_disabled", false).toBool();
            settings.enable_extensions = s.value("enable_extensions", false).toBool();

            QVector<int> roles;
            int fieldCount = s.beginReadArray("field_roles");
            for (int idx = 0; idx < fieldCount; ++idx) {
                s.setArrayIndex(idx);
                
                // Read the string key name out of QSettings
                QString roleStr = s.value("role", QStringLiteral("UNUSED")).toString();
                
                // Map string key -> runtime int enum value
                int enumVal = metaEnum.keyToValue(roleStr.toUtf8().constData());
                if (enumVal == -1) {
                    enumVal = static_cast<int>(channel::enums::UNUSED); // Fallback if missing or deprecated
                }
                roles.append(enumVal);
            }
            s.endArray();

            QVector<QString> fieldVals;
            int valCount = s.beginReadArray("field_values");
            for (int idx = 0; idx < valCount; ++idx) {
                s.setArrayIndex(idx);
                fieldVals.append(s.value("value", QString("0")).toString());
            }
            s.endArray();

            QString entryName = s.value("name", QString("Relay %1").arg(i + 1)).toString();

            // create thread
            generic_thread_settings *ts = new generic_thread_settings();
            ts->priority = static_cast<QThread::Priority>(settings.priority);
            
            mutex->lock();
            kgroundcontrol_settings kgs_settings_copy = kgroundcontrol_settings_;
            mutex->unlock();
            
            auto *th = new JoystickRelayThread(nullptr, ts, settings, &kgs_settings_copy, roles);
            connect(this, &manager::kgroundcontrol_settings_updated, th, &JoystickRelayThread::update_kgroundcontrol_settings, Qt::DirectConnection);

            delete ts; 
            th->updateFieldValues(fieldVals);
            th->start();

            m_relayThreads.append(th);
            m_relaySettings.append(settings);
            m_relayFieldRoles.append(roles);
            m_relayNames.append(entryName);
            m_relayFieldValues.append(fieldVals);

            s.endGroup();
        }
    }

    // ---------------------------------------------------------------------------
    // Command Dispatcher Implementation

    int manager::commandCount() const { return m_commandSettings.size(); }

    JoystickCommandSettings remote_control::manager::commandSettings(int idx) const {
        if (idx < 0 || idx >= m_commandSettings.size()) return JoystickCommandSettings{};
        return m_commandSettings.at(idx);
    }

    void manager::addCommand(const JoystickCommandSettings& s) {
        JoystickCommandSettings settings = s;
        completeTarget(settings, availableTargets());
        if (settings.uid.isEmpty()) settings.uid = QUuid::createUuid().toString(QUuid::WithoutBraces);
        m_commandSettings.append(settings);
        saveCommands();
        applyCommandConnectability(m_commandSettings.size() - 1);
        emit commandCountChanged();
    }

    void manager::removeCommand(int idx) {
        if (idx < 0 || idx >= m_commandSettings.size()) return;
        delete m_modeCatalogs.take(m_commandSettings[idx].uid);
        m_commandSettings.removeAt(idx);
        refreshCommands();
        saveCommands();
        emit commandCountChanged();
    }

    void manager::updateCommandSettings(int idx, const JoystickCommandSettings& s) {
        if (idx < 0 || idx >= m_commandSettings.size()) return;
        m_commandSettings[idx] = s;
        if (!s.sysid || s.compid == mavlink_enums::ALL || s.Port_Name.isEmpty())
            completeTarget(m_commandSettings[idx], availableTargets());
        saveCommands();
        applyCommandConnectability(idx);
        commandModes(idx);
    }

    bool manager::isCommandConnectable(int idx) {
        if (idx < 0 || idx >= m_commandSettings.size()) return false;
        const auto& s = m_commandSettings[idx];
        return m_connectionManager && m_connectionManager->can_command(s.Port_Name, s.sysid, s.compid);
    }

    void manager::applyCommandConnectability(int idx) {
        if (idx < 0 || idx >= m_commandSettings.size()) return;
        emit commandStateChanged(idx, isCommandConnectable(idx));
        commandModes(idx);
        refreshCommands();
    }

    // Helper to explicitly identify flight mode roles without relying on enum numerical order
    static bool isFlightModeRole(int role) {
        switch (static_cast<channel::enums::role>(role)) {
            case channel::enums::MANUAL:
            case channel::enums::STABILIZED:
            case channel::enums::ACRO:
            case channel::enums::ALTITUDE:
            case channel::enums::POSITION:
            case channel::enums::OFFBOARD:
            case channel::enums::HOLD:
            case channel::enums::MISSION:
            case channel::enums::TAKEOFF:
            case channel::enums::LAND:
            case channel::enums::RETURN_HOME:
                return true;
            default:
                return false;
        }
    }

    void manager::onRoleValueUpdated(int role, qreal value)
    {
        if (role != channel::enums::ARM && role != channel::enums::TERMINATE && !isFlightModeRole(role)) return;
        const bool active = value > 0.5;
        QMutexLocker lock(&m_commandMutex);
        if (activeRoles_.value(role) == active) return;
        activeRoles_[role] = active;
        // Initial values and calibration changes seed edge detection only.
        if (QThread::currentThread() != this) return;
        const auto destinations = actions_.value(active ? role : -role);
        lock.unlock();
        thread_local mavlink_status_t status{};
        for (const auto &d : destinations) {
            const auto &c = d.command;
            mavlink_message_t message{};
            mavlink_msg_command_long_pack_status(d.fromSystem, d.fromComponent, &status, &message,
                d.system, d.component, c.id, 0, c.p1, c.p2, c.p3, 0, 0, 0, 0);
            emit commandPacket(d.connection, d.generation, message);
        }
    }

    QList<int> manager::flightModeRoles() {
        return {channel::enums::MANUAL,channel::enums::STABILIZED,channel::enums::ACRO,channel::enums::ALTITUDE,
            channel::enums::POSITION,channel::enums::OFFBOARD,channel::enums::HOLD,channel::enums::MISSION,
            channel::enums::TAKEOFF,channel::enums::LAND,channel::enums::RETURN_HOME};
    }
    QString manager::modeRoleName(int role) {
        if (role == channel::enums::RETURN_HOME) return "Return";
        const auto key = QMetaEnum::fromType<channel::enums::role>().valueToKey(role);
        QString name = QString::fromLatin1(key ? key : "").toLower();
        if (!name.isEmpty()) name[0] = name[0].toUpper();
        return name;
    }
    FlightModeDiscovery *manager::commandModes(int idx) {
        if (idx < 0 || idx >= m_commandSettings.size()) return nullptr;
        const auto cmd = m_commandSettings[idx];
        auto *catalog = m_modeCatalogs.value(cmd.uid);
        if (!catalog) {
            catalog = new FlightModeDiscovery(this); m_modeCatalogs.insert(cmd.uid, catalog);
            connect(catalog, &FlightModeDiscovery::sendCommand, this, [this](QString port,uint8_t sys,uint8_t comp,uint16_t command,float p1,float p2,float p3) {
                return emit modeRequest(port,sys,static_cast<mavlink_enums::mavlink_component_id>(comp),command,p1,p2,p3);
            });
            connect(catalog, &FlightModeDiscovery::changed, this, [this, uid=cmd.uid]() { refreshCommands(); emit commandModesChanged(uid); });
        }
        catalog->setTarget(cmd.Port_Name,m_connectionManager ? m_connectionManager->port_id(cmd.Port_Name) : 0,
            cmd.sysid,static_cast<uint8_t>(cmd.compid),cmd.enabled && isCommandConnectable(idx));
        return catalog;
    }
    void manager::observeVehicle(quint64 connection, const mavlink_message_t &message) {
        if(message.msgid!=MAVLINK_MSG_ID_HEARTBEAT && message.msgid!=MAVLINK_MSG_ID_AVAILABLE_MODES &&
            message.msgid!=MAVLINK_MSG_ID_CURRENT_MODE && message.msgid!=MAVLINK_MSG_ID_AVAILABLE_MODES_MONITOR)return;
        for (int i=0;i<m_commandSettings.size();++i) if (auto *catalog=commandModes(i)) catalog->observe(connection,message);
        if (message.msgid == MAVLINK_MSG_ID_HEARTBEAT || message.msgid == MAVLINK_MSG_ID_AVAILABLE_MODES_MONITOR) refreshCommands();
    }
    // Resolve endpoint, source heartbeat and selectable modes on configuration or
    // discovery changes. The input thread only sees immutable command parameters.
    void manager::refreshCommands()
    {
        QHash<int, QVector<Destination>> actions;
        for (int i = 0; i < m_commandSettings.size(); ++i) {
            const auto &cmd = m_commandSettings.at(i);
            const auto *catalog = m_modeCatalogs.value(cmd.uid);
            if (!m_connectionManager || !cmd.enabled || !catalog || !catalog->canCommand() ||
                !isCommandConnectable(i)) continue;
            Generic_Port *port = nullptr;
            if (!m_connectionManager->get_port(cmd.Port_Name, &port)) continue;
            const auto id = m_connectionManager->port_id(cmd.Port_Name);
            if (commandPorts_.value(id) != port) {
                commandPorts_[id] = port;
                connect(this, &manager::commandPacket, port,
                        [port, id](quint64 connection, quint64 generation, mavlink_message_t packet) {
                    if (connection != id || !port->property("active").toBool() ||
                        generation != port->property("generation").toULongLong()) return;
                    if (port->write_message(&packet) <= 0) return;
                    mavlink_command_long_t sent{};
                    mavlink_msg_command_long_decode(&packet, &sent);
                    emit port->commandSent(id, sent.target_system, sent.target_component,
                                           sent.command, sent.param1, sent.param2, sent.param3);
                }, Qt::QueuedConnection);
            }
            auto add = [&](int edge, FlightModeDiscovery::Command command) {
                actions[edge].append({id, port->property("generation").toULongLong(),
                    uint8_t(kgroundcontrol_settings_.sysid), uint8_t(kgroundcontrol_settings_.compid),
                    uint8_t(cmd.sysid), uint8_t(cmd.compid), command});
            };
            add(channel::enums::ARM, {MAV_CMD_COMPONENT_ARM_DISARM, 1, cmd.armDisarm.forceArm ? 21196.f : 0.f, 0});
            add(-channel::enums::ARM, {MAV_CMD_COMPONENT_ARM_DISARM, 0, cmd.armDisarm.forceDisarm ? 21196.f : 0.f, 0});
            add(channel::enums::TERMINATE, {MAV_CMD_DO_FLIGHTTERMINATION, 1, 0, 0});
            if (!catalog->ready()) continue;
            for (int role : flightModeRoles()) {
                const auto selected = cmd.setMode.modeKeys.value(role);
                for (const auto &mode : catalog->modes()) {
                    if (mode.properties & MAV_MODE_PROPERTY_NOT_USER_SELECTABLE) continue;
                    const bool automatic = selected.isEmpty() &&
                        (FlightModeDiscovery::name(mode).compare(modeRoleName(role), Qt::CaseInsensitive) == 0 ||
                         (role == channel::enums::RETURN_HOME && mode.standard_mode == MAV_STANDARD_MODE_SAFE_RECOVERY));
                    if (automatic || FlightModeDiscovery::key(mode) == selected) {
                        add(role, FlightModeDiscovery::modeCommand(mode));
                        break;
                    }
                }
            }
        }
        QMutexLocker lock(&m_commandMutex);
        actions_.swap(actions);
    }

    void manager::saveCommands() {
        QSettings s;
        s.beginGroup("joystick_manager");
        s.setValue("command/count", m_commandSettings.size());
        for (int i = 0; i < m_commandSettings.size(); ++i) {
            s.beginGroup(QString("command/%1").arg(i));        
            m_commandSettings[i].save(s);         
            s.endGroup();
        }
        s.endGroup();
    }

    void manager::loadCommands() {
        QSettings s;
        s.beginGroup("joystick_manager");
        int cmdCount = s.value("command/count", 0).toInt();
        for (int i = 0; i < cmdCount; ++i) {
            s.beginGroup(QString("command/%1").arg(i));
            
            JoystickCommandSettings cs;
            cs.load(s);
            if (!cs.uid.isEmpty()) m_commandSettings.append(cs);
            s.endGroup();
        }
        s.endGroup();
    }

    void manager::update_kgroundcontrol_settings(kgroundcontrol_settings* kground_control_settings_in_)
    {
        mutex->lock();
        kgroundcontrol_settings_ = *kground_control_settings_in_;
        mutex->unlock();

        refreshCommands();
        emit kgroundcontrol_settings_updated(kground_control_settings_in_);
    }

    // Implementation of SharedRoleValues
    SharedRoleValues::SharedRoleValues() {}
    SharedRoleValues::~SharedRoleValues() {}
    void SharedRoleValues::setValue(int role, qreal value) {
        QMutexLocker locker(&mutex);
        roleValues[role] = value;
    }
    qreal SharedRoleValues::getValue(int role) {
        QMutexLocker locker(&mutex);
        return roleValues.value(role);
    }
    QMap<int, qreal> SharedRoleValues::getAllValues() {
        QMutexLocker locker(&mutex);
        return roleValues;
    }
    void SharedRoleValues::remove(int role) {
        QMutexLocker locker(&mutex);
        roleValues.remove(role);
    }
    void SharedRoleValues::reset() {
        QMutexLocker locker(&mutex);
        roleValues.clear();
    }
} // namespace remote_control

// global pointer to background manager
static remote_control::manager* g_remote_manager = nullptr;

namespace remote_control {
    void set_global_manager(manager* m) { g_remote_manager = m; }
    manager* global_manager() { return g_remote_manager; }

    namespace channel {
        namespace axis {
            namespace joystick {
                settings::settings(void)
                {
                    reset();
                }

                bool settings::is_source_configured(void)
                {
                    return joystick_id >= 0 && axis_id >= 0;
                }
                bool settings::is_target_configured(void)
                {
                    return role != enums::UNUSED;
                }
                bool settings::is_fully_configured(void)
                {
                    return is_source_configured() && is_target_configured();
                }
                void settings::reset(void)
                {
                    joystick_id = -1;
                    axis_id = -1;

                    role = enums::UNUSED;

                    min_val = -1.0;
                    max_val = 1.0;

                    reverse = false;

                    output_min = CalibrationEntry{}.output_min;
                    output_max = CalibrationEntry{}.output_max;
                    output_deadzone = 0.0;
                }
                qreal settings::apply_calibration(qreal value) const
                {
                    if (!(max_val > min_val)) return 0;
                    if (reverse) return -map2map(qMax(qMin(value, max_val),min_val), min_val, max_val, -1.0, 1.0);
                    else return map2map(qMax(qMin(value, max_val),min_val), min_val, max_val, -1.0, 1.0);
                }

                qreal settings::map_output(qreal calibrated) const
                {
                    // Deadzone is a fraction of calibrated travel, independent of output units.
                    const qreal d = std::clamp(output_deadzone, 0.0, 1.0);
                    const qreal magnitude = std::abs(calibrated);
                    const qreal v = magnitude <= d ? 0.0
                        : std::copysign((magnitude - d) / (1.0 - d), calibrated);
                    return map2map(v, -1.0, 1.0, output_min, output_max);
                }

                manager::manager(QObject* parent, int joystick_id, int axis_id)
                    : QObject(parent)
                {
                    settings_.joystick_id = joystick_id;
                    settings_.axis_id = axis_id;

                    lastAxis_ = QJoysticks::getInstance()->getAxis(joystick_id, axis_id);
                }
                void manager::fetch_update(void)
                {
                    QMutexLocker guard(&inputMutex_);
                    if (settings_.is_source_configured())
                    {
                        update_value(settings_.joystick_id, settings_.axis_id, lastAxis_);
                    }
                }
                void manager::update_value(const int joystick_id, const int axis_id, const qreal value)
                {
                    QMutexLocker guard(&inputMutex_);
                    // debug logging to confirm events reach the manager
                    // qDebug() << "[remote_control::axis::manager] update_value" << joystick_id << axis_id << value;

                    if (!(settings_.is_source_configured() && settings_.joystick_id == joystick_id && settings_.axis_id == axis_id)) return;
                    lastAxis_ = value;
                    if (in_calibration)
                    {
                        if (value > settings_.max_val) settings_.max_val = value;
                        if (value < settings_.min_val) settings_.min_val = value;
                    }
                    qreal calibrated = settings_.apply_calibration(value);
                    emit unassigned_value_updated(calibrated);
                    // keep global copy of the latest raw value for anyone who needs it
                    sharedRawValues().setAxisValue(joystick_id, axis_id, calibrated);

                    if (!in_calibration && settings_.is_target_configured())
                    {
                        const qreal mapped = settings_.map_output(calibrated);
                        emit assigned_value_updated(settings_.role, mapped);
                        sharedRoleValues().setValue(static_cast<int>(settings_.role), mapped);
                    }
                }
                void manager::set_calibration_mode(bool enable)
                {
                    QMutexLocker guard(&inputMutex_);
                    if (in_calibration == enable) return;

                    if (enable)
                    {
                        settings_.min_val = 10;
                        settings_.max_val = -10;
                    }
                    in_calibration = enable;
                    if (enable) sharedRoleValues().remove(static_cast<int>(settings_.role));
                    else fetch_update();
                }
                void manager::reset_calibration(void)
                {
                    QMutexLocker guard(&inputMutex_);
                    settings_.min_val = -1;
                    settings_.max_val = 1;
                    fetch_update();
                }
                void manager::reverse(bool reverse_)
                {
                    QMutexLocker guard(&inputMutex_);
                    if (settings_.reverse != reverse_)
                    {
                        settings_.reverse = reverse_;
                        fetch_update();
                    }
                }

                void manager::set_calibration_values(qreal min, qreal max, bool reverse)
                {
                    QMutexLocker guard(&inputMutex_);
                    settings_.min_val = min;
                    settings_.max_val = max;
                    settings_.reverse = reverse;
                    fetch_update();
                }

                void manager::set_output_values(qreal min, qreal max, qreal deadzone)
                {
                    QMutexLocker guard(&inputMutex_);
                    settings_.output_min = min;
                    settings_.output_max = max;
                    settings_.output_deadzone = deadzone;
                    fetch_update();
                }

                qreal manager::output_min(void) const
                {
                    QMutexLocker guard(&inputMutex_);
                    return settings_.output_min;
                }

                qreal manager::output_max(void) const
                {
                    QMutexLocker guard(&inputMutex_);
                    return settings_.output_max;
                }

                qreal manager::output_deadzone(void) const
                {
                    QMutexLocker guard(&inputMutex_);
                    return settings_.output_deadzone;
                }

                // helper that applies calibration then output scaling/deadzone
                void manager::set_role(int role_)
                {
                    QMutexLocker guard(&inputMutex_);
                    if (!QMetaEnum::fromType<channel::enums::role>().valueToKey(role_)) return; // invalid role
                    if (settings_.role != static_cast<channel::enums::role>(role_))
                    {
                        sharedRoleValues().remove(static_cast<int>(settings_.role));
                        settings_.role = static_cast<channel::enums::role>(role_);
                        emit role_updated(role_);
                        fetch_update();
                    }
                }
                void manager::unset_role(int role_)
                {
                    QMutexLocker guard(&inputMutex_);
                    if (!QMetaEnum::fromType<channel::enums::role>().valueToKey(role_)) return; // invalid role
                    if (settings_.role != channel::enums::UNUSED && settings_.role == static_cast<channel::enums::role>(role_))
                    {
                        sharedRoleValues().remove(static_cast<int>(settings_.role));
                        settings_.role = channel::enums::UNUSED;
                        emit role_updated(settings_.role);
                        fetch_update();
                    }
                }

                // accessors
                int manager::role(void) const
                {
                    QMutexLocker guard(&inputMutex_);
                    return static_cast<int>(settings_.role);
                }
                qreal manager::min_val(void) const
                {
                    QMutexLocker guard(&inputMutex_);
                    return settings_.min_val;
                }
                qreal manager::max_val(void) const
                {
                    QMutexLocker guard(&inputMutex_);
                    return settings_.max_val;
                }
                bool manager::reversed(void) const
                {
                    QMutexLocker guard(&inputMutex_);
                    return settings_.reverse;
                }
            } //namespace joystick
        } //namespace axis

        namespace button {
            namespace joystick {
                settings::settings(void)
                {
                    reset();
                }

                bool settings::is_source_configured(void)
                {
                    return joystick_id >= 0 && button_id >= 0;
                }
                bool settings::is_target_configured(void)
                {
                    return role != enums::UNUSED;
                }
                bool settings::is_fully_configured(void)
                {
                    return is_source_configured() && is_target_configured();
                }
                void settings::reset(void)
                {
                    joystick_id = -1;
                    button_id = -1;

                    role = enums::UNUSED;

                    output_min     = 0.0;
                    output_max     = 1.0;
                    mode           = 0;
                    cyclic_step    = 1.0;
                    cyclic_initial = 0.0;
                }

                manager::manager(QObject* parent, int joystick_id, int button_id)
                    : QObject(parent)
                {
                    settings_.joystick_id = joystick_id;
                    settings_.button_id = button_id;

                    prev_pressed_ = QJoysticks::getInstance()->getButton(joystick_id, button_id);
                }
                void manager::fetch_update(void)
                {
                    QMutexLocker guard(&inputMutex_);
                    if (settings_.is_source_configured())
                    {
                        update_value(settings_.joystick_id, settings_.button_id, prev_pressed_);
                    }
                }
                void manager::update_value(const int joystick_id, const int button_id, const bool pressed)
                {
                    QMutexLocker guard(&inputMutex_);
                    if (!(settings_.is_source_configured() &&
                        settings_.joystick_id == joystick_id &&
                        settings_.button_id == button_id))
                        return;

                    // qDebug() << "[button::manager] update_value" << joystick_id << button_id << pressed;

                    // Rising-edge detection
                    const bool rising = pressed && !prev_pressed_;
                    prev_pressed_ = pressed;

                    qreal value;
                    if (settings_.mode == 1) {
                        // Toggle: flip state on rising edge
                        if (rising) toggle_state_ = !toggle_state_;
                        value = toggle_state_ ? settings_.output_max : settings_.output_min;
                    } else if (settings_.mode == 2) {
                        // Cyclic: advance by step on rising edge, wrap at bounds
                        if (rising) {
                            cyclic_state_ += settings_.cyclic_step;
                            if (settings_.cyclic_step > 0 && cyclic_state_ > settings_.output_max + 1e-9)
                                cyclic_state_ = settings_.output_min;
                            else if (settings_.cyclic_step < 0 && cyclic_state_ < settings_.output_min - 1e-9)
                                cyclic_state_ = settings_.output_max;
                        }
                        value = cyclic_state_;
                    } else {
                        // Default: pressed = max, released = min
                        value = pressed ? settings_.output_max : settings_.output_min;
                    }

                    const qreal raw = pressed ? 1.0 : -1.0;
                    emit unassigned_value_updated(raw);
                    if (settings_.is_target_configured()) {
                        emit assigned_value_updated(settings_.role, value);
                        sharedRoleValues().setValue(static_cast<int>(settings_.role), value);
                    }
                }
                void manager::set_role(int role_)
                {
                    QMutexLocker guard(&inputMutex_);
                    if (!QMetaEnum::fromType<channel::enums::role>().valueToKey(role_)) return; // invalid role
                    if (settings_.role != static_cast<channel::enums::role>(role_))
                    {
                        sharedRoleValues().remove(static_cast<int>(settings_.role));
                        settings_.role = static_cast<channel::enums::role>(role_);
                        emit role_updated(role_);
                        fetch_update();
                    }
                }
                void manager::unset_role(int role_)
                {
                    QMutexLocker guard(&inputMutex_);
                    if (!QMetaEnum::fromType<channel::enums::role>().valueToKey(role_)) return; // invalid role
                    if (settings_.role != channel::enums::UNUSED && settings_.role == static_cast<channel::enums::role>(role_))
                    {
                        sharedRoleValues().remove(static_cast<int>(settings_.role));
                        settings_.role = channel::enums::UNUSED;
                        emit role_updated(settings_.role);
                        fetch_update();
                    }
                }

                int manager::role(void) const
                {
                    QMutexLocker guard(&inputMutex_);
                    return static_cast<int>(settings_.role);
                }

                void manager::set_output_values(double min, double max)
                {
                    QMutexLocker guard(&inputMutex_);
                    settings_.output_min = min;
                    settings_.output_max = max;
                    toggle_state_ = false;
                    cyclic_state_ = settings_.cyclic_initial;
                }

                void manager::set_mode(int mode)
                {
                    QMutexLocker guard(&inputMutex_);
                    settings_.mode = mode;
                    toggle_state_  = false;
                    cyclic_state_  = settings_.cyclic_initial;
                    prev_pressed_  = false;
                }

                void manager::set_cyclic_params(double step, double initial)
                {
                    QMutexLocker guard(&inputMutex_);
                    settings_.cyclic_step    = step;
                    settings_.cyclic_initial = initial;
                    cyclic_state_            = initial;
                }

                void manager::reset_output_settings(void)
                {
                    QMutexLocker guard(&inputMutex_);
                    settings_.output_min     = 0.0;
                    settings_.output_max     = 1.0;
                    settings_.mode           = 0;
                    settings_.cyclic_step    = 1.0;
                    settings_.cyclic_initial = 0.0;
                    toggle_state_ = false;
                    cyclic_state_ = 0.0;
                    prev_pressed_ = false;
                }
            } // namespace joystick
        } // namespace button

        namespace pov {
            namespace joystick {
                settings::settings(void)
                {
                    reset();
                }

                bool settings::is_source_configured(void)
                {
                    return joystick_id >= 0 && pov_id >= 0;
                }
                bool settings::is_target_configured(void)
                {
                    return role != enums::UNUSED;
                }
                bool settings::is_fully_configured(void)
                {
                    return is_source_configured() && is_target_configured();
                }
                void settings::reset(void)
                {
                    joystick_id = -1;
                    pov_id = -1;
                    role = enums::UNUSED;
                }

                manager::manager(QObject* parent, int joystick_id_, int pov_id_)
                    : QObject(parent)
                {
                    settings_.joystick_id = joystick_id_;
                    settings_.pov_id = pov_id_;


                }

                void manager::fetch_update(void)
                {
                    QMutexLocker guard(&inputMutex_);
                    if (settings_.is_source_configured())
                        update_value(settings_.joystick_id, settings_.pov_id,
                                    sharedRawValues().getPovValue(settings_.joystick_id, settings_.pov_id));
                }

                void manager::update_value(const int joystick_id, const int pov_id, const qreal angle)
                {
                    QMutexLocker guard(&inputMutex_);
                    if (!(settings_.is_source_configured() &&
                        settings_.joystick_id == joystick_id &&
                        settings_.pov_id == pov_id))
                        return;

                    sharedRawValues().setPovValue(joystick_id, pov_id, angle);
                    emit unassigned_value_updated(angle);
                    if (settings_.is_target_configured()) {
                        emit assigned_value_updated(static_cast<int>(settings_.role), angle);
                        sharedRoleValues().setValue(static_cast<int>(settings_.role), angle);
                    }
                }

                void manager::set_role(int role_)
                {
                    QMutexLocker guard(&inputMutex_);
                    if (!QMetaEnum::fromType<channel::enums::role>().valueToKey(role_)) return; // invalid role
                    if (settings_.role != static_cast<channel::enums::role>(role_))
                    {
                        sharedRoleValues().remove(static_cast<int>(settings_.role));
                        settings_.role = static_cast<channel::enums::role>(role_);
                        emit role_updated(role_);
                        fetch_update();
                    }
                }

                void manager::unset_role(int role_)
                {
                    QMutexLocker guard(&inputMutex_);
                    if (!QMetaEnum::fromType<channel::enums::role>().valueToKey(role_)) return; // invalid role
                    if (settings_.role != channel::enums::UNUSED &&
                        settings_.role == static_cast<channel::enums::role>(role_))
                    {
                        sharedRoleValues().remove(static_cast<int>(settings_.role));
                        settings_.role = channel::enums::UNUSED;
                        emit role_updated(static_cast<int>(settings_.role));
                        fetch_update();
                    }
                }

                int manager::role(void) const
                {
                    QMutexLocker guard(&inputMutex_);
                    return static_cast<int>(settings_.role);
                }
            } // namespace joystick
        } // namespace pov
    } // namespace channel

    manager::manager(QObject* parent, generic_thread_settings *new_settings, kgroundcontrol_settings *kground_control_settings_in)
        : generic_thread(parent, new_settings)
    {
        connect(this, &manager::roleValueUpdated, this, &manager::onRoleValueUpdated, Qt::DirectConnection);
        // register globally so UI can attach
        set_global_manager(this);

        update_kgroundcontrol_settings(kground_control_settings_in);

        auto *js = QJoysticks::getInstance();
        sdl_ = js->sdlJoysticks();
        connect(js, &QJoysticks::countChanged, this, &manager::refreshDevices);
        refreshDevices();
        loadRelays();
        loadCommands();
        QTimer::singleShot(0, this, &manager::relaysReady);
        start(QThread::HighPriority);
    }

    void manager::applyDeviceCalibration(const QString &hardwareId)
    {
        auto *joysticks = QJoysticks::getInstance();
        for (const auto *device : joysticks->inputDevices()) {
            if (device->hardwareId != hardwareId) continue;
            for (auto *axis : m_axisManagers) {
                if (axis->joystick_id() != device->id || axis->axis_id() >= device->axisCalibration.size()) continue;
                const auto &calibration = device->axisCalibration[axis->axis_id()];
                axis->set_calibration_values(calibration.raw_min, calibration.raw_max, calibration.invert);
                axis->set_output_values(calibration.output_min, calibration.output_max, calibration.output_deadzone);
                if (calibration.mapped_role > 0) axis->set_role(calibration.mapped_role);
                else axis->unset_role(axis->role());
            }
            for (auto *button : m_buttonManagers) {
                if (button->joystick_id() != device->id || button->button_id() >= device->buttonCalibration.size()) continue;
                const auto &calibration = device->buttonCalibration[button->button_id()];
                if (button->output_min() != calibration.output_min || button->output_max() != calibration.output_max)
                    button->set_output_values(calibration.output_min, calibration.output_max);
                if (button->mode() != calibration.mode) button->set_mode(calibration.mode);
                if (button->cyclic_step() != calibration.cyclic_step || button->cyclic_initial() != calibration.cyclic_initial)
                    button->set_cyclic_params(calibration.cyclic_step, calibration.cyclic_initial);
                const int role = device->buttonRole.value(button->button_id(), -1);
                if (role > 0) button->set_role(role);
                else button->unset_role(button->role());
            }
            for (auto *pov : m_povManagers) {
                if (pov->joystick_id() != device->id) continue;
                pov->set_role(qMax(0, device->povRole.value(pov->pov_id(), 0)));
            }
        }
    }

    void manager::refreshDevices()
    {
        auto *js = QJoysticks::getInstance();
        QMutexLocker lock(&devicesMutex_);
        auto retire = [](auto &channels, int id) {
            for (int i = channels.size() - 1; i >= 0; --i) {
                if (channels[i]->joystick_id() != id) continue;
                auto *channel = channels.takeAt(i);
                channel->disconnect();
                channel->deleteLater();
            }
        };
        const auto inputs = js->inputDevices();
        for (auto it = devices_.begin(); it != devices_.end();) {
            const auto *dev = inputs.value(it->id);
            if (dev && dev->instanceID == it.key() && !dev->blacklisted) { ++it; continue; }
            retire(m_axisManagers, it->id);
            retire(m_buttonManagers, it->id);
            retire(m_povManagers, it->id);
            it = devices_.erase(it);
        }
        sharedRoleValues().reset();
        for (auto *dev : inputs) {
            if (dev->blacklisted) continue;
            if (!devices_.contains(dev->instanceID)) {
                js->loadCalibration(dev->hardwareId);
                auto &channels = devices_[dev->instanceID];
                channels.id = dev->id;
                auto *handle = SDL_GetJoystickFromID(dev->instanceID);
                if (!handle) continue;
                for (int i = 0; i < dev->axes.size(); ++i) {
                    dev->axes[i] = SDL_GetJoystickAxis(handle, i) / 32767.0;
                    channels.axes.append(ensureAxisManager(dev->id, i));
                }
                for (int i = 0; i < dev->buttons.size(); ++i) {
                    dev->buttons[i] = SDL_GetJoystickButton(handle, i);
                    channels.buttons.append(ensureButtonManager(dev->id, i));
                }
                for (int i = 0; i < dev->povs.size(); ++i) {
                    sharedRawValues().setPovValue(dev->id, i, SDL_Joysticks::hatAngle(SDL_GetJoystickHat(handle, i)));
                    channels.hats.append(ensurePovManager(dev->id, i));
                }
            }
        }
        for (auto *m : m_axisManagers) m->fetch_update();
        for (auto *m : m_buttonManagers) m->fetch_update();
        for (auto *m : m_povManagers) m->fetch_update();
        emitRoleAssignmentsChanged();
    }

    static bool SDLCALL wakeJoystick(void *context, SDL_Event *event)
    {
        if (event->type >= SDL_EVENT_JOYSTICK_AXIS_MOTION && event->type <= SDL_EVENT_JOYSTICK_REMOVED) {
            auto *wake = static_cast<QSemaphore *>(context);
            if (!wake->available()) wake->release();
        }
        return true;
    }

    void manager::run()
    {
        QSemaphore wake;
        if (!SDL_AddEventWatch(wakeJoystick, &wake))
            qWarning() << "Cannot watch joystick events:" << SDL_GetError();
        SDL_Event batch[64];
        while (!isInterruptionRequested()) {
            SDL_UpdateJoysticks();
            const int count = SDL_PeepEvents(batch, 64, SDL_GETEVENT, SDL_EVENT_JOYSTICK_AXIS_MOTION, SDL_EVENT_JOYSTICK_REMOVED);
            for (int i = 0; i < count; ++i) {
                const SDL_Event event = batch[i];
                if (event.type != SDL_EVENT_JOYSTICK_AXIS_MOTION)
                    QMetaObject::invokeMethod(sdl_, [sdl = sdl_, event] { sdl->publish(event); }, Qt::QueuedConnection);

                QMutexLocker lock(&devicesMutex_);
                const auto it = devices_.constFind(event.jdevice.which);
                if (it == devices_.cend()) continue;
                switch (event.type) {
                case SDL_EVENT_JOYSTICK_AXIS_MOTION:
                    if (auto *m = it->axes.value(event.jaxis.axis))
                        m->update_value(it->id, event.jaxis.axis, event.jaxis.value / 32767.0);
                    break;
                case SDL_EVENT_JOYSTICK_BUTTON_DOWN:
                case SDL_EVENT_JOYSTICK_BUTTON_UP:
                    if (auto *m = it->buttons.value(event.jbutton.button))
                        m->update_value(it->id, event.jbutton.button, event.type == SDL_EVENT_JOYSTICK_BUTTON_DOWN);
                    break;
                case SDL_EVENT_JOYSTICK_HAT_MOTION:
                    if (auto *m = it->hats.value(event.jhat.hat)) {
                        const int angle = SDL_Joysticks::hatAngle(event.jhat.value);
                        m->update_value(it->id, event.jhat.hat, angle);
                        emit rawPovValueUpdated(it->id, event.jhat.hat, angle);
                    }
                    break;
                case SDL_EVENT_JOYSTICK_REMOVED:
                    sharedRoleValues().reset();
                    break;
                }
            }
            // Drivers without asynchronous notifications need an explicit update.
            if (count < 64) wake.tryAcquire(1, SDL_HasJoystick() ? 1 : 25);
        }
        SDL_RemoveEventWatch(wakeJoystick, &wake);
    }

    manager::~manager()
    {
        // ask thread to exit and wait for it
        requestInterruption();
        wait();

        // clean up relay threads
        for (auto *th : m_relayThreads) {
            if (th) {
                th->requestStop();
                th->wait();
                delete th;
            }
        }
        m_relayThreads.clear();

        // clean up axis/button/pov managers
        for (auto *m : m_axisManagers) delete m;
        for (auto *m : m_buttonManagers) delete m;
        for (auto *m : m_povManagers) delete m;
        m_axisManagers.clear();
        m_buttonManagers.clear();
        m_povManagers.clear();

        // clear global pointer if it pointed to this
        if (global_manager() == this) {
            sharedRoleValues().reset();
            set_global_manager(nullptr);
        }
    }

    // ensure a manager exists for the given axis; returns existing or newly created
    channel::axis::joystick::manager*
    manager::ensureAxisManager(int joystick_id, int axis_id)
    {
        for (auto *m : m_axisManagers) {
            if (m && m->joystick_id() == joystick_id && m->axis_id() == axis_id)
                return m;
        }
        auto *mgr = new channel::axis::joystick::manager(nullptr, joystick_id, axis_id);
        QJoysticks *js = QJoysticks::getInstance();
        if (js && js->joystickExists(joystick_id)) {
            QJoystickDevice *dev = js->getInputDevice(joystick_id);
            if (dev && axis_id < dev->axisCalibration.count()) {
                const CalibrationEntry &c = dev->axisCalibration[axis_id];
                mgr->set_calibration_values(c.raw_min, c.raw_max, c.invert);
                mgr->set_output_values(c.output_min, c.output_max, c.output_deadzone);
                if (c.mapped_role > 0) mgr->set_role(c.mapped_role);
            }
        }
        mgr->fetch_update();
        m_axisManagers.append(mgr);
        subscribeAxisManager(mgr);
        emitRoleAssignmentsChanged();
        return mgr;
    }

    channel::button::joystick::manager*
    manager::ensureButtonManager(int joystick_id, int button_id)
    {
        for (auto *m : m_buttonManagers) {
            if (m && m->joystick_id() == joystick_id && m->button_id() == button_id)
                return m;
        }
        auto *mgr = new channel::button::joystick::manager(nullptr, joystick_id, button_id);
        QJoysticks *js = QJoysticks::getInstance();
        if (js && js->joystickExists(joystick_id)) {
            QJoystickDevice *dev = js->getInputDevice(joystick_id);
            if (dev) {
                if (button_id < dev->buttonRole.count()) {
                    int role = dev->buttonRole.at(button_id);
                    if (role > 0) mgr->set_role(role);
                }
                if (button_id < dev->buttonCalibration.count()) {
                    const auto &bc = dev->buttonCalibration.at(button_id);
                    mgr->set_output_values(bc.output_min, bc.output_max);
                    mgr->set_cyclic_params(bc.cyclic_step, bc.cyclic_initial);
                    mgr->set_mode(bc.mode); // after cyclic_params so cyclic_state_ is seeded correctly
                }
            }
        }
        mgr->fetch_update();
        m_buttonManagers.append(mgr);
        subscribeButtonManager(mgr);
        emitRoleAssignmentsChanged();
        return mgr;
    }

    channel::pov::joystick::manager*
    manager::ensurePovManager(int joystick_id, int pov_id)
    {
        for (auto *m : m_povManagers) {
            if (m && m->joystick_id() == joystick_id && m->pov_id() == pov_id)
                return m;
        }
        auto *mgr = new channel::pov::joystick::manager(nullptr, joystick_id, pov_id);
        QJoysticks *js = QJoysticks::getInstance();
        if (js && js->joystickExists(joystick_id)) {
            QJoystickDevice *dev = js->getInputDevice(joystick_id);
            if (dev && pov_id < dev->povRole.count()) {
                int role = dev->povRole.at(pov_id);
                if (role > 0) mgr->set_role(role);
            }
        }
        mgr->fetch_update();
        m_povManagers.append(mgr);
        subscribePovManager(mgr);
        emitRoleAssignmentsChanged();
        return mgr;
    }

} // namespace remote_control

