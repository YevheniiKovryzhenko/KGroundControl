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
#include <QVector>
#include <algorithm>
#include <cmath>

// One filter per source. Supply ordered arrival timestamps in the same
// millisecond clock as nowMs. Repeated reads also account for stopped streams.
class StreamRate
{
public:
    double displayedHz() const { return displayedHz_; }
    double update(const QVector<qint64> &samples, qint64 nowMs);

private:
    qint64 lastArrivalMs_ = -1;
    double filteredHz_ = 0;
    double displayedHz_ = 0;
    qint64 lastDisplayMs_ = -1;
    qint64 settleUntilMs_ = -1;
};

inline double StreamRate::update(const QVector<qint64> &samples, qint64 nowMs)
{
    const int end = samples.size() - 1;
    if (end > 0 && samples.last() != lastArrivalMs_) {
        const qint64 last = samples.last();
        // Use at least ten intervals for slow streams and up to the full
        // timestamp buffer for fast streams. Count intervals, not packets.
        auto rate = [&](int periods, qint64 windowMs) {
            int first = end - 1;
            while (first > 0 && (end - first < periods || last - samples[first] < windowMs))
                --first;
            const auto elapsed = last - samples[first];
            return elapsed > 0 ? 1000.0 * (end - first) / elapsed : 0.0;
        };
        const double average = rate(10, 1500);
        const double recent = rate(4, 300);
        // A sustained step should not have to wait for the longer window.
        const bool changed = std::abs(recent - average) > 0.30 * average;
        const double measured = changed ? recent : average;
        if (measured > 0) {
            const auto elapsed = last - lastArrivalMs_;
            const bool reset = lastArrivalMs_ < 0 || elapsed <= 0 || filteredHz_ == 0;
            // Keep the short time constant through the end of a rate transition.
            if (std::abs(measured - filteredHz_) > 0.25 * measured)
                settleUntilMs_ = last + 600;
            const double tau = last < settleUntilMs_ ? 120.0 : std::max(3000.0, 3000.0 / measured);
            const double weight = reset ? 1.0 : -std::expm1(-elapsed / tau);
            filteredHz_ += weight * (measured - filteredHz_);
            lastArrivalMs_ = last;
        }
    }
    if (filteredHz_ <= 0) return 0;
    const double overdue = nowMs - lastArrivalMs_ - std::max(800.0, 3000.0 / filteredHz_);
    const double estimate = overdue > 0 ? filteredHz_ * std::exp(-overdue / 180.0) : filteredHz_;
    const double delta = std::abs(estimate - displayedHz_);
    // Hold the last digit through small fluctuations. Large changes and
    // stopped streams bypass the half-second refresh limit.
    if (overdue <= 0 && displayedHz_ > 0 && delta < displayedHz_ * 0.15 &&
        (delta < std::max(0.07, displayedHz_ * 0.01) || nowMs - lastDisplayMs_ < 500))
        return displayedHz_;
    lastDisplayMs_ = nowMs;
    displayedHz_ = std::round(estimate * 10.0) / 10.0;
    return displayedHz_;
}
