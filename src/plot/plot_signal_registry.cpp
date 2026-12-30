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

#include "plot/plot_signal_registry.h"

#include <algorithm>

PlotSignalRegistry& PlotSignalRegistry::instance() {
    static PlotSignalRegistry inst;
    return inst;
}

PlotSignalRegistry::PlotSignalRegistry() : QObject(nullptr) {}

void PlotSignalRegistry::tagSignal(const PlotSignalDef& def) {
    QWriteLocker guard(&lock_);
    if (!defs_.contains(def.id)) {
        defs_.insert(def.id, def);
        data_.insert(def.id, {});
        order_.push_back(def.id);
        guard.unlock();
        emit signalsChanged();
    } else if (defs_[def.id].label != def.label) {
        defs_[def.id].label = def.label;
        guard.unlock();
        emit signalsChanged();
    }
}

QString PlotSignalRegistry::displayLabel(const QString& id) const {
    QReadLocker guard(&lock_);
    const auto it = defs_.constFind(id);
    return it == defs_.cend() ? id : it->displayLabel();
}

void PlotSignalRegistry::updateLabel(const QString& id, const QString& label) {
    QWriteLocker guard(&lock_);
    auto it = defs_.find(id);
    if (it == defs_.end() || it->label == label) return;
    it->label = label;
    guard.unlock();
    emit signalsChanged();
}

void PlotSignalRegistry::untagSignal(const QString& id) {
    QWriteLocker guard(&lock_);
    if (defs_.contains(id)) {
        defs_.remove(id);
        data_.remove(id);
        int idx = order_.indexOf(id);
        if (idx >= 0) order_.remove(idx);
        guard.unlock();
        emit signalsChanged();
    }
}

void PlotSignalRegistry::setTagged(const PlotSignalDef& def, bool enabled) {
    if (enabled) tagSignal(def);
    else untagSignal(def.id);
}

bool PlotSignalRegistry::isTagged(const QString& id) const {
    QReadLocker guard(&lock_);
    return defs_.contains(id);
}

QSet<QString> PlotSignalRegistry::taggedIds() const {
    QReadLocker guard(&lock_);
    QSet<QString> out;
    out.reserve(defs_.size());
    for (auto it = defs_.begin(); it != defs_.end(); ++it) {
        out.insert(it.key());
    }
    return out;
}

QSet<QString> PlotSignalRegistry::taggedIdsByPrefix(const QString& prefix) const {
    QReadLocker guard(&lock_);
    QSet<QString> out;
    for (auto it = defs_.begin(); it != defs_.end(); ++it) {
        if (prefix.isEmpty() || it.key().startsWith(prefix)) {
            out.insert(it.key());
        }
    }
    return out;
}

void PlotSignalRegistry::appendSample(const QString& id, qint64 t_ns, double value) {
    QWriteLocker guard(&lock_);
    auto it = data_.find(id);
    if (it == data_.end()) return;
    if (epoch_ns_ < 0) epoch_ns_ = t_ns; // set global epoch at first sample
    // Ordered samples allow both renderers to seek directly into history.
    // Producers can deliver a late sample after a newer one.
    if (it->isEmpty() || t_ns >= it->constLast().t_ns) {
        it->append({t_ns, value});
    } else {
        const auto pos = std::upper_bound(it->cbegin(), it->cend(), t_ns,
            [](qint64 time, const PlotSignalSample &sample) { return time < sample.t_ns; });
        it->insert(pos - it->cbegin(), PlotSignalSample{t_ns, value});
    }
    // Trim history older than bufferDurationSec_
    if (bufferDurationSec_ > 0) {
        const qint64 oldest_ns = it->constLast().t_ns - static_cast<qint64>(bufferDurationSec_ * 1e9);
        auto& vec = *it;
        // Remove from front while older than window. Keep simple linear trim; samples are appended in time order.
        int keepFrom = 0;
        const int N = vec.size();
        while (keepFrom < N && vec[keepFrom].t_ns < oldest_ns) ++keepFrom;
        if (keepFrom > 0) vec.erase(vec.begin(), vec.begin() + keepFrom);
    }
    // Retain every sample, but post at most one pending display update.
    const bool scheduled = !pendingSignals_.isEmpty();
    pendingSignals_.insert(id);
    if (scheduled) return;
    guard.unlock();
    QMetaObject::invokeMethod(this, [this] {
        QSet<QString> pending;
        {
            QWriteLocker locker(&lock_);
            pending.swap(pendingSignals_);
        }
        for (const auto &id : pending) emit samplesAppended(id);
    }, Qt::QueuedConnection);
}

QVector<PlotSignalDef> PlotSignalRegistry::listSignals() const {
    QReadLocker guard(&lock_);
    QVector<PlotSignalDef> out;
    out.reserve(defs_.size());
    // return in insertion order to ensure stable UI append-at-bottom behavior
    for (const auto& id : order_) {
        auto it = defs_.find(id);
        if (it != defs_.end()) out.push_back(it.value());
    }
    return out;
}

QVector<PlotSignalSample> PlotSignalRegistry::getSamples(const QString& id) const {
    QReadLocker guard(&lock_);
    return data_.value(id);
}

PlotSignalRegistry::SampleMap PlotSignalRegistry::snapshot() const
{
    QReadLocker guard(&lock_);
    return data_;
}

void PlotSignalRegistry::setBufferDurationSec(double seconds) {
    if (seconds <= 0) seconds = 1.0; // minimal sane value
    {
        QWriteLocker guard(&lock_);
        if (qFuzzyCompare(bufferDurationSec_, seconds)) return;
        bufferDurationSec_ = seconds;
        // Perform a trimming pass for all signals based on current time
        const qint64 now_ns = QDateTime::currentDateTimeUtc().toMSecsSinceEpoch() * 1000000LL;
        const qint64 oldest_ns = now_ns - static_cast<qint64>(bufferDurationSec_ * 1e9);
        for (auto it = data_.begin(); it != data_.end(); ++it) {
            auto& vec = it.value();
            int keepFrom = 0;
            const int N = vec.size();
            while (keepFrom < N && vec[keepFrom].t_ns < oldest_ns) ++keepFrom;
            if (keepFrom > 0) vec.erase(vec.begin(), vec.begin() + keepFrom);
        }
    }
    emit bufferDurationChanged(seconds);
}

double PlotSignalRegistry::bufferDurationSec() const {
    QReadLocker guard(&lock_);
    return bufferDurationSec_;
}

qint64 PlotSignalRegistry::epochNs() const {
    QReadLocker guard(&lock_);
    return epoch_ns_;
}

void PlotSignalRegistry::clearAllSamplesAndResetEpoch() {
    qint64 epoch;
    {
        QWriteLocker guard(&lock_);
        for (auto it = data_.begin(); it != data_.end(); ++it) it.value().clear();
        epoch = epoch_ns_ = QDateTime::currentDateTimeUtc().toMSecsSinceEpoch() * 1000000LL;
    }
    emit samplesCleared();
    emit epochChanged(epoch);
}
