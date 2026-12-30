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

#ifndef FLIGHT_MODE_CONTROLS_H
#define FLIGHT_MODE_CONTROLS_H

#include <QWidget>
#include <QMap>
#include <QTimer>
#include <QLabel>
#include <QPushButton>
#include <QCheckBox>
#include <QVBoxLayout>
#include "hardware_io/button_input.h"
#include "mavlink_communication/flight_mode_discovery.h"
#ifndef MAVLINK_USE_MESSAGE_INFO
#define MAVLINK_USE_MESSAGE_INFO
#endif
#include "all/mavlink.h"

// Binds the selected vehicle's advertised modes to buttons and input devices.
// Keep bindings by mode identity because the vehicle can reorder the list.
class FlightModeControls : public QWidget
{
    Q_OBJECT
public:
    explicit FlightModeControls(QWidget *parent = nullptr);
    void setTarget(const QString &port, quint64 connection, uint8_t system, uint8_t component, bool available);
    void observe(quint64 connection, const mavlink_message_t &message);
    void clearBindings();
    void clearBindingFor(const ButtonInput &input);
signals:
    bool sendCommand(QString port, uint8_t system, uint8_t component, uint16_t command, float p1, float p2,
                     float p3);
    void bindingAssigned(const ButtonInput &input);

private:
    struct Action
    {
        mavlink_available_modes_t mode{};
        QWidget *row = nullptr;
        QPushButton *button = nullptr;
        QCheckBox *bind = nullptr;
        ButtonInput input;
    };
    void refreshActions();
    void refreshCurrent();
    void activate(const QString &key);
    void bind(const QString &key, bool checked);
    FlightModeDiscovery *discovery_ = nullptr;
    quint64 connection_ = 0;
    uint8_t system_ = 0, component_ = 0;
    QMap<QString, Action> actions_;
    QLabel *status_ = nullptr;
    QPushButton *refresh_ = nullptr;
    QVBoxLayout *rows_ = nullptr;
};

#endif
