/****************************************************************************
 *
 *    Copyright (C) 2024  Yevhenii Kovryzhenko. All rights reserved.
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

#ifndef RELAYDIALOG_H
#define RELAYDIALOG_H

#include <QDialog>

namespace Ui {
class RelayDialog;
}

class RelayDialog : public QDialog
{
    Q_OBJECT

public:
    void rename_port(const QString &oldName, const QString &newName);
    explicit RelayDialog(QWidget *parent, QString src_port_name, QVector<QString> available_port_names);
    ~RelayDialog();
    void set_selected_ports(const QVector<QString> &ports);

public slots:
    void update_ports(QVector<QString> ports);

signals:
    bool selected_items(QString &src_port_name, QVector<QString> &available_port_names);

private slots:

    void on_accept_reject_bar_accepted();

    void on_accept_reject_bar_rejected();

private:
    Ui::RelayDialog *ui;
    QString port_name;
};

#endif // RELAYDIALOG_H
