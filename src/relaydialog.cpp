/****************************************************************************
 *
 *    Copyright (C) 2025  Yevhenii Kovryzhenko. All rights reserved.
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

#include "relaydialog.h"
#include "ui_relaydialog.h"

RelayDialog::RelayDialog(QWidget *parent, QString src_port_name, QVector<QString> available_port_names)
    : QDialog(parent)
    , ui(new Ui::RelayDialog)
{
    ui->setupUi(this);
    port_name = src_port_name;
    ui->txt->setText("Select relay targets for " + port_name);
    foreach (QString name_, available_port_names) ui->listWidget->addItem(name_);
}

RelayDialog::~RelayDialog()
{
    delete ui;
}


void RelayDialog::on_accept_reject_bar_accepted()
{
    QVector<QString> selected_ports;
    foreach(auto item, ui->listWidget->selectedItems()) selected_ports.push_back(item->text());
    emit selected_items(port_name, selected_ports);
}


void RelayDialog::on_accept_reject_bar_rejected()
{

}


void RelayDialog::set_selected_ports(const QVector<QString> &ports)
{
    for (int i = 0; i < ui->listWidget->count(); ++i) {
        auto *item = ui->listWidget->item(i);
        item->setSelected(ports.contains(item->text()));
    }
}

void RelayDialog::update_ports(QVector<QString> ports)
{
    if (!ports.contains(port_name)) { reject(); return; }
    QVector<QString> selected;
    for (auto *item : ui->listWidget->selectedItems()) selected.append(item->text());
    ui->listWidget->clear();
    for (const auto &port : ports)
        if (!port.isEmpty() && port != port_name) ui->listWidget->addItem(port);
    set_selected_ports(selected);
}

void RelayDialog::rename_port(const QString &oldName, const QString &newName)
{
    if (port_name == oldName) {
        port_name = newName;
        ui->txt->setText("Select relay targets for " + port_name);
    }
    for (int i = 0; i < ui->listWidget->count(); ++i)
        if (ui->listWidget->item(i)->text() == oldName) ui->listWidget->item(i)->setText(newName);
}
