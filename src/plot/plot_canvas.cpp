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

#include "plot/plot_canvas.h"
#include "plot/plot_signal_registry.h"

#include <QPainter>
#include <QPaintEvent>
#include <QElapsedTimer>
#include <QtMath>
#include <QDateTime>
#include <QMouseEvent>
#include <QVector3D>
#include <QQuaternion>
#include <QPainterPath>
#include <cmath>
#include <algorithm>

static QQuaternion bodyToWorld(double roll, double pitch, double yaw)
{
    // MAVLink attitude is intrinsic Z-Y-X in radians. Roll and pitch follow
    // the vehicle heading, so compose yaw * pitch * roll in that order.
    const QQuaternion x(std::cos(roll / 2), std::sin(roll / 2), 0, 0);
    const QQuaternion y(std::cos(pitch / 2), 0, std::sin(pitch / 2), 0);
    const QQuaternion z(std::cos(yaw / 2), 0, 0, std::sin(yaw / 2));
    return (z * y * x).normalized();
}

PlotCanvas::PlotCanvas(QWidget* parent) : QWidget(parent) {
    setAutoFillBackground(true);
    setMinimumSize(200, 220);
    setFocusPolicy(Qt::ClickFocus); // Let a plot click finish inline title editing.
    // Set up a palette of contrasting colors (10 common distinct hues)
    paletteColors_ = {
        QColor(0xE6,0x7E,0x22), // orange
        QColor(0x2E,0x86,0xC1), // blue
        QColor(0x27,0xAE,0x60), // green
        QColor(0x8E,0x44,0xAD), // purple
        QColor(0xC0,0x39,0x2B), // red
        QColor(0x16,0xA0,0x85), // teal
        QColor(0xF1,0xC4,0x0F), // yellow
        QColor(0xD3,0x69,0xFF), // violet
        QColor(0x7F,0x8C,0x8D), // gray
        QColor(0x1A,0xBC,0x9C)  // mint
    };
    // Initialize throttling timer
    monotonic_.start();
    throttleTimer_.setSingleShot(true);
    connect(&throttleTimer_, &QTimer::timeout, this, [this] {
        lastUpdateMs_ = monotonic_.elapsed();
        update();
    });

    // Initialize 3D camera
    resetCamera();
}

// Arcball setters
void PlotCanvas::setShowArcball(bool show) {
    showArcball_ = show;
    update();
}

void PlotCanvas::setArcballRadius(double frac) {
    // store normalized fraction clamped to reasonable range
    arcballRadius_ = std::clamp(frac, 0.05, 1.0);
}

void PlotCanvas::setArcballSensitivity(double s) {
    arcballSensitivity_ = std::max(0.01, s);
}

PlotCanvas::~PlotCanvas() = default;

void PlotCanvas::setRegistry(PlotSignalRegistry* reg) {
    if (registry_) disconnect(registry_, nullptr, this, nullptr);
    registry_ = reg;
    if (registry_) {
        // Only repaint on data for signals that are currently enabled (visible)
        connect(registry_, &PlotSignalRegistry::samplesAppended, this, [this](const QString& id){
            // If data-driven repaints are disabled, ignore sample events; the force timer drives repaints
            if (!dataDrivenRepaint_ || paused_ || !isVisible()) return;
            if (mode_ == Mode3D) {
                bool anyGroupEnabled = false;
                for (const auto& g : groups3D_) {
                    if (!g.enabled) continue;
                    if (g.signalIds.contains(id) ||
                        (g.attitudeMode == "Euler" && (g.rollSignal == id || g.pitchSignal == id || g.yawSignal == id)) ||
                        (g.attitudeMode == "Quaternion" && (g.qxSignal == id || g.qySignal == id || g.qzSignal == id || g.qwSignal == id))) {
                        anyGroupEnabled = true; break;
                    }
                }
                if (anyGroupEnabled) {
                    // Use requestRepaint so pause and max-rate throttling are respected
                    requestRepaint();
                }
                return;
            }
            // In 2D, only request repaint if the appended sample belongs to an enabled signal
            if (!enabledIds_.isEmpty() && enabledIds_.contains(id)) requestRepaint();
        });
        connect(registry_, &PlotSignalRegistry::signalsChanged, this, [this]{ requestRepaint(); });
        connect(registry_, &PlotSignalRegistry::samplesCleared, this, [this]{ frozen_.clear(); legendTopLeft_.reset(); update(); });
        connect(registry_, &PlotSignalRegistry::epochChanged, this, [this](qint64){ update(); });
    }
}

void PlotCanvas::setEnabledSignals(const QVector<QString>& ids) {
    enabledIds_ = ids;
    update();
}

void PlotCanvas::setCameraDistance(float distance) {
    cameraDistance_ = qMax(0.1f, distance);
    update();
    emit cameraChanged(cameraOrientation_, cameraDistance_);
}

// UI helper: set camera from Euler angles (converts to quaternion internally)
void PlotCanvas::setCameraFromEuler(float roll, float pitch, float yaw) {
    // Wrap angles to [-180, 180] range instead of clamping
    auto wrapAngle = [](float angle) -> float {
        angle = std::fmod(angle + 180.0f, 360.0f);
        if (angle < 0.0f) angle += 360.0f;
        return angle - 180.0f;
    };
    roll = wrapAngle(roll);
    pitch = wrapAngle(pitch);
    yaw = wrapAngle(yaw);
    
    // Convert to quaternion (QQuaternion::fromEulerAngles uses pitch, yaw, roll order)
    cameraOrientation_ = QQuaternion::fromEulerAngles(pitch, yaw, roll);
    cameraOrientation_.normalize();
    
    update();
    emit cameraChanged(cameraOrientation_, cameraDistance_);
}

// UI helper: get Euler angles from quaternion
void PlotCanvas::getCameraEuler(float& roll, float& pitch, float& yaw) const {
    QVector3D euler = cameraOrientation_.toEulerAngles();
    pitch = euler.x();
    yaw = euler.y();
    roll = euler.z();
    
    // Wrap angles to [-180, 180] range for consistent UI display
    auto wrapAngle = [](float angle) -> float {
        angle = std::fmod(angle + 180.0f, 360.0f);
        if (angle < 0.0f) angle += 360.0f;
        return angle - 180.0f;
    };
    roll = wrapAngle(roll);
    pitch = wrapAngle(pitch);
    yaw = wrapAngle(yaw);
}

void PlotCanvas::setTimeWindowSec(double seconds) {
    windowSec_ = qMax(0.1, seconds);
}

void PlotCanvas::setTimeUnitScale(double toSecondsScale) {
    xUnitToSeconds_ = qMax(1e-12, toSecondsScale);
}

void PlotCanvas::setYAxisAutoExpand(bool enabled) { yAutoExpand_ = enabled; }
void PlotCanvas::setYAxisAutoShrink(bool enabled) { yAutoShrink_ = enabled; }

void PlotCanvas::setYAxisRange(double minVal, double maxVal) {
    yMin_ = minVal; yMax_ = maxVal;
}

void PlotCanvas::setYAxisLog(bool enabled) {
    yLog_ = enabled;
}

// X-axis methods
void PlotCanvas::setXAxisAutoExpand(bool enabled) { xAutoExpand_ = enabled; }
void PlotCanvas::setXAxisAutoShrink(bool enabled) { xAutoShrink_ = enabled; }

void PlotCanvas::setXAxisRange(double minVal, double maxVal) {
    xMin_ = minVal; xMax_ = maxVal;
}

void PlotCanvas::setXAxisLog(bool enabled) {
    xLog_ = enabled;
}

// Z-axis methods
void PlotCanvas::setZAxisAutoExpand(bool enabled) { zAutoExpand_ = enabled; }
void PlotCanvas::setZAxisAutoShrink(bool enabled) { zAutoShrink_ = enabled; }

void PlotCanvas::setZAxisRange(double minVal, double maxVal) {
    zMin_ = minVal; zMax_ = maxVal;
}

void PlotCanvas::setZAxisLog(bool enabled) {
    zLog_ = enabled;
}

void PlotCanvas::setSignalColor(const QString& id, const QColor& color) {
    colorById_[id] = color;
}

void PlotCanvas::setSignalWidth(const QString& id, int width) {
    widthById_[id] = qMax(1, width);
}

void PlotCanvas::setSignalStyle(const QString& id, Qt::PenStyle style) {
    styleById_[id] = style;
}

void PlotCanvas::setSignalDashPattern(const QString& id, const QVector<qreal>& pattern) {
    dashPatternById_[id] = pattern;
}

void PlotCanvas::setSignalScatterStyle(const QString& id, int style) {
    scatterStyleById_[id] = style;
}

void PlotCanvas::setSignalGain(const QString& id, double a) { gainById_[id] = a; }
void PlotCanvas::setSignalOffset(const QString& id, double b) { offsetById_[id] = b; }
void PlotCanvas::setSignalInvert(const QString& id, bool invert) { invertById_[id] = invert; }
void PlotCanvas::setSignalLegendEquation(const QString& id, bool enabled) { legendMathById_[id] = enabled; }

QVector<PlotSignalSample> PlotCanvas::samplesFor(const QString &id) const
{
    return paused_ ? frozen_.value(id) : registry_->getSamples(id);
}

void PlotCanvas::setPaused(bool paused)
{
    if (paused == paused_) return;
    paused_ = paused;
    throttleTimer_.stop();
    if (paused_ && registry_) {
        // A timestamp alone cannot protect a paused view from buffer eviction.
        frozen_ = registry_->snapshot();
        pausedTimeNs_ = QDateTime::currentMSecsSinceEpoch() * 1000000LL;
    } else {
        frozen_.clear();
    }
    update();
}

void PlotCanvas::fitView()
{
    if (mode_ == Mode3D) {
        autoRangeCamera();
    } else {
        fitY_ = true;
        update();
    }
}

void PlotCanvas::resetCamera() {
    // Reset rotations to sensible defaults and auto-range distance to fit data
    cameraOrientation_ = QQuaternion::fromEulerAngles(-176.0f, -115.0f, 77.0f);
    cameraOrientation_.normalize();
    autoRangeCamera();
}

QStringList Plot3DGroup::activeSignals() const
{
    QStringList ids = signalIds;
    if (attitudeMode == "Euler") ids << rollSignal << pitchSignal << yawSignal;
    if (attitudeMode == "Quaternion") ids << qxSignal << qySignal << qzSignal << qwSignal;
    return ids;
}

bool Plot3DGroup::hasDistinctSignals() const
{
    auto ids = activeSignals();
    return signalIds.size() == 3 && !ids.contains(QString()) && !ids.removeDuplicates();
}

