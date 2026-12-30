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
#include <QObject>
#include <QReadWriteLock>
#include <QVector>
#include <QHash>
#include <QSet>
#include <QColor>
#include <QString>
#include <QDateTime>

// A shared registry of tagged signals available to all plotting manager instances.
// Minimal interface: tag/untag signals and append samples. Emits updates when list changes.

struct PlotSignalSample {
    qint64 t_ns; // UTC nanoseconds
    double value;
};

struct PlotSignalDef {
    QString id;       // unique key (e.g., "source/sysid/compid/name/field")
    QString label;    // human readable label
    QString displayLabel() const { return label.isEmpty() ? id : label; }
};

class PlotSignalRegistry : public QObject {
    Q_OBJECT
public:
    static PlotSignalRegistry& instance();

    // Add/remove a signal definition (thread-safe)
    void tagSignal(const PlotSignalDef& def);
    void untagSignal(const QString& id);
    void setTagged(const PlotSignalDef& def, bool enabled);
    bool isTagged(const QString& id) const;
    QString displayLabel(const QString& id) const;
    void updateLabel(const QString& id, const QString& label);
    QSet<QString> taggedIds() const;
    QSet<QString> taggedIdsByPrefix(const QString& prefix) const;

    // Append a sample (thread-safe). If id unknown, ignored.
    void appendSample(const QString& id, qint64 t_ns, double value);

    // Snapshot accessors (thread-safe)
    QVector<PlotSignalDef> listSignals() const;
    QVector<PlotSignalSample> getSamples(const QString& id) const;

    using SampleMap = QHash<QString, QVector<PlotSignalSample>>;
    SampleMap snapshot() const;

    // Buffer duration management (seconds)
    void setBufferDurationSec(double seconds);
    double bufferDurationSec() const;

    // Global epoch (start) time in ns for plotting (relative X ticks)
    qint64 epochNs() const;
    // Clear all recorded samples (keep tags) and reset epoch to now
    void clearAllSamplesAndResetEpoch();

signals:
    void signalsChanged();
    void samplesAppended(QString id);
    void bufferDurationChanged(double seconds);
    void samplesCleared();
    void epochChanged(qint64 epoch_ns);

private:
    PlotSignalRegistry();
    mutable QReadWriteLock lock_;
    QSet<QString> pendingSignals_;
    QHash<QString, PlotSignalDef> defs_;         // id -> def
    QVector<QString> order_;                     // insertion order of ids
    SampleMap data_; // id -> samples (append-only)
    double bufferDurationSec_ = 60.0; // default 60 seconds
    qint64 epoch_ns_ = -1; // first-sample time or reset time; -1 if unset
};
