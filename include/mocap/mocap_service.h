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
#include "general/settings.h"
#include <QMap>
#include <QMutex>
#include <QWaitCondition>
#include <memory>
#include <atomic>
#include <QDeadlineTimer>

class connection_manager;
class MocapRelay;

struct MocapFrame : optitrack_message_t {
    quint64 sequence = 0;
    qint64 time_ms = 0;
    double roll = 0, pitch = 0, yaw = 0, freq_hz = 0;
    // Presentation only. Expiration and relay decisions always use time_ms.
    qint64 displayAgeMs = 0;
    bool simulated = false;
};

struct MocapSnapshot {
    QMap<int, MocapFrame> frames;
    int bytes = 0, queued = 0;
    qint64 lastPacket = 0;
    bool conflict = false;
};

// Producers and relay workers share only the latest frame per ID. No callbacks,
// plotting or port writes run while holding the sample lock.
class MocapStore
{
public:
    void publish(const QVector<optitrack_message_t> &batch, mocap_rotation rotation, bool simulated);
    void clearSource(bool simulated);
    void collect(MocapSnapshot &snapshot, QVector<MocapFrame> &samples);
    quint64 sequence(int id);
    bool next(const mocap_relay_settings &settings, quint64 &consumed, MocapFrame &frame, QDeadlineTimer deadline);
    void wake();

private:
    QMutex mutex_;
    QWaitCondition changed_;
    QMap<int, MocapFrame> frames_;
    QVector<MocapFrame> samples_;
    quint64 revision_ = 0;
    bool conflict_ = false;
};

class MocapService : public QObject
{
    Q_OBJECT
public:
    explicit MocapService(connection_manager *ports, QObject *parent = nullptr);
    ~MocapService() override;
    MocapSnapshot snapshot() const;
    const mocap_settings &network() const { return network_; }
    QThread::Priority priority() const { return priority_; }
    bool listening() const { return receiver_.isRunning(); }
    QString error() const { return error_; }
    const fake_mocap_settings &simulation() const { return simulation_; }
    bool open(const mocap_settings &settings, QThread::Priority priority);
    void closeSocket();
    bool simulate(const fake_mocap_settings &settings);
    void stopAll();

    const QMap<int, mocap_relay_settings> &relays() const { return relays_; }
    int saveRelay(int id, const mocap_relay_settings &settings);
    void removeRelay(int id);
    void setEnabled(int id, bool enabled);

signals:
    void relaysChanged();

private:
    void syncPorts();
    void persistRelays() const;
    void stopRelay(int id);
    void sampleMetrics();
    connection_manager *ports_;
    mocap_settings network_;
    QThread::Priority priority_ = QThread::TimeCriticalPriority;
    QString error_;
    fake_mocap_settings simulation_;
    QMap<int, mocap_relay_settings> relays_;
    QMap<int, MocapRelay *> workers_;
    int nextId_ = 1;
    MocapStore store_;
    QThread receiver_;
    std::unique_ptr<QThread> simulator_, metrics_;
    std::atomic<int> bytes_{0}, queued_{0};
    std::atomic<qint64> lastPacket_{0};
    mutable QMutex snapshotMutex_;
    MocapSnapshot snapshot_;
};