void PlotCanvas::setGroups3D(const QVector<Plot3DGroup>& groups)
{
    auto enabledNames = [](const auto& list) {
        QStringList names;
        for (const auto& group : list)
            if (group.enabled) names.append(group.name);
        return names;
    };
    const auto old = enabledNames(groups3D_);
    groups3D_ = groups;
    // Inline edits may temporarily leave an axis empty or mapped twice.
    for (auto &group : groups3D_)
        if (group.enabled && !group.hasDistinctSignals()) group.enabled = false;
    const auto names = enabledNames(groups3D_);
    if (old != names) {
        if (!names.contains(followGroup_)) followGroup_.clear();
        if (old.isEmpty()) fitPending_ = true;
        emit groupsChanged(names);
    }
    if (mode_ == Mode3D) update();
}

void PlotCanvas::setFollowGroup(const QString& name)
{
    followGroup_ = name;
    autoRangeCamera();
}

// Use X sample times within the shared history, holding the latest Y/Z value
// at or before each time. Never fabricate missing axes or extrapolate history.
QVector<PlotCanvas::GroupSample> PlotCanvas::groupSamples(const Plot3DGroup& group) const
{
    QVector<GroupSample> result;
    if (!registry_ || group.signalIds.size() != 3) return result;
    QVector<QVector<PlotSignalSample>> axes;
    qint64 start = std::numeric_limits<qint64>::min();
    qint64 end = std::numeric_limits<qint64>::max();
    for (const auto& id : group.signalIds) {
        auto samples = samplesFor(id);
        if (samples.isEmpty()) return result;
        start = qMax(start, samples.first().t_ns);
        end = qMin(end, samples.last().t_ns);
        axes.append(std::move(samples));
    }
    const qint64 now = paused_ ? pausedTimeNs_ : QDateTime::currentMSecsSinceEpoch() * 1000000LL;
    end = qMin(end, now);
    if (group.tailEnabled && group.tailTimeSpanSec > 0)
        start = qMax(start, now - qint64(group.tailTimeSpanSec * 1e9));
    auto after = [](const auto& samples, qint64 t) {
        return std::upper_bound(samples.cbegin(), samples.cend(), t,
            [](qint64 t, const PlotSignalSample& s) { return t < s.t_ns; });
    };
    const auto& x = axes.constFirst();
    auto stop = after(x, end);
    if (stop == x.cbegin() || (stop - 1)->t_ns < start) return result;
    auto first = group.tailEnabled
        ? std::lower_bound(x.cbegin(), stop, start, [](const PlotSignalSample& s, qint64 t) { return s.t_ns < t; })
        : stop - 1;
    result.reserve(stop - first);
    auto y = after(axes.at(1), first->t_ns) - 1;
    auto z = after(axes.at(2), first->t_ns) - 1;
    for (auto it = first; it != stop; ++it) {
        while (y + 1 != axes.at(1).cend() && (y + 1)->t_ns <= it->t_ns) ++y;
        while (z + 1 != axes.at(2).cend() && (z + 1)->t_ns <= it->t_ns) ++z;
        double a, b, c;
        if (!transformValue(group.signalIds[0], it->value, a) ||
            !transformValue(group.signalIds[1], y->value, b) ||
            !transformValue(group.signalIds[2], z->value, c)) continue;
        const QVector3D position(a, b, c);
        if (!qIsFinite(position.x()) || !qIsFinite(position.y()) || !qIsFinite(position.z())) continue;
        if ((xLog_ && position.x() <= 0) || (yLog_ && position.y() <= 0) || (zLog_ && position.z() <= 0)) continue;
        result.append({it->t_ns, position});
    }
    return result;
}

void PlotCanvas::autoRangeCamera()
{
    pan_ = {};
    fitPending_ = true;
    update();
}

QColor PlotCanvas::pickColorFor(const QString& id) const {
    if (colorById_.contains(id)) return colorById_[id];
    // Assign from palette in a round-robin manner
    if (!paletteColors_.isEmpty()) {
        const QColor c = paletteColors_.at(paletteIdx_ % paletteColors_.size());
        // mutable map would be needed; colorById_ is non-const here because method is const; we store lazily via const_cast
        const_cast<PlotCanvas*>(this)->colorById_.insert(id, c);
        const_cast<PlotCanvas*>(this)->paletteIdx_ = (paletteIdx_ + 1) % qMax(1, paletteColors_.size());
        return c;
    }
    // Fallback to a deterministic hash color if palette empty
    uint h = qHash(id);
    return QColor::fromHsl(int(h % 360), 200, 150);
}

void PlotCanvas::requestRepaint() {
    if (!isVisible()) return;
    if (paused_) { update(); return; } // allow edits to the frozen view
    if (maxRateHz_ <= 0) { QWidget::update(); return; }
    const int minIntervalMs = qMax(1, int(1000.0 / double(maxRateHz_) + 0.5));
    const qint64 nowMs = monotonic_.elapsed();
    if (lastUpdateMs_ < 0 || (nowMs - lastUpdateMs_) >= minIntervalMs) {
        throttleTimer_.stop();
        lastUpdateMs_ = nowMs;
        QWidget::update();
        return;
    }
    // Too soon: arm a single-shot timer to fire at the next allowed time if not already queued
    int remaining = int(minIntervalMs - (nowMs - lastUpdateMs_));
    if (remaining < 1) remaining = 1;
    if (!throttleTimer_.isActive()) throttleTimer_.start(remaining);
}

