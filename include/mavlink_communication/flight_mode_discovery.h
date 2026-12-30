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

#ifndef FLIGHT_MODE_DISCOVERY_H
#define FLIGHT_MODE_DISCOVERY_H
#include <QObject>
#include <QMap>
#include <QTimer>
#ifndef MAVLINK_USE_MESSAGE_INFO
#define MAVLINK_USE_MESSAGE_INFO
#endif
#include "all/mavlink.h"
// Tracks one autopilot's advertised modes. Discovery is restarted when its link,
// system, component or advertised mode sequence changes.
class FlightModeDiscovery : public QObject
{
    Q_OBJECT
public:
    explicit FlightModeDiscovery(QObject *parent = nullptr);
    void setTarget(const QString &port, quint64 connection, uint8_t system, uint8_t component, bool available);
    void observe(quint64 connection, const mavlink_message_t &message);
    void discover();
    struct Command
    {
        uint16_t id;
        float p1, p2, p3;
    };
    static Command modeCommand(const mavlink_available_modes_t &mode);
    bool canCommand() const { return available_ && vehicle_; }
    bool select(const mavlink_available_modes_t &mode);
    static QString key(const mavlink_available_modes_t &mode);
    static QString name(const mavlink_available_modes_t &mode);
    static QString standardName(uint8_t mode);
    const QMap<int, mavlink_available_modes_t> &modes() const { return modes_; }
    QString status() const { return status_; }
    bool ready() const { return available_ && px4_; }
    bool hasCurrent() const { return haveCurrent_; }
    uint32_t currentCustom() const { return currentCustom_; }
    uint8_t currentStandard() const { return currentStandard_; }
    int expected() const { return expected_; }
signals:
    bool sendCommand(QString port, uint8_t system, uint8_t component, uint16_t command, float p1, float p2,
                     float p3);
    void changed();
    void currentChanged();

private:
    void reset();
    void retryDiscovery();
    bool request(uint32_t message, int index = 0);
    void setDiscoveryStatus(const QString &text);
    QString port_, status_ = "Waiting for PX4 telemetry";
    quint64 connection_ = 0;
    uint8_t system_ = 0, component_ = 0;
    bool vehicle_ = false;
    bool available_ = false, px4_ = false, haveCurrent_ = false;
    uint32_t currentCustom_ = 0;
    uint8_t currentStandard_ = 0, sequence_ = 0;
    int expected_ = 0, retries_ = 0;
    QMap<int, mavlink_available_modes_t> modes_;
    QTimer discoveryTimer_;
};
#endif
