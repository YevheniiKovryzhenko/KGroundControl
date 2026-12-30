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

#pragma once

#include "mavlink_communication/parameter_store.h"
#include <QWidget>

class connection_manager;
class mavlink_manager;
class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
class QProgressBar;
class QFormLayout;
class QCheckBox;
class QTabWidget;

// The view owns only the selected system's snapshot and uncommitted input.
class ParameterWindow : public QWidget
{
    Q_OBJECT
public:
    ParameterWindow(connection_manager *ports, mavlink_manager *manager, QWidget *parent = nullptr);

signals:
    void query(quint8 system);
    void fetch(quint8 system, ParameterRoute route);
    void read(quint8 system, ParameterRoute route, QString name);
    void edit(quint8 system, ParameterRoute route, QString name, QString previous, QString text,
              bool overrideRange = false);
    void clearAll();

private:
    void refreshPorts();
    void refreshSystems();
    void selectPort(quint64 id);
    void selectSystem();
    void showSnapshot(quint8 system, const ParameterSnapshot &data);
    void populateGroups();
    void populateNames();
    void showDetails();
    void submit(bool write);
    void updateActions();
    QString draftValue() const;
    bool hasDraft() const;
    void setDraft(const QString &text);
    quint8 systemId() const;
    ParameterRoute route() const;

    class Validator;
    Validator *validator_;
    connection_manager *ports_;
    mavlink_manager *manager_;
    ParameterSnapshot data_;
    QList<int> cached_;
    QComboBox *port_, *system_, *choices_;
    QProgressBar *progress_;
    QPushButton *fetch_, *read_, *write_, *reset_, *revert_;
    QCheckBox *override_, *modified_;
    QTabWidget *tabs_;
    QFormLayout *limits_, *details_;
    QListWidget *groups_, *names_;
    QLineEdit *search_, *editor_;
    QLabel *status_, *summary_, *description_, *hint_, *valueLabel_, *units_, *defaultValue_ = nullptr;
    QString currentName_, original_;
    quint8 selectedSystem_ = 0;
    quint64 selectedPort_ = 0;
    bool restoreRoute_ = true;
};