void PlotCanvas::paintEvent(QPaintEvent* ev) {
    Q_UNUSED(ev);
    titleTargets_ = {};
    QPainter p(this);
    p.fillRect(rect(), bgColor_.isValid() ? bgColor_ : palette().base());

    if (!registry_) return;

    // In 3D mode we render based on 3D groups (not per-signal enabled list).
    // Always render 3D scene (axes, grid) even if no groups are enabled yet
    if (mode_ == Mode3D) {
        // 3D mode - render groups as 3D points
        // Always render the 3D scene even when paused so the last frame remains visible
        render3D(p, rect());
        return;
    }

    // 2D mode - existing plotting logic

    // Determine time span in absolute UTC nanoseconds; freeze when paused
    qint64 now_ns = paused_ ? pausedTimeNs_ : (QDateTime::currentDateTimeUtc().toMSecsSinceEpoch() * 1000000LL);
    qint64 start_ns = now_ns - static_cast<qint64>(windowSec_ * 1e9);

    // We'll compute dynamic margins to allocate space for tick labels and axis labels
    QFontMetrics fm = p.fontMetrics();

    // Provisional plot rect to estimate ticks first (will recompute after measuring labels)
    QRectF plotRect = rect().adjusted(40, 10, -10, -25);

    // Transform the visible interval once. Bounds and drawing must use the
    // same samples even when the producer appends during a paint event.
    QVector<QVector<PlotSignalSample>> series;
    series.reserve(enabledIds_.size());
    double mn = std::numeric_limits<double>::infinity();
    double mx = -mn;
    for (const auto &id : std::as_const(enabledIds_)) {
        const auto samples = samplesFor(id);
        auto first = std::lower_bound(samples.cbegin(), samples.cend(), start_ns,
                                      [](const PlotSignalSample &s, qint64 t) { return s.t_ns < t; });
        auto &points = series.emplaceBack();
        points.reserve(samples.cend() - first);
        for (auto it = first; it != samples.cend() && it->t_ns <= now_ns; ++it) {
            double value;
            if (transformValue(id, it->value, value) && (!yLog_ || value > 0)) {
                mn = qMin(mn, value);
                mx = qMax(mx, value);
            } else {
                // Preserve a gap at invalid samples rather than connecting across it.
                value = std::numeric_limits<double>::quiet_NaN();
            }
            points.append({it->t_ns, value});
        }
    }
    double yMin = yMin_, yMax = yMax_;
    if ((fitY_ || yAutoExpand_ || yAutoShrink_) && mn <= mx) {
        if (qFuzzyCompare(mn, mx)) {
            if (yLog_) { mn /= 10; mx *= 10; }
            else { mn -= 1; mx += 1; }
        }
        if (fitY_ && !yLog_) {
            const auto padding = (mx - mn) * 0.05;
            mn -= padding;
            mx += padding;
        }
        // Expand: allow outward growth only (min can decrease, max can increase)
        if (fitY_) {
            yMin = mn;
            yMax = mx;
        } else if (yAutoExpand_) {
            yMin = qMin(yMin_, mn);
            yMax = qMax(yMax_, mx);
        } else {
            yMin = yMin_;
            yMax = yMax_;
        }
        // Shrink: allow inward tightening only (min can increase, max can decrease)
        if (yLog_ && yMin <= 0) yMin = mn;
        if (yAutoShrink_ && mn < yMax && mx > yMin) {
            yMin = qMax(yMin, mn);
            yMax = qMin(yMax, mx);
        }
        // Notify listeners if changed
        if (fitY_ || !qFuzzyCompare(lastAutoYMin_, yMin) || !qFuzzyCompare(lastAutoYMax_, yMax)) {
            lastAutoYMin_ = yMin; lastAutoYMax_ = yMax;
            emit yAutoRangeUpdated(yMin, yMax);
        }
    }
    fitY_ = false;
    // A manual edit can temporarily leave equal or reversed limits.
    if (yLog_ && yMin <= 0) yMin = yMax > 0 ? yMax / 100 : 0.01;
    if (!(yMax > yMin)) yMax = yLog_ ? yMin * 10 : yMin + 1;
    // Persist last used range (used as baseline when toggling expand/shrink)
    yMin_ = yMin;
    yMax_ = yMax;

    // Prepare tick counts (auto or fixed)
    const int autoYTicks = qBound(2, int(plotRect.height() / 60), 8);
    const int nYTicks = (tickCountY_ > 0 ? tickCountY_ : autoYTicks);

    // Y mapping function depends on computed yMin/yMax and log
    auto mapY = [&](double v){
        if (yLog_) {
            double lv = qLn(qMax(v, 1e-12));
            double lmin = qLn(qMax(yMin, 1e-12));
            double lmax = qLn(qMax(yMax, 1e-12));
            return plotRect.bottom() - (plotRect.height() * (lv - lmin) / (lmax - lmin));
        }
        return plotRect.bottom() - (plotRect.height() * (v - yMin) / (yMax - yMin));
    };

    // Compute dynamic margins: left for Y tick labels + vertical unit, bottom for X ticks + axis title, right for half X label, top small padding
    const int tickMarkLen = 4;
    // Prepare helpers for tick label formatting
    auto tickLabelY = [&](double v){
        if (sciY_) {
            return QString::number(v, 'E', 3);
        }
        return yLog_ ? QString::number(v, 'g', 3) : QString::number(v, 'g', 4);
    };
    // Provisional Y tick values to estimate label widths (include interior and boundaries)
    QVector<double> yTickPreview; yTickPreview.reserve(qMax(0, nYTicks-1) + 2);
    for (int i = 1; i < nYTicks; ++i) {
        double frac = double(i)/nYTicks;
        if (yLog_) {
            double lmin = qLn(qMax(yMin, 1e-12));
            double lmax = qLn(qMax(yMax, 1e-12));
            yTickPreview.push_back(qExp(lmin + frac*(lmax - lmin)));
        } else {
            yTickPreview.push_back(yMin + frac*(yMax - yMin));
        }
    }
    // Include min/max labels for width estimation too
    yTickPreview.push_front(yMin);
    yTickPreview.push_back(yMax);
    // Estimate Y tick label widths including boundaries
    double maxYLabelW = 0.0;
    for (double vy : yTickPreview) {
        QString lbl = tickLabelY(vy);
        maxYLabelW = qMax(maxYLabelW, double(fm.horizontalAdvance(lbl)));
    }
    // Space for vertical Y unit label (rotated). Horizontal thickness roughly font height
    int yUnitBandW = titles_[Qt::YAxis].isEmpty() ? 0 : (fm.height() + 4);
    int leftMargin = int(yUnitBandW + 8 + maxYLabelW + 6 + tickMarkLen + 2);

    // Build X tick step and labels using actual tick times aligned to global epoch.
    // Label text width must be computed from real values, not window fractions, to avoid clipping.
    auto niceStep = [&](double target) {
        double pow10 = qPow(10.0, qFloor(qLn(target)/qLn(10.0)));
        double base = target / pow10;
        double m;
        if (base < 1.5) m = 1.0; else if (base < 3.5) m = 2.0; else if (base < 7.5) m = 5.0; else m = 10.0;
        return m * pow10;
    };
    const double desiredXTicks = (tickCountX_ > 0 ? tickCountX_ : qBound(3, int(plotRect.width()/120), 10));
    double stepSec = niceStep(windowSec_ / desiredXTicks);
    const qint64 epoch_ns = registry_->epochNs();
    double startSec = (start_ns * 1e-9);
    double anchorSec = (epoch_ns > 0 ? (epoch_ns * 1e-9) : startSec);
    double firstTickSec = anchorSec + qCeil((startSec - anchorSec) / stepSec) * stepSec;
    if (firstTickSec < startSec) firstTickSec += stepSec; // ensure inside window

    // Choose precision based on step in display units
    auto decimalsFor = [&](double stepSeconds){
        double stepDisp = stepSeconds / xUnitToSeconds_;
        if (stepDisp >= 1.0) return 0;
        if (stepDisp >= 0.1) return 1;
        if (stepDisp >= 0.01) return 2;
        return 3;
    };
    const int xDecimals = decimalsFor(stepSec);

    // Generate tick label strings from actual tick seconds, but display as relative to epoch for readability
    QVector<double> xTickSecsPreview;
    QVector<QString> xTickLabelsPreview;
    for (double tSec = firstTickSec; tSec <= startSec + windowSec_ + 1e-9; tSec += stepSec) {
        xTickSecsPreview.push_back(tSec);
    double t_disp = (tSec - anchorSec) / xUnitToSeconds_;
    if (sciX_) xTickLabelsPreview.push_back(QString::number(t_disp, 'E', 1));
    else xTickLabelsPreview.push_back(QString::number(t_disp, 'f', xDecimals));
    }

    // Measure max X label width
    double maxXLabelW = 0.0;
    for (const QString& lbl : xTickLabelsPreview) {
        maxXLabelW = qMax(maxXLabelW, double(fm.horizontalAdvance(lbl)));
    }
    int rightMargin = int(maxXLabelW/2.0) + 8; // half label so rightmost centered label isn't cut
    int xTickBandH = (showXTicks_ ? fm.height() : 0);
    int xAxisTitleH = fm.height();
    int bottomMargin = tickMarkLen + 4 + xTickBandH + 2 + xAxisTitleH + 6;
    int topMargin = 10; // small padding at top

    // Recompute plot rectangle with computed margins
    QRectF full = rect();
    plotRect = QRectF(full.left() + leftMargin,
                      full.top() + topMargin,
                      qMax(10.0, full.width() - leftMargin - rightMargin),
                      qMax(10.0, full.height() - topMargin - bottomMargin));

    // Draw axes rectangle
    // Choose grid/axis color contrasting with background
    QColor baseBg = bgColor_.isValid() ? bgColor_ : palette().base().color();
    const int yiq = ((baseBg.red()*299) + (baseBg.green()*587) + (baseBg.blue()*114)) / 1000;
    const QColor axisColor = (yiq < 128) ? QColor(220,220,220) : QColor(60,60,60);
    p.setPen(QPen(axisColor, 1));
    p.drawRect(plotRect);
        double minX = std::numeric_limits<double>::infinity(), maxX = -std::numeric_limits<double>::infinity();
        double minY = std::numeric_limits<double>::infinity(), maxY = -std::numeric_limits<double>::infinity();
        double minZ = std::numeric_limits<double>::infinity(), maxZ = -std::numeric_limits<double>::infinity();

    // debug: initial min/max (removed noisy prints)
    QVector<double> yTickVals; yTickVals.reserve(nYTicks-1);
    for (int i = 1; i < nYTicks; ++i) {
        double frac = double(i)/nYTicks;
        if (yLog_) {
            // ticks in log space, evenly spaced visually
            yTickVals.push_back(qExp(qLn(qMax(yMin, 1e-12)) + frac*(qLn(qMax(yMax, 1e-12))-qLn(qMax(yMin, 1e-12)))));
        } else yTickVals.push_back(yMin + frac*(yMax - yMin));
    }

    // Build X tick positions; map after final plotRect is known
    auto mapX = [&](qint64 t){ return plotRect.left() + (plotRect.width() * (t - start_ns) / (windowSec_ * 1e9)); };
    QVector<qreal> xTicksPx; xTicksPx.reserve(xTickSecsPreview.size());
    for (double tSec : xTickSecsPreview) {
        qint64 t_ns = qint64(tSec * 1e9);
        qreal x = mapX(t_ns);
        xTicksPx.push_back(x);
    }

    // Grid aligned to ticks
    if (showGrid_) {
        p.setPen(QPen(axisColor.lighter(140), 1, Qt::DotLine));
        if (showXTicks_) {
            for (qreal x : xTicksPx) p.drawLine(QPointF(x, plotRect.top()), QPointF(x, plotRect.bottom()));
        }
        if (showYTicks_) for (double vy : yTickVals) {
            qreal y = mapY(vy);
            p.drawLine(QPointF(plotRect.left(), y), QPointF(plotRect.right(), y));
        }
    }

    // Draw each signal with a continuous polyline connecting consecutive visible samples (after transform)
    p.save();
    p.setClipRect(plotRect);
    p.setRenderHint(QPainter::Antialiasing);
    for (qsizetype iSeries = 0; iSeries < series.size(); ++iSeries) {
        const auto &id = enabledIds_.at(iSeries);
        const auto &samples = series.at(iSeries);
        Qt::PenStyle style = styleById_.value(id, Qt::SolidLine);

        // final min/max computed for drawing
        QVector<qreal> dashPattern = dashPatternById_.value(id, QVector<qreal>());
        // Construct pen and ensure dash patterns are applied explicitly.
        QPen pen(pickColorFor(id), widthById_.value(id, 2));
        if (!dashPattern.isEmpty()) {
            // Force custom dash style when a pattern is present so setDashPattern takes effect
            pen.setStyle(Qt::CustomDashLine);
            pen.setDashPattern(dashPattern);
        } else {
            // Use stored style when no custom pattern is provided
            pen.setStyle(style);
        }
        p.setPen(pen);
        QPointF prev;
        bool havePrev = false;
        for (const auto &s : samples) {
            if (!qIsFinite(s.value)) { havePrev = false; continue; }
            const qreal x = mapX(s.t_ns);
            const qreal y = mapY(s.value);
            if (style == Qt::DotLine) {
                // Draw scatter points instead of lines
                int scatterStyle = scatterStyleById_.value(id, 0); // 0=circle, 1=square, 2=triangle, 3=cross, 4=plus
                int pointSize = qMax(2, widthById_.value(id, 2) * 2);
                QPointF center(x, y);
                
                // Save current pen and set fill brush
                QPen oldPen = p.pen();
                p.setBrush(QBrush(oldPen.color()));
                
                switch (scatterStyle) {
                case 0: // Circle
                    p.drawEllipse(center, pointSize, pointSize);
                    break;
                case 1: // Square
                    p.drawRect(QRectF(x - pointSize, y - pointSize, pointSize * 2, pointSize * 2));
                    break;
                case 2: { // Triangle
                    QPointF points[3] = {
                        QPointF(x, y - pointSize),
                        QPointF(x - pointSize, y + pointSize),
                        QPointF(x + pointSize, y + pointSize)
                    };
                    p.drawPolygon(points, 3);
                    break;
                }
                case 3: // Cross (X)
                    p.setBrush(Qt::NoBrush); // No fill for cross
                    p.drawLine(QPointF(x - pointSize, y - pointSize), QPointF(x + pointSize, y + pointSize));
                    p.drawLine(QPointF(x + pointSize, y - pointSize), QPointF(x - pointSize, y + pointSize));
                    break;
                case 4: // Plus (+)
                    p.setBrush(Qt::NoBrush); // No fill for plus
                    p.drawLine(QPointF(x - pointSize, y), QPointF(x + pointSize, y));
                    p.drawLine(QPointF(x, y - pointSize), QPointF(x, y + pointSize));
                    break;
                }
                
                // Restore pen
                p.setPen(oldPen);
                p.setBrush(Qt::NoBrush);
            } else {
                // Draw connected lines
                if (!havePrev) { prev = QPointF(x, y); havePrev = true; continue; }
                p.drawLine(prev, QPointF(x, y));
                prev = QPointF(x, y);
            }
        }
    }

    p.restore();
    // X-axis and Y-axis units labels (use contrasting axisColor)
    p.setPen(axisColor);
    qreal xTitleTop = plotRect.bottom() + tickMarkLen + 2 + xTickBandH + 2;
    // Empty titles remain editable from the tick bands without reserving a blank Y title.
    titleTargets_[Qt::XAxis].addRect(QRectF(plotRect.left(), plotRect.bottom() - 4,
                                             plotRect.width(), height() - plotRect.bottom() + 4));
    titleTargets_[Qt::YAxis].addRect(QRectF(0, plotRect.top(), plotRect.left() + 4, plotRect.height()));
    p.drawText(QRectF(plotRect.left(), xTitleTop, plotRect.width(), xAxisTitleH+2), Qt::AlignCenter, titles_[Qt::XAxis]);
    if (!titles_[Qt::YAxis].isEmpty()) {
        // Draw vertical Y unit label centered along Y axis, text top-to-bottom (rotated -90)
        QRectF yBand(plotRect.left() - (tickMarkLen + 2 + maxYLabelW + 8 + yUnitBandW), plotRect.top(), yUnitBandW, plotRect.height());
        p.save();
        QPointF c = yBand.center();
        p.translate(c);
        p.rotate(-90);
        QRectF r(-yBand.height()/2.0, -yBand.width()/2.0, yBand.height(), yBand.width());
        p.drawText(r, Qt::AlignCenter, titles_[Qt::YAxis]);
        p.restore();
    }

    // Numeric tick labels and small tick marks
    p.setPen(axisColor);
    // X labels (relative to epoch in chosen units), aligned with grid; avoid collisions by spacing by label width
    if (showXTicks_) {
        qreal minLabelDx = maxXLabelW * 1.05;
        qreal lastLabelX = -1e9;
        for (int i = 0; i < xTicksPx.size(); ++i) {
            qreal x = xTicksPx[i];
            // Hide label if its left edge would cross the Y-axis (to avoid collision with Y labels)
            if (x - maxXLabelW/2.0 < plotRect.left()) continue;
            if (x - lastLabelX < minLabelDx) continue; // skip too-close labels
            const QString& lbl = xTickLabelsPreview.value(i);
            p.drawLine(QPointF(x, plotRect.bottom()), QPointF(x, plotRect.bottom()+tickMarkLen));
            QRectF r(x - maxXLabelW/2.0, plotRect.bottom()+tickMarkLen+2, maxXLabelW, fm.height());
            p.drawText(r, Qt::AlignHCenter|Qt::AlignTop, lbl);
            lastLabelX = x;
        }
    }
    // Y labels (always draw min and max labels at boundaries)
    // Draw interior ticks
    if (showYTicks_) {
        for (int i = 1; i < nYTicks; ++i) {
            double vy = yTickVals[i-1];
            qreal y = mapY(vy);
            p.drawLine(QPointF(plotRect.left()-tickMarkLen, y), QPointF(plotRect.left(), y));
            QString lbl = tickLabelY(vy);
            QRectF r(plotRect.left() - (tickMarkLen + 2 + maxYLabelW), y - fm.height()/2.0, maxYLabelW, fm.height());
            p.drawText(r, Qt::AlignRight|Qt::AlignVCenter, lbl);
        }
    }
    // Draw min label
    if (showYTicks_) {
        qreal y = mapY(yMin);
        QString lbl = tickLabelY(yMin);
        QRectF r(plotRect.left() - (tickMarkLen + 2 + maxYLabelW), y - fm.height(), maxYLabelW, fm.height());
        p.drawText(r, Qt::AlignRight|Qt::AlignVCenter, lbl);
    }
    // Draw max label
    if (showYTicks_) {
        qreal y = mapY(yMax);
        QString lbl = tickLabelY(yMax);
        QRectF r(plotRect.left() - (tickMarkLen + 2 + maxYLabelW), y, maxYLabelW, fm.height());
        p.drawText(r, Qt::AlignRight|Qt::AlignVCenter, lbl);
    }

    // Legend
    QStringList legendLabels;
    drawnLegend_ = showLegend_ ? legendRect(plotRect, fm, legendLabels) : QRect();
    if (!drawnLegend_.isEmpty()) {
        const auto &lr = drawnLegend_;
        p.save();
        p.setClipRect(lr);
        p.setPen(axisColor);
        int y = lr.top() + fm.ascent() + 3;
        for (int i = 0; i < legendLabels.size(); ++i) {
            const QString& id = enabledIds_[i];
            // If this signal is scatter mode, draw a representative marker in the legend
            Qt::PenStyle st = styleById_.value(id, Qt::SolidLine);
            if (st == Qt::DotLine) {
                // Draw scatter marker
                QPen pen(pickColorFor(id), widthById_.value(id, 2));
                p.setPen(pen);
                p.setBrush(QBrush(pen.color()));
                int pointSize = qMax(2, widthById_.value(id, 2) * 2);
                const int cx = lr.left() + 18;
                const int cy = y - 4;
                int scatterStyle = scatterStyleById_.value(id, 0);
                switch (scatterStyle) {
                case 0: // Circle
                    p.drawEllipse(QPointF(cx, cy), pointSize, pointSize);
                    break;
                case 1: // Square
                    p.drawRect(QRectF(cx - pointSize, cy - pointSize, pointSize * 2, pointSize * 2));
                    break;
                case 2: { // Triangle
                    QPointF points[3] = {
                        QPointF(cx, cy - pointSize),
                        QPointF(cx - pointSize, cy + pointSize),
                        QPointF(cx + pointSize, cy + pointSize)
                    };
                    p.drawPolygon(points, 3);
                    break;
                }
                case 3: // Cross (X)
                    p.setBrush(Qt::NoBrush);
                    p.drawLine(QPointF(cx - pointSize, cy - pointSize), QPointF(cx + pointSize, cy + pointSize));
                    p.drawLine(QPointF(cx + pointSize, cy - pointSize), QPointF(cx - pointSize, cy + pointSize));
                    break;
                case 4: // Plus (+)
                    p.setBrush(Qt::NoBrush);
                    p.drawLine(QPointF(cx - pointSize, cy), QPointF(cx + pointSize, cy));
                    p.drawLine(QPointF(cx, cy - pointSize), QPointF(cx, cy + pointSize));
                    break;
                default:
                    p.drawEllipse(QPointF(cx, cy), pointSize, pointSize);
                }
            } else {
                QPen pen(pickColorFor(id), widthById_.value(id, 2), styleById_.value(id, Qt::SolidLine));
                // Ensure legend line reflects any custom dash pattern used for the signal
                QVector<qreal> legendPattern = dashPatternById_.value(id, QVector<qreal>());
                if (!legendPattern.isEmpty()) {
                    pen.setStyle(Qt::CustomDashLine);
                    pen.setDashPattern(legendPattern);
                }
                p.setPen(pen);
                p.drawLine(lr.left()+8, y-4, lr.left()+28, y-4);
            }
            p.setPen(axisColor);
            p.drawText(lr.left() + 34, y, legendLabels.at(i));
            y += fm.height();
        }
        p.restore();
    }
}

