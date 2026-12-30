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
#include "mocap/mocap_service.h"
#include <QWidget>
#include <QTimer>

class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
class QSpinBox;
class QSplitter;
class QTabWidget;
class QTreeWidget;
class QTreeWidgetItem;
class mavlink_manager;

class mocap_manager final : public QWidget
{
    Q_OBJECT
public:
    mocap_manager(MocapService *service, connection_manager *ports, mavlink_manager *mavlink);

protected:
    void closeEvent(QCloseEvent *event) override;
    void showEvent(QShowEvent *event) override;
    void hideEvent(QHideEvent *event) override;

private:
    QWidget *capturePage();
    QWidget *connectionPage();
    QWidget *simulationPage();
    QWidget *bridgePage();
    void refreshAddresses();
    void toggleSocket();
    void loadSimulation(const fake_mocap_settings &s);
    void applySimulation(bool enable);
    void refresh();
    void refreshFrames();
    void refreshMeasurements();
    void refreshRelays();
    void refreshGroups();
    void loadRelay(int id);
    void refreshTargets();
    void applyRelay();
    void updateApply();
    QString relayState(const mocap_relay_settings &r) const;

    MocapService *service_;
    connection_manager *ports_;
    mavlink_manager *mavlink_;
    QTimer timer_;
    MocapSnapshot snapshot_;
    QTabWidget *tabs_, *frameTabs_, *relayTabs_;
    QSplitter *captureSplit_, *bridgeSplit_;
    QLabel *status_, *simStatus_, *frameCount_, *networkHint_, *simHint_, *frameTitle_, *relayHint_, *missingTarget_;
    QLabel *relayStatus_, *relaySource_, *relayTracking_, *relayFrequency_, *relayAge_, *relayPort_,
        *relayPortState_, *relaySystem_, *relayComponent_, *relayMessage_, *relayRate_;
    QWidget *networkForm_;
    QComboBox *family_, *group_, *host_, *local_, *rotation_, *priority_;
    QSpinBox *port_, *refreshRate_, *simId_;
    QDoubleSpinBox *period_, *radius_;
    QPushButton *socket_, *simToggle_, *stopAll_;
    QListWidget *frames_, *groups_, *relays_;
    QLineEdit *frameSearch_, *relaySearch_;
    QTreeWidget *measurements_, *diagnostics_;
    QHash<QString, QTreeWidgetItem *> fields_;
    int inspected_ = -1;
    QComboBox *source_, *system_, *component_, *output_, *message_, *relayPriority_;
    QSpinBox *rate_;
    QPushButton *apply_, *remove_, *revert_;
    int editing_ = 0;
    bool adding_ = false;
    bool targetsDirty_ = true;
};
