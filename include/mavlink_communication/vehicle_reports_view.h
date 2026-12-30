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

#ifndef VEHICLE_REPORTS_VIEW_H
#define VEHICLE_REPORTS_VIEW_H

#include <QWidget>
#include <QTreeWidget>
#include <functional>
#include <QPointer>
#include <QTimer>
#include "mavlink_communication/vehicle_reports.h"

class CollapsibleGroup;
// Filters the shared history for one system and component. Refreshes are
// coalesced so bursts of vehicle events do not repeatedly rebuild the tree.
class VehicleReportsView : public QWidget
{
    Q_OBJECT
public:
    explicit VehicleReportsView(QWidget *parent = nullptr);
    void setStore(VehicleReportStore *store);
    void setTarget(int system, int component);
    void setLinkNameResolver(std::function<QString(quint64)> resolver)
    {
        linkName_ = std::move(resolver);
        changed();
    }

protected:
    void changeEvent(QEvent *event) override;

private:
    void refresh();
    void changed();
    QPointer<VehicleReportStore> store_;
    CollapsibleGroup *group_ = nullptr;
    QTreeWidget *history_ = nullptr;
    int system_ = -1, component_ = -1;
    std::function<QString(quint64)> linkName_;
    QTimer refreshTimer_;
};

#endif