QRect PlotCanvas::legendRect(const QRectF &plotRect, const QFontMetrics &fm, QStringList &labels) const {
    // Constrain the size first. Otherwise a long label or a short window
    // makes the upper position bound smaller than the lower bound.
    const QRect area = plotRect.toAlignedRect().adjusted(5, 5, -5, -5);
    const int rows = qMin(qMin(int(enabledIds_.size()), 10), (area.height() - 6) / fm.height());
    if (rows <= 0 || area.width() <= 40) return {};
    // Measure and draw the same snapshot. Only elide against the available
    // plot width, never against a rounded measurement of the label itself.
    constexpr int padding = 40; // line sample, gap and right inset
    const int available = area.width() - padding;
    int width = 0;
    for (int i = 0; i < rows; ++i) {
        auto text = legendTextFor(enabledIds_.at(i));
        const int required = fm.horizontalAdvance(text) + 2;
        if (required > available) text = fm.elidedText(text, Qt::ElideMiddle, available);
        labels.append(text);
        width = qMax(width, required);
    }
    const QSize size(qMin(area.width(), width + padding), rows * fm.height() + 6);
    const int maxX = area.right() - size.width() + 1;
    const int maxY = area.bottom() - size.height() + 1;
    const QPoint pos = legendTopLeft_.value_or(QPoint(maxX, area.top()));
    return QRect(QPoint(qBound(area.left(), pos.x(), maxX), qBound(area.top(), pos.y(), maxY)), size);
}

void PlotCanvas::mouseDoubleClickEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton) {
        for (const auto axis : {Qt::XAxis, Qt::YAxis, Qt::ZAxis}) {
            if (titleTargets_[axis].contains(event->position())) {
                emit editAxisTitle(axis, event->pos());
                event->accept();
                return;
            }
        }
    }
    QWidget::mouseDoubleClickEvent(event);
}

void PlotCanvas::mousePressEvent(QMouseEvent* ev) {
    if (mode_ == Mode3D) {
        if (ev->button() == Qt::RightButton || ev->button() == Qt::MiddleButton ||
            (ev->button() == Qt::LeftButton && ev->modifiers().testFlag(Qt::ShiftModifier))) {
            panning_ = true;
            lastMousePos_ = ev->pos();
            setCursor(Qt::ClosedHandCursor);
            return;
        }
        if (ev->button() == Qt::LeftButton) {
            mousePressed_ = true;
            lastMousePos_ = ev->pos();
            // start fade-in for arcball visualization
            arcFadeDirection_ = 1;
            arcFadeStartMs_ = monotonic_.elapsed();
            arcFadeProgress_ = 0.0;
            // initialize arcball sample vectors from the click position so the active sector
            // immediately matches the click even if the user doesn't move the mouse.
            {
                const float w = float(width());
                const float h = float(height());
                const float cx = w * 0.5f;
                const float cy = h * 0.5f;
                const float baseR = qMin(w, h) * 0.5f;
                const float r = float(std::clamp(arcballRadius_, 0.05, 1.0) * baseR);
                auto mapToSphere = [&](const QPoint& p)->QVector3D{
                    float x = (p.x() - cx) / r;
                    float y = (cy - p.y()) / r; // invert y so up is positive
                    float len2 = x*x + y*y;
                    if (len2 <= 1.0f) {
                        return QVector3D(x, y, std::sqrt(1.0f - len2));
                    }
                    float invLen = 1.0f / std::sqrt(len2);
                    return QVector3D(x * invLen, y * invLen, 0.0f);
                };
                lastArc_v0_ = mapToSphere(lastMousePos_);
                lastArc_v1_ = lastArc_v0_;
            }
            update();
            ev->accept();
            return;
        }
    } else {
        // Handle 2D legend dragging
        if (!showLegend_) return QWidget::mousePressEvent(ev);
        if (drawnLegend_.contains(ev->pos())) {
            draggingLegend_ = true;
            dragOffset_ = ev->pos() - drawnLegend_.topLeft();
            ev->accept();
            return;
        }
    }
    QWidget::mousePressEvent(ev);
}

