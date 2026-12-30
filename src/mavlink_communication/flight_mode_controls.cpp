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

#include "mavlink_communication/flight_mode_controls.h"
#include "mavlink_communication/keybinddialog.h"
#include "general/widget_helpers.h"

#include <QHBoxLayout>
#include <QPointer>
#include <algorithm>

FlightModeControls::FlightModeControls(QWidget *parent) : QWidget(parent)
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(3, 6, 3, 0);
    refresh_ = new QPushButton("Refresh modes", this);
    refresh_->setObjectName("flightModeRefresh");
    refresh_->setToolTip(
        "Request the flight modes advertised by the selected PX4 vehicle (Standard Modes Protocol, PX4 1.15+).");
    layout->addWidget(refresh_);
    status_ = new QLabel("Waiting for PX4 telemetry", this);
    status_->setObjectName("flightModeDiscoveryStatus");
    status_->setWordWrap(true);
    layout->addWidget(status_);
    rows_ = new QVBoxLayout;
    rows_->setSpacing(3);
    layout->addLayout(rows_);
    layout->addStretch();
    discovery_ = new FlightModeDiscovery(this);
    connect(discovery_, &FlightModeDiscovery::sendCommand, this, &FlightModeControls::sendCommand);
    connect(refresh_, &QPushButton::clicked, discovery_, &FlightModeDiscovery::discover);
    connect(discovery_, &FlightModeDiscovery::currentChanged, this, &FlightModeControls::refreshCurrent);
    connect(discovery_, &FlightModeDiscovery::changed, this, [this]() {
        status_->setText(discovery_->status());
        status_->setVisible(!discovery_->status().isEmpty());
        refresh_->setEnabled(discovery_->ready());
        refreshActions();
        refreshCurrent();
    });
    auto *inputs = ButtonInputs::instance();
    connect(inputs, &ButtonInputs::pressed, this, [this, inputs](const ButtonInput &input) {
        if (!isVisible() || !isEnabled() || inputs->capturing())
            return;
        for (auto it = actions_.cbegin(); it != actions_.cend(); ++it)
            if (it->input.valid() && it->input == input) {
                activate(it.key());
                break;
            }
    });
    connect(inputs, &ButtonInputs::deviceRemoved, this, [this](quint32 id) {
        for (auto &action : actions_)
            if ((action.input.kind == ButtonInput::Joystick || action.input.kind == ButtonInput::Hat) &&
                action.input.device == id) {
                action.input = {};
                action.bind->setChecked(false);
                action.bind->setToolTip(QString());
            }
    });
    refresh_->setEnabled(false);
}

void FlightModeControls::clearBindings()
{
    for (auto *dialog : findChildren<KeyBindDialog *>())
        dialog->reject();
    for (auto &action : actions_) {
        action.input = {};
        action.bind->setChecked(false);
        action.bind->setToolTip(QString());
    }
}

void FlightModeControls::clearBindingFor(const ButtonInput &input)
{
    for (auto &action : actions_)
        if (action.input.valid() && action.input == input) {
            action.input = {};
            action.bind->setChecked(false);
            action.bind->setToolTip(QString());
        }
}

void FlightModeControls::setTarget(const QString &port, quint64 connection, uint8_t system, uint8_t component,
                                   bool available)
{
    if (connection != connection_ || system != system_ || component != component_) {
        clearBindings();
        for (const auto &action : actions_)
            delete action.row;
        actions_.clear();
    }
    connection_ = connection;
    system_ = system;
    component_ = component;
    discovery_->setTarget(port, connection, system, component, available);
}
void FlightModeControls::observe(quint64 connection, const mavlink_message_t &message)
{
    discovery_->observe(connection, message);
}

void FlightModeControls::refreshActions()
{
    QSet<QString> selectable;
    for (const auto &mode : discovery_->modes()) {
        if ((mode.properties & MAV_MODE_PROPERTY_NOT_USER_SELECTABLE) ||
            (!mode.standard_mode && !mode.custom_mode))
            continue;
        const QString id = FlightModeDiscovery::key(mode);
        selectable.insert(id);
        if (!actions_.contains(id)) {
            Action action;
            action.row = new QWidget(this);
            auto *layout = new QHBoxLayout(action.row);
            layout->setContentsMargins(0, 0, 0, 0);
            layout->setSpacing(3);
            action.button = new QPushButton(FlightModeDiscovery::name(mode), action.row);
            action.button->setObjectName("flightModeButton");
            widget_helpers::setCommandButtonActive(action.button, false);
            action.bind = new QCheckBox("Bind", action.row);
            action.bind->setObjectName("flightModeBind");
            layout->addWidget(action.button, 1);
            layout->addWidget(action.bind);
            action.button->setToolTip(
                "Request this flight mode. The vehicle decides whether its entry conditions are met.");
            connect(action.button, &QPushButton::clicked, this, [this, id]() { activate(id); });
            connect(action.bind, &QCheckBox::clicked, this, [this, id](bool checked) { bind(id, checked); });
            actions_.insert(id, action);
        }
        actions_[id].mode = mode;
    }
    for (auto it = actions_.begin(); it != actions_.end();) {
        if (!selectable.contains(it.key()) && discovery_->expected() > 0 &&
            discovery_->modes().size() == discovery_->expected()) {
            delete it->row;
            it = actions_.erase(it);
        } else {
            it->button->setEnabled(discovery_->ready() && selectable.contains(it.key()));
            ++it;
        }
    }
    // Preserve the vehicle's enumeration order while retaining stable mode bindings.
    for (const auto &mode : discovery_->modes())
        if (actions_.contains(FlightModeDiscovery::key(mode)))
            rows_->addWidget(actions_[FlightModeDiscovery::key(mode)].row);
}

void FlightModeControls::refreshCurrent()
{
    for (auto &action : actions_) {
        const bool active =
            discovery_->hasCurrent() &&
            ((discovery_->currentCustom() && action.mode.custom_mode == discovery_->currentCustom()) ||
             (!discovery_->currentCustom() && discovery_->currentStandard() &&
              action.mode.standard_mode == discovery_->currentStandard()));
        widget_helpers::setCommandButtonActive(action.button, active);
    }
}

void FlightModeControls::activate(const QString &id)
{
    if (isEnabled() && actions_.contains(id) && actions_[id].button->isEnabled())
        discovery_->select(actions_[id].mode);
}

void FlightModeControls::bind(const QString &id, bool checked)
{
    if (!actions_.contains(id))
        return;
    actions_[id].input = {};
    actions_[id].bind->setChecked(false);
    actions_[id].bind->setToolTip(QString());
    if (!checked)
        return;
    auto *dialog = new KeyBindDialog(this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    const QPointer<QCheckBox> box(actions_[id].bind);
    connect(dialog, &KeyBindDialog::inputSelected, this, [this, id, box](const ButtonInput &input) {
        if (!box || !actions_.contains(id))
            return;
        clearBindingFor(input);
        emit bindingAssigned(input);
        actions_[id].input = input;
        box->setChecked(true);
        box->setToolTip(input.label);
    });
    dialog->show();
}
