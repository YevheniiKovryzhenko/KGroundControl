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

#ifndef VEHICLE_REPORTS_H
#define VEHICLE_REPORTS_H

#include <QObject>
#include <QThread>
#include <QMutex>
#include <QVector>
#include <memory>
#include <functional>
#ifndef MAVLINK_USE_MESSAGE_INFO
#define MAVLINK_USE_MESSAGE_INFO
#endif
#include "all/mavlink.h"

struct VehicleReport
{
    quint64 id = 0;
    qint64 timestamp = 0;
    quint64 connection = 0, session = 0;
    uint8_t system = 0, component = 0, severity = MAV_SEVERITY_INFO;
    QString category, text;
    uint16_t command = 0;
    uint8_t commandResult = MAV_RESULT_ACCEPTED;
    uint32_t eventId = 0;
    QByteArray arguments;
};

class ParameterStore;
class VehicleReportWorker;
// Collects reports on a worker thread, independently of inspector windows.
// The parser submits only relevant messages via a bounded queue.
class VehicleReportStore : public QObject
{
    Q_OBJECT
public:
    explicit VehicleReportStore(QObject *parent = nullptr);
    ~VehicleReportStore() override;
    using Input = std::function<void(quint64 session, const mavlink_message_t &, qint64 timestamp)>;
    ParameterStore *parameters() const;
    Input input(quint64 connection) const;
    void noteCommand(quint64 connection, uint8_t system, uint8_t component, uint16_t command, float p1, float p2,
                     float p3);
    QVector<VehicleReport> snapshot() const;
    void configure(int limit, uint8_t ourSystem, uint8_t ourComponent, bool autoFetch);
    void clear();
    int limit() const;
    static QString severityName(uint8_t severity);
signals:
    void changed();
    void outbound(quint64 connection, quint64 session, const QByteArray &bytes);

private:
    struct State
    {
        mutable QMutex mutex;
        QVector<VehicleReport> reports;
        VehicleReportWorker *receiver = nullptr;
        int pending = 0;
        int limit = 1000;
        quint64 epoch = 0, nextId = 1;
    };
    std::shared_ptr<State> state_;
    QThread thread_;
    VehicleReportWorker *worker_ = nullptr;
    friend class VehicleReportWorker;
};

#endif