void PlotCanvas::mouseMoveEvent(QMouseEvent* ev) {
    if (panning_) {
        pan_ += ev->pos() - lastMousePos_;
        lastMousePos_ = ev->pos();
        update();
        return;
    }
    if (mode_ == Mode3D && mousePressed_) {
            // Handle 3D camera rotation using an arcball (virtual sphere) mapping.
            // Map previous and current mouse positions to points on a sphere centered at the widget center.
            QPoint prevPos = lastMousePos_;
            QPoint curPos = ev->pos();
            lastMousePos_ = curPos;

            const float w = float(width());
            const float h = float(height());
            const float cx = w * 0.5f;
            const float cy = h * 0.5f;
            // base radius scaled by user-provided fraction (0..1)
            const float baseR = qMin(w, h) * 0.5f;
            const float r = float(std::clamp(arcballRadius_, 0.05, 1.0) * baseR);

            auto mapToSphere = [&](const QPoint& p)->QVector3D{
                float x = (p.x() - cx) / r;
                float y = (cy - p.y()) / r; // invert y so up is positive
                float len2 = x*x + y*y;
                if (len2 <= 1.0f) {
                    return QVector3D(x, y, std::sqrt(1.0f - len2));
                }
                float invLen = 1.0f / std::sqrt(len2);
                return QVector3D(x * invLen, y * invLen, 0.0f);
            };

            QVector3D v0 = mapToSphere(prevPos);
            QVector3D v1 = mapToSphere(curPos);
            // remember for visualization while dragging
            lastArc_v0_ = v0;
            lastArc_v1_ = v1;

            QVector3D axis_view = QVector3D::crossProduct(v0, v1);
            float axisLen = axis_view.length();
            float dot = QVector3D::dotProduct(v0, v1);
            dot = qBound(-1.0f, dot, 1.0f);
            if (axisLen > 1e-8f) {
                // angle between v0 and v1
                float angleRad = std::atan2(axisLen, dot);
                float angleDeg = angleRad * 180.0f / float(M_PI);
                // apply sensitivity multiplier
                angleDeg *= float(arcballSensitivity_);

                // Convert axis from view space to world space (rotate by inverse camera orientation)
                QQuaternion inv = cameraOrientation_.inverted();
                QVector3D axis_world = inv.rotatedVector(axis_view.normalized()).normalized();

                // Create quaternion delta in world-space and apply to camera orientation
                QQuaternion qDelta = QQuaternion::fromAxisAndAngle(axis_world, angleDeg);
                cameraOrientation_ = cameraOrientation_ * qDelta;
                cameraOrientation_.normalize();
        }

        update();
        emit cameraChanged(cameraOrientation_, cameraDistance_);
        ev->accept();
        return;
    } else if (mode_ == Mode2D && draggingLegend_) {
        // Handle 2D legend dragging
        legendTopLeft_ = ev->pos() - dragOffset_;
        // Clamp via repaint using plot clamping
        update();
        ev->accept();
        return;
    }
    QWidget::mouseMoveEvent(ev);
}

void PlotCanvas::mouseReleaseEvent(QMouseEvent* ev) {
    if (panning_) {
        panning_ = false;
        unsetCursor();
        return;
    }
    if (mode_ == Mode3D && ev->button() == Qt::LeftButton) {
        mousePressed_ = false;
        // start fade-out for arcball visualization
        arcFadeDirection_ = -1;
        arcFadeStartMs_ = monotonic_.elapsed();
        // leave lastArc_v0_/v1_ so the release arc can be shown during fade-out
        update();
        emit cameraChanged(cameraOrientation_, cameraDistance_);
        ev->accept();
        return;
    } else if (mode_ == Mode2D && draggingLegend_) {
        draggingLegend_ = false;
        ev->accept();
        return;
    }
    QWidget::mouseReleaseEvent(ev);
}

void PlotCanvas::wheelEvent(QWheelEvent* ev) {
    // Only zoom when in 3D mode and mouse is over the canvas
    if (mode_ == Mode3D) {
        // Typical wheel delta is in steps of 120 per notch; use delta to compute a smooth scale
        const QPoint angleDelta = ev->angleDelta();
        int dy = angleDelta.y();
        if (dy == 0) return QWidget::wheelEvent(ev);
        // Compute zoom factor: each notch (120) scales by ~1.1
        double notches = double(dy) / 120.0;
        double factor = pow(1.1, -notches); // negative so wheel forward zooms in
        float newDist = cameraDistance_ * float(factor);
        // Clamp and apply
        setCameraDistance(newDist);
        ev->accept();
        return;
    }
    QWidget::wheelEvent(ev);
}

QString PlotCanvas::formatNumber(double v, int maxPrec) const {
    // Trim trailing zeros and dot
    QString s = QString::number(v, 'f', maxPrec);
    // If the fixed representation is too long, fall back to 'g'
    if (s.size() > 8) s = QString::number(v, 'g', qMin(4, maxPrec+1));
    // strip trailing zeros
    if (s.contains('.')) {
        while (s.endsWith('0')) s.chop(1);
        if (s.endsWith('.')) s.chop(1);
    }
    return s;
}

QString PlotCanvas::legendTextFor(const QString& id) const {
    const QString base = registry_ ? registry_->displayLabel(id) : id;
    if (!legendMathById_.value(id, false)) return base;
    const double a = gainById_.value(id, 1.0);
    const double b = offsetById_.value(id, 0.0);
    const bool inv = invertById_.value(id, false);
    QString expr;
    auto appendSigned = [&](double val){
        if (qFuzzyIsNull(val)) return QString();
        const double av = qAbs(val);
        const QString mag = formatNumber(av);
        return (val < 0.0) ? (QString(" - ") + mag) : (QString(" + ") + mag);
    };
    if (inv) {
        if (qFuzzyIsNull(a)) return base; // avoid division by zero in legend; fallback to base
        const double c = 1.0 / a;
        // c/(name) [+/- |b|]
        if (!qFuzzyCompare(c, 1.0)) expr += formatNumber(c) + "/(" + base + ")";
        else expr += "1/(" + base + ")";
        expr += appendSigned(b);
        return expr;
    } else {
        // a*name [+/- |b|]; hide a when == 1
        if (!qFuzzyCompare(a, 1.0)) expr += formatNumber(a) + "*" + base;
        else expr += base;
        expr += appendSigned(b);
        return expr;
    }
}

