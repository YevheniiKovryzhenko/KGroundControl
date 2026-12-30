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

#include "mavlink_communication/flight_mode_discovery.h"
#include <algorithm>
#include <QSignalBlocker>

FlightModeDiscovery::FlightModeDiscovery(QObject *parent) : QObject(parent)
{
    discoveryTimer_.setSingleShot(true);
    discoveryTimer_.setInterval(1500);
    connect(&discoveryTimer_, &QTimer::timeout, this, &FlightModeDiscovery::retryDiscovery);
}

void FlightModeDiscovery::setDiscoveryStatus(const QString &text)
{
    status_ = text;
    emit changed();
}

QString FlightModeDiscovery::standardName(uint8_t mode)
{
    // Standard protocol identifiers, independent of PX4's custom mode list.
    switch (mode) {
    case MAV_STANDARD_MODE_POSITION_HOLD:
        return "Position";
    case MAV_STANDARD_MODE_ORBIT:
        return "Orbit";
    case MAV_STANDARD_MODE_CRUISE:
        return "Cruise";
    case MAV_STANDARD_MODE_ALTITUDE_HOLD:
        return "Altitude";
    case MAV_STANDARD_MODE_SAFE_RECOVERY:
        return "Safe recovery";
    case MAV_STANDARD_MODE_MISSION:
        return "Mission";
    case MAV_STANDARD_MODE_LAND:
        return "Land";
    case MAV_STANDARD_MODE_TAKEOFF:
        return "Takeoff";
    default:
        return QString();
    }
}

QString FlightModeDiscovery::name(const mavlink_available_modes_t &mode)
{
    const auto end = std::find(std::begin(mode.mode_name), std::end(mode.mode_name), '\0');
    const QString advertised = QString::fromUtf8(mode.mode_name, end - std::begin(mode.mode_name)).trimmed();
    if (!advertised.isEmpty())
        return advertised;
    const QString standard = standardName(mode.standard_mode);
    return standard.isEmpty() ? QString("Custom mode %1").arg(mode.custom_mode) : standard;
}

QString FlightModeDiscovery::key(const mavlink_available_modes_t &mode)
{
    // Mode indices are temporary enumeration positions, never binding identities.
    return QString::number(mode.standard_mode) + "/" + QString::number(mode.custom_mode) + "/" + name(mode);
}

void FlightModeDiscovery::reset()
{
    discoveryTimer_.stop();
    modes_.clear();
    vehicle_ = false;
    px4_ = false;
    haveCurrent_ = false;
    sequence_ = 0;
    expected_ = 0;
    retries_ = 0;
    setDiscoveryStatus("Waiting for PX4 telemetry");
}

void FlightModeDiscovery::setTarget(const QString &port, quint64 connection, uint8_t system, uint8_t component,
                                    bool available)
{
    if (port == port_ && connection == connection_ && system == system_ && component == component_ &&
        available == available_)
        return;
    const bool targetChanged = connection != connection_ || system != system_ || component != component_;
    const bool reconnected = available && !available_;
    if (targetChanged) {
        const QSignalBlocker blocker(this);
        reset();
    }
    port_ = port;
    connection_ = connection;
    system_ = system;
    component_ = component;
    available_ = available;

    if (!available_) {
        vehicle_ = false;
        discoveryTimer_.stop();
        px4_ = false;
        modes_.clear();

    } else if (reconnected && px4_)
        discover();
    emit changed();
}

bool FlightModeDiscovery::request(uint32_t message, int index)
{
    return available_ && px4_ &&
           (emit sendCommand(port_, system_, component_, MAV_CMD_REQUEST_MESSAGE, static_cast<float>(message),
                             static_cast<float>(index), 0));
}

void FlightModeDiscovery::discover()
{
    if (!available_ || !px4_)
        return;
    modes_.clear();
    expected_ = 0;
    retries_ = 0;

    setDiscoveryStatus("Discovering flight modes…");
    request(MAVLINK_MSG_ID_AVAILABLE_MODES);
    request(MAVLINK_MSG_ID_CURRENT_MODE);
    discoveryTimer_.start();
}

void FlightModeDiscovery::retryDiscovery()
{
    if (!available_ || !px4_)
        return;
    if (++retries_ > 3) {
        setDiscoveryStatus(
            modes_.isEmpty()
                ? "Vehicle did not provide a mode list. Refresh to retry."
                : QString("Received %1 of %2 modes. Refresh to retry.").arg(modes_.size()).arg(expected_));
        return;
    }
    if (expected_ == 0)
        request(MAVLINK_MSG_ID_AVAILABLE_MODES);
    else {
        int requested = 0;
        for (int index = 1; index <= expected_ && requested < 16; ++index)
            if (!modes_.contains(index)) {
                request(MAVLINK_MSG_ID_AVAILABLE_MODES, index);
                ++requested;
            }
    }
    discoveryTimer_.start();
}