void PlotCanvas::render3D(QPainter& p, const QRect& rect) {
    if (!registry_) {
        p.setPen(QPen(Qt::white));
        p.drawText(rect, Qt::AlignCenter, "3D Mode\nNo signal registry available");
        return;
    }

    // Choose text color contrasting with background (same as 2D mode)
    QColor baseBg = bgColor_.isValid() ? bgColor_ : palette().base().color();
    const int yiq = ((baseBg.red()*299) + (baseBg.green()*587) + (baseBg.blue()*114)) / 1000;
    const QColor axisColor = (yiq < 128) ? QColor(220,220,220) : QColor(60,60,60);

    p.setRenderHint(QPainter::Antialiasing);
    // Set up 3D projection matrices
    const float centerX = rect.width() / 2.0f;
    const float centerY = rect.height() / 2.0f;
    const float scale = qMin(rect.width(), rect.height()) / 10.0f; // Scale to fit in view

    struct Axis {
        double& low;
        double& high;
        bool log;
        bool expand;
        bool shrink;
        double smallest = std::numeric_limits<double>::infinity();
        double largest = -std::numeric_limits<double>::infinity();
        double offset, span;

        double coordinate(double v) const { return log ? std::log10(v) : v; }
        bool resolve() {
            const double oldLow = low, oldHigh = high;
            if (smallest <= largest && (expand || shrink)) {
                const double a = coordinate(smallest), b = coordinate(largest);
                const double pad = a == b ? 0.5 : (b - a) * 0.05;
                const double lo = log ? std::pow(10., a - pad) : a - pad;
                const double hi = log ? std::pow(10., b + pad) : b + pad;
                if (expand) { low = qMin(low, lo); high = qMax(high, hi); }
                if (shrink && lo < high && hi > low) { low = qMax(low, lo); high = qMin(high, hi); }
                if (log && low <= 0) low = lo;
            }
            if (log && low <= 0) low = high > 0 ? high * 0.01 : 0.01;
            if (!(high > low)) high = log ? low * 10 : low + 1;
            offset = coordinate(low);
            span = coordinate(high) - offset;
            return low != oldLow || high != oldHigh;
        }
    };
    Axis axes[] = {{xMin_, xMax_, xLog_, xAutoExpand_, xAutoShrink_},
                   {yMin_, yMax_, yLog_, yAutoExpand_, yAutoShrink_},
                   {zMin_, zMax_, zLog_, zAutoExpand_, zAutoShrink_}};
    QVector<QVector<GroupSample>> histories(groups3D_.size());
    const GroupSample *target = nullptr;
    for (qsizetype i = 0; i < groups3D_.size(); ++i) {
        const auto& group = groups3D_.at(i);
        if (!group.enabled) continue;
        auto& history = histories[i];
        history = groupSamples(group);
        if (history.isEmpty()) continue;
        if (!followGroup_.isEmpty() && group.name == followGroup_) target = &history.constLast();
        for (const auto& sample : history) {
            for (int j = 0; j < 3; ++j) {
                axes[j].smallest = std::min(axes[j].smallest, double(sample.position[j]));
                axes[j].largest = std::max(axes[j].largest, double(sample.position[j]));
            }
        }
    }
    if (axes[0].resolve()) emit xAutoRangeUpdated(xMin_, xMax_);
    if (axes[1].resolve()) emit yAutoRangeUpdated(yMin_, yMax_);
    if (axes[2].resolve()) emit zAutoRangeUpdated(zMin_, zMax_);
    const double minX = xMin_, minY = yMin_, minZ = zMin_;
    const double maxX = xMax_, maxY = yMax_, maxZ = zMax_;
    const double longest = std::max({axes[0].span, axes[1].span, axes[2].span});
    auto normalize = [&](QVector3D v) {
        for (int j = 0; j < 3; ++j) {
            const auto& axis = axes[j];
            v[j] = (2 * (axis.coordinate(v[j]) - axis.offset) - axis.span)
                   / (proportionalAxes_ ? longest : axis.span);
        }
        return v;
    };
    const auto pivot = target ? normalize(target->position) : QVector3D();
    auto rotate = [&](const QVector3D& v) {
        return cameraOrientation_.rotatedVector(normalize(v) - pivot);
    };
    if (fitPending_ && scale > 0) {
        float distance = 0.1f;
        for (int mask = 0; mask < 8; ++mask) {
            const auto r = rotate({float(mask & 1 ? maxX : minX), float(mask & 2 ? maxY : minY),
                                   float(mask & 4 ? maxZ : minZ)});
            distance = std::max({distance, std::abs(r.x()) * scale / (0.8f * centerX),
                                 std::abs(r.y()) * scale / (0.8f * centerY)});
        }
        fitPending_ = false;
        cameraDistance_ = distance;
        emit cameraChanged(cameraOrientation_, cameraDistance_);
    }
    auto projectWorldAxis = [&](const QVector3D& v) {
        const auto r = rotate(v);
        return pan_ + QPointF(centerX + r.x() * scale / cameraDistance_, centerY - r.y() * scale / cameraDistance_);
    };

    for (qsizetype i = 0; i < histories.size(); ++i) {
        const auto& aligned = histories.at(i);
        if (aligned.isEmpty()) continue;
        const auto& group = groups3D_.at(i);
        QVector<QPointF> screenPts;
        screenPts.reserve(aligned.size());
        for (const auto& sample : aligned) screenPts.append(projectWorldAxis(sample.position));

        // Helper to draw a marker for head/tail points
        auto drawMarker = [&](QPainter& painter, const QPointF& c, const QString& style, int size, const QColor& col){
            painter.save();
            painter.setPen(QPen(col));
            painter.setBrush(QBrush(col));
            if (style == "Circle") {
                painter.drawEllipse(c, size, size);
            } else if (style == "Square") {
                painter.drawRect(QRectF(c.x()-size, c.y()-size, size*2, size*2));
            } else if (style == "Diamond") {
                QPolygonF poly;
                poly << QPointF(c.x(), c.y()-size) << QPointF(c.x()+size, c.y()) << QPointF(c.x(), c.y()+size) << QPointF(c.x()-size, c.y());
                painter.drawPolygon(poly);
            } else if (style == "Cross") {
                painter.drawLine(QPointF(c.x()-size, c.y()-size), QPointF(c.x()+size, c.y()+size));
                painter.drawLine(QPointF(c.x()-size, c.y()+size), QPointF(c.x()+size, c.y()-size));
            } else {
                // default to circle
                painter.drawEllipse(c, size, size);
            }
            painter.restore();
        };

        // Helper to draw a small 3-axis glyph (X=red, Y=green, Z=blue) centered at c.
        // `orient` is a unit quaternion representing rotation from body to world.
        auto drawAxesHead = [&](QPainter& painter, const QPointF& c, const QQuaternion& orient, int pixelSize){
            // Use the same desired on-screen pixel length as drawCenterAxes so glyphs match
            const int shortSide = qMin(rect.width(), rect.height());
            const double desiredPx = qBound(24.0, double(shortSide) * 0.12, 180.0);
            const double arrowHead = qMax(6.0, desiredPx * 0.22);

            QVector3D ax(1,0,0), ay(0,1,0), az(0,0,1);
            // orient rotates from body -> world. To get view-space directions we must
            // apply the camera rotation to the world vectors so they are projected
            // consistently with the rest of the scene.
            QVector3D wx = cameraOrientation_.rotatedVector(orient.rotatedVector(ax));
            QVector3D wy = cameraOrientation_.rotatedVector(orient.rotatedVector(ay));
            QVector3D wz = cameraOrientation_.rotatedVector(orient.rotatedVector(az));

            // Screen-space deltas use view-space x/y components (y inverted for screen coords)
            QPointF dx(wx.x() * desiredPx, -wx.y() * desiredPx);
            QPointF dy(wy.x() * desiredPx, -wy.y() * desiredPx);
            QPointF dz(wz.x() * desiredPx, -wz.y() * desiredPx);

            painter.save();
            painter.setRenderHint(QPainter::Antialiasing, true);
            QPen penX(QColor(200,50,50), 2); penX.setCapStyle(Qt::RoundCap);
            QPen penY(QColor(50,200,50), 2); penY.setCapStyle(Qt::RoundCap);
            QPen penZ(QColor(80,140,240), 2); penZ.setCapStyle(Qt::RoundCap);
            painter.setPen(penX); painter.drawLine(c, c + dx);
            painter.setPen(penY); painter.drawLine(c, c + dy);
            painter.setPen(penZ); painter.drawLine(c, c + dz);

            // Triangular arrowheads sized like other axes
            auto drawHead = [&](const QPointF& tip, const QPointF& from, const QColor& col){
                QLineF ln(from, tip);
                double angle = ln.angle();
                double headLen = arrowHead;
                QPointF h1 = tip + QPointF(-headLen * std::cos((angle-20.0) * M_PI/180.0), headLen * std::sin((angle-20.0) * M_PI/180.0));
                QPointF h2 = tip + QPointF(-headLen * std::cos((angle+20.0) * M_PI/180.0), headLen * std::sin((angle+20.0) * M_PI/180.0));
                QPolygonF poly; poly << tip << h1 << h2;
                painter.save(); painter.setBrush(col); painter.setPen(Qt::NoPen); painter.drawPolygon(poly); painter.restore();
            };
            drawHead(c + dx, c, Qt::red);
            drawHead(c + dy, c, Qt::green);
            drawHead(c + dz, c, QColor(80,140,240));
            painter.restore();
        };

        // Draw fading polyline: older samples lighter (lower alpha)
        const int NM = screenPts.size();
        if (NM > 1) {
            // If configured as scatter-only tail, draw only markers for points and highlight last as head
            // Determine whether to show points/lines based on style selections.
            const bool showPoints = (group.tailPointStyle != "None");
            const bool showLines = (group.tailLineStyle != "None");

            // Points will be drawn once below (after lines if present), so avoid double-drawing here.
            // If lines requested, draw fading polyline using group's line style and dash pattern
            if (showLines) {
                for (int i = 0; i < NM - 1; ++i) {
                    double alphaFrac = double(i) / double(qMax(1, NM - 1)); // 0..1 older->newer
                    int alpha = int(80 + alphaFrac * 175);                  // range [80,255]
                    QColor col = group.tailLineColor.isValid() ? group.tailLineColor : group.color;
                    col.setAlpha(alpha);
                    int lw = qMax(1, group.tailLineWidth);
                    QPen pen(col, lw);
                    // handle dash patterns
                    if (group.tailLineStyle == "Solid") {
                        pen.setStyle(Qt::SolidLine);
                    } else if (group.tailLineStyle == "Dash") {
                        pen.setStyle(Qt::CustomDashLine);
                        pen.setDashPattern({double(group.tailDashLength), double(group.tailGapLength)});
                    } else if (group.tailLineStyle == "Double Dash") {
                        pen.setStyle(Qt::CustomDashLine);
                        pen.setDashPattern({double(group.tailDashLength), double(group.tailGapLength),
                                            double(group.tailDashLength), double(group.tailGapLength)});
                    } else if (group.tailLineStyle == "Dash-Dot") {
                        pen.setStyle(Qt::CustomDashLine);
                        pen.setDashPattern({double(group.tailDashLength), double(group.tailGapLength), 1.0,
                                            double(group.tailGapLength)});
                    } else if (group.tailLineStyle == "Dash-Dot-Dot") {
                        pen.setStyle(Qt::CustomDashLine);
                        pen.setDashPattern({double(group.tailDashLength), double(group.tailGapLength), 1.0,
                                            double(group.tailGapLength), 1.0, double(group.tailGapLength)});
                    } else {
                        pen.setStyle(Qt::SolidLine);
                    }
                    p.setPen(pen);
                    p.drawLine(screenPts[i], screenPts[i + 1]);
                }
            }

            // Draw tail markers (excluding the head) only when tail point style is enabled
            if (showPoints) {
                for (int i = 0; i < NM - 1; ++i) {
                    int sz = group.tailPointSize;
                    QColor col = group.tailPointColor.isValid() ? group.tailPointColor : group.color;
                    col.setAlpha(200);
                    drawMarker(p, screenPts[i], group.tailPointStyle, sz, col);
                }
            }
        }
        auto attitude = [&](const QString& id, double& value) {
            const auto samples = samplesFor(id);
            auto it = std::upper_bound(samples.cbegin(), samples.cend(), aligned.last().t_ns,
                                       [](qint64 t, const PlotSignalSample& s) { return t < s.t_ns; });
            return it != samples.cbegin() && transformValue(id, (it - 1)->value, value);
        };
        if (group.headPointStyle != "None") {
            QColor headCol = group.headColor.isValid() ? group.headColor : group.color;
            if (group.headPointStyle == "Axes") {
                QQuaternion orient;
                if (group.attitudeMode == "Quaternion") {
                    double qx, qy, qz, qw;
                    if (attitude(group.qxSignal, qx) && attitude(group.qySignal, qy) && attitude(group.qzSignal, qz) &&
                        attitude(group.qwSignal, qw))
                        orient = QQuaternion(qw, qx, qy, qz).normalized();
                } else if (group.attitudeMode == "Euler") {
                    double roll, pitch, yaw;
                    if (attitude(group.rollSignal, roll) && attitude(group.pitchSignal, pitch) &&
                        attitude(group.yawSignal, yaw)) {
                        orient = bodyToWorld(roll, pitch, yaw);
                    }
                }
                drawAxesHead(p, screenPts.last(), orient, group.headPointSize);
            } else {
                drawMarker(p, screenPts.last(), group.headPointStyle, group.headPointSize, headCol);
            }
        }

        if (show3DGroupNames_) {
            p.setPen(QPen(Qt::white));
            p.drawText(screenPts.last() + QPointF(8, -8), group.name);
        }
    }

    // Axis endpoints in world coordinates (origin at min corner) - always use full ranges
    QVector3D origin(minX, minY, minZ);
    QVector3D xEnd(maxX, minY, minZ);
    QVector3D yEnd(minX, maxY, minZ);
    QVector3D zEnd(minX, minY, maxZ);

    QPointF p0 = projectWorldAxis(origin);
    QPointF px = projectWorldAxis(xEnd);
    QPointF py = projectWorldAxis(yEnd);
    QPointF pz = projectWorldAxis(zEnd);

    // Optional: draw arcball visualization (circle) in the center of the canvas
    // Arcball visualization: draw a projected wireframe sphere (sectors/bands) with fade
    if (showArcball_) {
        // update fade progress
        if (arcFadeDirection_ != 0) {
            qint64 now = monotonic_.elapsed();
            qint64 dt = now - arcFadeStartMs_;
            double t = double(dt) / double(qMax(1, arcFadeDurationMs_));
            if (arcFadeDirection_ > 0) arcFadeProgress_ = qMin(1.0, t);
            else arcFadeProgress_ = qMax(0.0, 1.0 - t);
            if ((arcFadeDirection_ > 0 && arcFadeProgress_ >= 1.0) || (arcFadeDirection_ < 0 && arcFadeProgress_ <= 0.0)) {
                // animation finished
                arcFadeDirection_ = 0;
            } else {
                // keep animating
                update();
            }
        }

        if (arcFadeProgress_ > 1e-4) {
            float visR = float(std::clamp(arcballRadius_, 0.05, 1.0) * qMin(rect.width(), rect.height()) * 0.5f);
            QPointF center(centerX, centerY);
            // Build sphere vertices in view-space and project through current camera orientation
            const int nLong = arcSectorsLong_;
            const int nLat = arcSectorsLat_;
            QVector<QVector<QPointF>> projPts(nLat+1, QVector<QPointF>(nLong));
            for (int lat = 0; lat <= nLat; ++lat) {
                double v = double(lat) / double(nLat); // 0..1
                double phi = (v - 0.5) * M_PI; // -pi/2 .. +pi/2
                double cz = std::sin(phi);
                double r0 = std::cos(phi);
                for (int lon = 0; lon < nLong; ++lon) {
                    double u = double(lon) / double(nLong);
                    double theta = u * 2.0 * M_PI; // 0..2pi
                    double x = r0 * std::cos(theta);
                    double y = r0 * std::sin(theta);
                    QVector3D worldPt(x, y, cz); // unit sphere in view space
                    // rotate by camera orientation inverse so sphere aligns with view rotation
                    QVector3D rotated = cameraOrientation_.rotatedVector(worldPt);
                    // project: map rotated.x/y to screen using visR
                    QPointF sp(centerX + rotated.x() * visR, centerY - rotated.y() * visR);
                    projPts[lat][lon] = sp;
                }
            }

            // determine active longitude/latitude sector from the actual last mouse
            // screen position projected onto the same sphere (visR). This ensures the
            // picked sector matches what's rendered on-screen.
            int activeLon = -1;
            int activeLat = -1;
            if (!lastMousePos_.isNull()) {
                // compute visR consistent with projection
                float visR = float(std::clamp(arcballRadius_, 0.05, 1.0) * qMin(rect.width(), rect.height()) * 0.5f);
                if (visR > 1e-6f) {
                    float sx = float(lastMousePos_.x()) - centerX;
                    float sy = float(centerY) - float(lastMousePos_.y());
                    double nx = double(sx / visR);
                    double ny = double(sy / visR);
                    double len2 = nx*nx + ny*ny;
                    double nz = 0.0;
                    if (len2 <= 1.0) nz = std::sqrt(1.0 - len2);
                    else {
                        double inv = 1.0 / std::sqrt(len2);
                        nx *= inv; ny *= inv; nz = 0.0;
                    }
                    // view-space vector (normalized) for clicked point
                    QVector3D viewPt{float(nx), float(ny), float(nz)};
                    // rotate into world-space by applying inverse camera orientation
                    QVector3D worldPt = cameraOrientation_.inverted().rotatedVector(viewPt);
                    double wx = worldPt.x();
                    double wy = worldPt.y();
                    double wz = worldPt.z();
                    double horizLen = std::sqrt(wx*wx + wy*wy);
                    if (horizLen > 1e-8) {
                        double ang = std::atan2(wy, wx);
                        if (ang < 0) ang += 2.0 * M_PI;
                        activeLon = int(std::floor(ang / (2.0 * M_PI / nLong))) % nLong;
                    }
                    double phi = std::atan2(wz, horizLen);
                    double latFrac = (phi + 0.5 * M_PI) / M_PI;
                    int latIndex = int(std::floor(latFrac * double(nLat)));
                    if (latIndex < 0) latIndex = 0;
                    if (latIndex >= nLat) latIndex = nLat - 1;
                    activeLat = latIndex;
                }
            }

            // Draw wireframe: latitudinal and longitudinal lines
            int baseAlpha = int(180 * arcFadeProgress_);
            QPen wfPen(QColor(200,200,200, baseAlpha), 1);
            p.setPen(wfPen);
            // longitude lines
            for (int lon = 0; lon < nLong; ++lon) {
                QPainterPath path;
                for (int lat = 0; lat <= nLat; ++lat) {
                    QPointF pt = projPts[lat][lon % nLong];
                    if (lat == 0) path.moveTo(pt); else path.lineTo(pt);
                }
                p.drawPath(path);
            }
            // latitude rings
            for (int lat = 0; lat <= nLat; ++lat) {
                QPainterPath path;
                for (int lon = 0; lon <= nLong; ++lon) {
                    QPointF pt = projPts[lat][lon % nLong];
                    if (lon == 0) path.moveTo(pt); else path.lineTo(pt);
                }
                p.drawPath(path);
            }

            // Highlight active sector (intersection of longitude and latitude bands)
            if (activeLon >= 0 && activeLat >= 0) {
                QPen activePen(QColor(255,200,80, int(220 * arcFadeProgress_)), 2);
                p.setPen(activePen);
                int lon0 = activeLon;
                int lon1 = (activeLon + 1) % nLong;
                int lat0 = activeLat;
                int lat1 = activeLat + 1; if (lat1 > nLat) lat1 = nLat;
                // build quad path (lat0,lon0) -> (lat1,lon0) -> (lat1,lon1) -> (lat0,lon1)
                QPainterPath perim;
                perim.moveTo(projPts[lat0][lon0]);
                perim.lineTo(projPts[lat1][lon0]);
                perim.lineTo(projPts[lat1][lon1]);
                perim.lineTo(projPts[lat0][lon1]);
                perim.closeSubpath();
                p.drawPath(perim);
                // optionally fill with translucent color for clearer selection
                QColor fillCol(255,200,80, int(80 * arcFadeProgress_));
                p.fillPath(perim, fillCol);
            }
        }
    }

    // Draw axis lines
    p.setPen(QPen(Qt::gray, 1));
    p.drawLine(p0, px);
    p.drawLine(p0, py);
    p.drawLine(p0, pz);

    // Helper to compute a nice tick step (1,2,5 multiples)
    auto niceStep = [](double range, int desiredTicks){
        if (!(range > 0.0)) return 1.0;
        double raw = range / double(qMax(2, desiredTicks));
        double exp = std::pow(10.0, std::floor(std::log10(raw)));
        double base = raw / exp;
        double mult = 1.0;
        if (base < 1.5) mult = 1.0; else if (base < 3.5) mult = 2.0; else if (base < 7.5) mult = 5.0; else mult = 10.0;
        return mult * exp;
    };

    // Draw ticks and labels for each axis
    auto ticksFor = [&](const Axis& axis, int count, QPointF end) {
        const auto delta = end - p0;
        const double pixels = std::hypot(delta.x(), delta.y());
        if (count <= 0) count = qBound(2, int(pixels / 80), 20);
        const double step = niceStep(axis.span, count);
        const double first = std::ceil(axis.offset / step) * step;
        QVector<double> ticks;
        for (int i = 0; i <= count * 2; ++i) {
            const double t = first + i * step;
            if (t > axis.offset + axis.span + step * 1e-8) break;
            ticks.append(axis.log ? std::pow(10., t) : t);
        }
        return ticks;
    };
    const auto xTicks = ticksFor(axes[0], tickCountX_, px);
    const auto yTicks = ticksFor(axes[1], tickCountY_, py);
    const auto zTicks = ticksFor(axes[2], tickCountZ_, pz);
    auto drawAxisTicks = [&](const QVector<double>& tickVals, const QVector3D& anchorOffset,
                             const QPointF& pAxisStart, const QPointF& pAxisEnd, Qt::Axis axis, bool sciFlag) {
        const QString axisName = QStringLiteral("XYZ").at(axis);
        const auto &userLabel = titles_[axis];
        auto &target = titleTargets_[axis];
        const int radius = p.fontMetrics().height();
        target.setFillRule(Qt::WindingFill);
        target.addEllipse(pAxisEnd, radius, radius);
        const QPointF axisDirScreen = pAxisEnd - pAxisStart;
        const double axisPixelLen = std::hypot(axisDirScreen.x(), axisDirScreen.y());
        const double step = tickVals.size() > 1 ? tickVals[1] - tickVals[0] : 1;
        QVector<QPointF> tickPts;
        for (double v : tickVals) {
            QVector3D w(anchorOffset.x(), anchorOffset.y(), anchorOffset.z());
            if (axisName == "X") w.setX(v);
            else if (axisName == "Y") w.setY(v);
            else if (axisName == "Z") w.setZ(v);
            QPointF tp = projectWorldAxis(w);
            tickPts.append(tp);
        }
        if (axisPixelLen < 1e-6) return;
        QPointF dirN = axisDirScreen / axisPixelLen;
        QPointF perp(-dirN.y(), dirN.x());
        const double tickLen = qMin(10.0, axisPixelLen * 0.02);
        p.setPen(QPen(axisColor, 1));
        QFontMetrics fm = p.fontMetrics();

        // Format label helper
        auto formatTick = [&](double v)->QString{
            if (sciFlag) return QString::number(v, 'E', 1);
            // pick precision based on step magnitude
            double absStep = qAbs(step);
            int prec = 0;
            if (absStep > 0) {
                prec = qMax(0, int(std::ceil(-std::log10(absStep))) + 1);
                prec = qMin(6, prec);
            }
            return formatNumber(v, prec);
        };

        // Avoid label collisions: only draw labels when they fit and don't overlap previous drawn label
        // Skip first tick (i=0) to avoid overlapping labels at the origin where all axes meet
        qreal lastLabelPos = -1e9;
        for (int i = 1; i < tickPts.size(); ++i) {
            QPointF t = tickPts[i];
            QPointF a = t - perp * (tickLen/2.0);
            QPointF b = t + perp * (tickLen/2.0);
            p.drawLine(a, b);
            QString label = formatTick(tickVals[i]);
            int labelW = fm.horizontalAdvance(label);
            // place label on the side of perp (outside axis) and check collisions by projected along axis coordinate
            // use axis coordinate along dirN
            qreal along = QPointF::dotProduct(t - pAxisStart, dirN);
            if (along - lastLabelPos < labelW * 0.9) continue; // skip too close
            QPointF labelPos = t + perp * (tickLen + 4) + QPointF(2, fm.height()/2.0);
            p.drawText(labelPos, label);
            lastLabelPos = along + labelW * 0.5;
        }
        
        // Draw fixed axis name (X, Y, or Z) directly along the axis, beyond the endpoint
        p.save(); // Save state before making font bold
        p.setPen(QPen(axisColor));
        QFont boldFont = p.font(); boldFont.setBold(true); p.setFont(boldFont);
        QFontMetrics fmBold(boldFont);
        // Position label along axis direction, offset further beyond endpoint
        double labelOffset = fmBold.horizontalAdvance(axisName) * 0.5 + 25; // Half label width + increased spacing
        QPointF labelPos = pAxisEnd + dirN * labelOffset;
        target.addEllipse(labelPos, radius, radius);
        p.drawText(labelPos - QPointF(fmBold.horizontalAdvance(axisName) * 0.5, -fmBold.height() * 0.3), axisName);
        p.restore(); // Restore font to normal
        
        // Draw user-defined axis label at the center of the axis (if provided)
        if (!userLabel.isEmpty()) {
            QPointF axisCenter = (pAxisStart + pAxisEnd) / 2.0;
            
            p.save();
            p.setPen(QPen(axisColor));
            QFontMetrics fmUser = p.fontMetrics(); // Use current (normal) font
            
            // Calculate rotation angle from axis direction
            double angle = std::atan2(dirN.y(), dirN.x()) * 180.0 / M_PI;
            
            // Flip label to opposite side if text would be upside down (angle > 90° or < -90°)
            // This keeps text readable while maintaining parallel alignment with axis
            QPointF labelSide = perp;
            if (angle > 90.0 || angle < -90.0) {
                angle += 180.0; // Rotate text 180° to keep it right-side up
                labelSide = -perp; // Flip to opposite side of axis
            }
            
            // Position label perpendicular to axis, further out than tick labels
            QPointF labelOffset = labelSide * (tickLen + fm.height() + fmUser.height() + 15);
            QPointF userLabelPos = axisCenter + labelOffset;
            
            p.translate(userLabelPos);
            p.rotate(angle);
            // Draw centered at origin after rotation
            const QPointF baseline(-fmUser.horizontalAdvance(userLabel) * 0.5, fmUser.height() * 0.3);
            const QRectF bounds = QRectF(fmUser.boundingRect(userLabel)).translated(baseline).adjusted(-5, -5, 5, 5);
            target.addPolygon(p.worldTransform().map(QPolygonF(bounds)));
            p.drawText(baseline, userLabel);
            p.restore();
        }
    };

    // anchorOffset is the origin (min corner)
    QVector3D anchor(minX, minY, minZ);
    
    // Draw 3D grid if enabled (on three faces adjacent to origin corner)
    if (showGrid_) {
        // Draw grid lines with subtle color
        QPen gridPen(QColor(100, 100, 100), 1);
        p.setPen(gridPen);
        
        // YZ plane (at minX) - grid parallel to Y and Z axes
        for (double y : yTicks) {
            QPointF pt1 = projectWorldAxis(QVector3D(minX, y, minZ));
            QPointF pt2 = projectWorldAxis(QVector3D(minX, y, maxZ));
            p.drawLine(pt1, pt2);
        }
        for (double z : zTicks) {
            QPointF pt1 = projectWorldAxis(QVector3D(minX, minY, z));
            QPointF pt2 = projectWorldAxis(QVector3D(minX, maxY, z));
            p.drawLine(pt1, pt2);
        }
        
        // XZ plane (at minY) - grid parallel to X and Z axes
        for (double x : xTicks) {
            QPointF pt1 = projectWorldAxis(QVector3D(x, minY, minZ));
            QPointF pt2 = projectWorldAxis(QVector3D(x, minY, maxZ));
            p.drawLine(pt1, pt2);
        }
        for (double z : zTicks) {
            QPointF pt1 = projectWorldAxis(QVector3D(minX, minY, z));
            QPointF pt2 = projectWorldAxis(QVector3D(maxX, minY, z));
            p.drawLine(pt1, pt2);
        }
        
        // XY plane (at minZ) - grid parallel to X and Y axes
        for (double x : xTicks) {
            QPointF pt1 = projectWorldAxis(QVector3D(x, minY, minZ));
            QPointF pt2 = projectWorldAxis(QVector3D(x, maxY, minZ));
            p.drawLine(pt1, pt2);
        }
        for (double y : yTicks) {
            QPointF pt1 = projectWorldAxis(QVector3D(minX, y, minZ));
            QPointF pt2 = projectWorldAxis(QVector3D(maxX, y, minZ));
            p.drawLine(pt1, pt2);
        }
    }
    
    drawAxisTicks(xTicks, anchor, p0, px, Qt::XAxis, sciX_);
    drawAxisTicks(yTicks, anchor, p0, py, Qt::YAxis, sciY_);
    drawAxisTicks(zTicks, anchor, p0, pz, Qt::ZAxis, sciZ_);

    // Draw small inertial axes frame in the bottom right corner if enabled
    if (showCornerAxes_)
        drawCornerAxes(p, rect);
    // Draw a small world-origin axes frame if enabled (drawn in scene space so it appears at projected origin)
    if (showCenterAxes_ && !xLog_ && !yLog_ && !zLog_)
        drawCenterAxes(p, rect, projectWorldAxis({}));
    // Camera overlay removed: camera rotation/distance are now shown in the 3D Camera settings panel
}