void FlightModeDiscovery::observe(quint64 connection, const mavlink_message_t &message)
{
    if (!available_ || connection != connection_ || message.sysid != system_ || message.compid != component_)
        return;
    switch (message.msgid) {
    case MAVLINK_MSG_ID_HEARTBEAT: {
        mavlink_heartbeat_t heartbeat{};
        mavlink_msg_heartbeat_decode(&message, &heartbeat);
        vehicle_ = heartbeat.autopilot != MAV_AUTOPILOT_INVALID && heartbeat.type != MAV_TYPE_GCS;
        const bool first = !px4_ && heartbeat.autopilot == MAV_AUTOPILOT_PX4;
        px4_ = heartbeat.autopilot == MAV_AUTOPILOT_PX4;

        if (!px4_) {
            discoveryTimer_.stop();

            setDiscoveryStatus("Flight mode controls require a PX4 autopilot.");
            break;
        }
        currentCustom_ = heartbeat.custom_mode;
        currentStandard_ = 0;
        haveCurrent_ = true;
        if (first)
            discover();
        emit currentChanged();
        break;
    }
    case MAVLINK_MSG_ID_AVAILABLE_MODES: {
        if (!px4_)
            break;
        mavlink_available_modes_t mode{};
        mavlink_msg_available_modes_decode(&message, &mode);
        if (mode.mode_index < 1 || mode.mode_index > mode.number_modes)
            break;
#if MAVLINK_MSG_ID_AVAILABLE_MODES_LEN > 46
        if (mode.seq && sequence_ && mode.seq != sequence_)
            discover();
        if (mode.seq)
            sequence_ = mode.seq;
#endif
        if (expected_ && expected_ != mode.number_modes) {
            modes_.clear();
        }
        expected_ = mode.number_modes;
        modes_[mode.mode_index] = mode;
        emit changed();
        if (modes_.size() == expected_) {
            discoveryTimer_.stop();
            setDiscoveryStatus(QString());
        } else {
            setDiscoveryStatus(QString("Receiving modes (%1/%2)…").arg(modes_.size()).arg(expected_));
            discoveryTimer_.start();
        }
        break;
    }
    case MAVLINK_MSG_ID_AVAILABLE_MODES_MONITOR: {
        if (!px4_)
            break;
        mavlink_available_modes_monitor_t monitor{};
        mavlink_msg_available_modes_monitor_decode(&message, &monitor);
        if (monitor.seq && monitor.seq != sequence_) {
            sequence_ = monitor.seq;
            discover();
        }
        break;
    }
    case MAVLINK_MSG_ID_CURRENT_MODE: {
        if (!px4_)
            break;
        mavlink_current_mode_t current{};
        mavlink_msg_current_mode_decode(&message, &current);
        currentCustom_ = current.custom_mode;
        currentStandard_ = current.standard_mode;
        haveCurrent_ = true;
        emit currentChanged();
        break;
    }
    default:
        break;
    }
}

bool FlightModeDiscovery::select(const mavlink_available_modes_t &mode)
{
    if (!available_ || !px4_ || !modes_.contains(mode.mode_index) ||
        key(modes_.value(mode.mode_index)) != key(mode) ||
        (mode.properties & MAV_MODE_PROPERTY_NOT_USER_SELECTABLE))
        return false;
    const auto cmd = modeCommand(mode);
    return emit sendCommand(port_, system_, component_, cmd.id, cmd.p1, cmd.p2, cmd.p3);
}

FlightModeDiscovery::Command FlightModeDiscovery::modeCommand(const mavlink_available_modes_t &mode)
{
    const uint16_t command = mode.standard_mode ? MAV_CMD_DO_SET_STANDARD_MODE : MAV_CMD_DO_SET_MODE;
    const float p1 = mode.standard_mode ? mode.standard_mode : MAV_MODE_FLAG_CUSTOM_MODE_ENABLED;
    // PX4 DO_SET_MODE takes separate main/submode values, not packed heartbeat bits.
    const float p2 = mode.standard_mode ? 0 : ((mode.custom_mode >> 16) & 0xff);
    const float p3 = mode.standard_mode ? 0 : ((mode.custom_mode >> 24) & 0xff);
    return {command, p1, p2, p3};
}