// Draws a small right-handed XYZ axes frame in the bottom right corner (screen space, not affected by camera)
void PlotCanvas::drawCornerAxes(QPainter& p, const QRect& rect) const {
    // Size and placement: place origin inset from bottom-right corner
    const int margin = 40;
    const int shortSide = qMin(rect.width(), rect.height());
    // Desired on-screen length for corner axes: a bit smaller than center axes
    const double desiredPx = qBound(16.0, double(shortSide) * 0.08, 120.0);
    // Compute arrow/head size and add extra bottom inset so heads don't overlap the plot border
    const double arrowHead = qMax(6.0, desiredPx * 0.22);
    // Increased vertical offset to prevent running into lower boundary
    QPoint origin(rect.right() - margin - int(desiredPx), rect.bottom() - margin - int(desiredPx));

    // Axes directions in 3D (unit vectors)
    QVector3D xAxis(1, 0, 0);
    QVector3D yAxis(0, 1, 0);
    QVector3D zAxis(0, 0, 1);
    // Rotate by camera orientation (so axes match main view)
    QVector3D xRot = cameraOrientation_.rotatedVector(xAxis);
    QVector3D yRot = cameraOrientation_.rotatedVector(yAxis);
    QVector3D zRot = cameraOrientation_.rotatedVector(zAxis);
    // Project to 2D using desiredPx as scale so axes have consistent on-screen length
    auto project = [&](const QVector3D& v) -> QPoint {
        return QPoint(int(v.x() * desiredPx), int(-v.y() * desiredPx));
    };
    QPoint xEnd = origin + project(xRot);
    QPoint yEnd = origin + project(yRot);
    QPoint zEnd = origin + project(zRot);

    // Draw lines
    QPen pen;
    pen.setWidth(2);
    // X axis (red)
    pen.setColor(Qt::red);
    p.setPen(pen);
    p.drawLine(origin, xEnd);
    // Y axis (green)
    pen.setColor(Qt::green);
    p.setPen(pen);
    p.drawLine(origin, yEnd);
    // Z axis (blue)
    pen.setColor(Qt::blue);
    p.setPen(pen);
    p.drawLine(origin, zEnd);

    // Arrowhead: draw filled triangular heads with size proportional to desiredPx
    auto drawArrowHead = [&](const QPointF& tip, const QPointF& from, const QColor& col){
        QLineF ln(from, tip);
        double angle = ln.angle();
        double headLen = arrowHead;
        QPointF h1 = tip + QPointF(-headLen * std::cos((angle-25.0) * M_PI/180.0), headLen * std::sin((angle-25.0) * M_PI/180.0));
        QPointF h2 = tip + QPointF(-headLen * std::cos((angle+25.0) * M_PI/180.0), headLen * std::sin((angle+25.0) * M_PI/180.0));
        QPolygonF poly; poly << tip << h1 << h2;
        p.save(); p.setBrush(col); p.setPen(Qt::NoPen); p.drawPolygon(poly); p.restore();
    };
    drawArrowHead(xEnd, origin, Qt::red);
    drawArrowHead(yEnd, origin, Qt::green);
    drawArrowHead(zEnd, origin, Qt::blue);

    // Axis labels at tips - always show fixed X, Y, Z
    QFont font = p.font(); font.setBold(true); p.setFont(font);
    p.setPen(Qt::red);   p.drawText(xEnd + QPoint(4, 0), "X");
    p.setPen(Qt::green); p.drawText(yEnd + QPoint(-10, -4), "Y");
    p.setPen(Qt::blue);  p.drawText(zEnd + QPoint(6, -6), "Z");
}

// Draws a small right-handed XYZ axes frame at the world origin (0,0,0) projected into screen space
void PlotCanvas::drawCenterAxes(QPainter& p, const QRect& rect, QPointF pOrig) const {
    const double length = qBound(24.0, double(qMin(rect.width(), rect.height())) * 0.12, 180.0);
    auto tip = [&](const QVector3D& axis) {
        const auto r = cameraOrientation_.rotatedVector(axis);
        return pOrig + length * QPointF(r.x(), -r.y());
    };
    const QPointF px = tip({1,0,0}), py = tip({0,1,0}), pz = tip({0,0,1});

    // Draw lines with slimmer pen so they don't dominate
    QPen pen;
    pen.setWidth(2);
    pen.setColor(Qt::red);
    p.setPen(pen);
    p.drawLine(pOrig, px);
    pen.setColor(Qt::green); p.setPen(pen); p.drawLine(pOrig, py);
    pen.setColor(Qt::blue); p.setPen(pen); p.drawLine(pOrig, pz);

    // Arrowheads: draw small triangles at tips
    auto drawArrowHead = [&](const QPointF& tip, const QPointF& from, const QColor& col){
        QLineF ln(from, tip);
        double angle = ln.angle();
        double headLen = 8.0;
        QPointF h1 = tip + QPointF(-headLen * std::cos((angle-20.0) * M_PI/180.0), headLen * std::sin((angle-20.0) * M_PI/180.0));
        QPointF h2 = tip + QPointF(-headLen * std::cos((angle+20.0) * M_PI/180.0), headLen * std::sin((angle+20.0) * M_PI/180.0));
        QPolygonF poly; poly << tip << h1 << h2;
        p.setBrush(col); p.setPen(Qt::NoPen); p.drawPolygon(poly);
    };
    drawArrowHead(px, pOrig, Qt::red);
    drawArrowHead(py, pOrig, Qt::green);
    drawArrowHead(pz, pOrig, Qt::blue);

    // Labels at tips - always fixed X, Y, Z
    QFont font = p.font(); font.setBold(true); p.setFont(font);
    p.setPen(Qt::red); p.drawText(px + QPointF(4, 0), "X");
    p.setPen(Qt::green); p.drawText(py + QPointF(-10, -4), "Y");
    p.setPen(Qt::blue); p.drawText(pz + QPointF(6, -6), "Z");
}

bool PlotCanvas::transformValue(const QString& id, double x, double& yOut) const {
    const double a = gainById_.value(id, 1.0);
    const double b = offsetById_.value(id, 0.0);
    const bool inv = invertById_.value(id, false);
    if (inv) {
        const double denom = a * x;
        if (qIsInf(denom) || qIsNaN(denom) || qFuzzyIsNull(denom)) return false;
        double v = 1.0 / denom + b;
        if (qIsNaN(v) || qIsInf(v)) return false;
        yOut = v; return true;
    } else {
        double v = a * x + b;
        if (qIsNaN(v) || qIsInf(v)) return false;
        yOut = v; return true;
    }
}
